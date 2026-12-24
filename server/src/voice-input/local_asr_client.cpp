#include "local_asr_client.h"
#include "voice-input/local/LocalAsr.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <climits>
#include <mach-o/dyld.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
constexpr std::size_t kMaxAudioChunkSamples = 3200; // 200 ms at 16 kHz

std::string Base64Encode(const std::uint8_t *data, std::size_t size)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (std::size_t i = 0; i < size; i += 3)
    {
        const std::uint32_t a = data[i];
        const std::uint32_t b = i + 1 < size ? data[i + 1] : 0;
        const std::uint32_t c = i + 2 < size ? data[i + 2] : 0;
        const std::uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kAlphabet[(triple >> 18) & 0x3f]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3f]);
        out.push_back(i + 1 < size ? kAlphabet[(triple >> 6) & 0x3f] : '=');
        out.push_back(i + 2 < size ? kAlphabet[triple & 0x3f] : '=');
    }
    return out;
}
} // namespace

bool LocalAsrClient::ModelDirectoryInstalled(const std::string &path)
{
    if (path.empty())
        return false;
    return msime::voice::is_local_model_dir(path);
}

std::string LocalAsrClient::HelperPath()
{
    if (const char *configured = std::getenv("MSIME_VOICE_LOCAL_HELPER"); configured && *configured)
    {
        if (::access(configured, X_OK) == 0)
            return configured;
        return {};
    }
    char exe[PATH_MAX]{};
    std::uint32_t size = sizeof(exe);
    if (_NSGetExecutablePath(exe, &size) != 0)
        return {};
    std::filesystem::path candidate = std::filesystem::path(exe).parent_path() / "msime-voice-local";
    if (::access(candidate.c_str(), X_OK) == 0)
        return candidate.string();
    return {};
}

LocalAsrClient::LocalAsrClient(std::string model_path, std::string language, TranscriptCallback transcript_callback)
    : model_path_(std::move(model_path)), language_(std::move(language)),
      transcript_callback_(std::move(transcript_callback))
{
}

LocalAsrClient::~LocalAsrClient()
{
    Cancel();
    StopProcess();
}

void LocalAsrClient::StopProcess()
{
    {
        std::lock_guard lock(mutex_);
        writer_stopping_ = true;
    }
    cv_.notify_all();
    // Terminate the child before joining the writer: if the helper hung while
    // reading stdin, a pending write unblocks with EPIPE instead of parking
    // the destructor forever. Keep stdin open until the writer has joined so
    // no write can race a closed/reused descriptor.
    if (pid_ > 0)
    {
        int status = 0;
        if (::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG) == 0)
        {
            ::kill(static_cast<pid_t>(pid_), SIGTERM);
            for (int i = 0; i < 20; ++i)
            {
                if (::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG) != 0)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG) == 0)
            {
                ::kill(static_cast<pid_t>(pid_), SIGKILL);
                ::waitpid(static_cast<pid_t>(pid_), &status, 0); // 回收，否则留下僵尸进程
            }
        }
        pid_ = -1;
    }
    if (writer_.joinable())
        writer_.join();
    if (stdin_fd_ >= 0)
    {
        ::close(stdin_fd_);
        stdin_fd_ = -1;
    }
    if (stdout_fd_ >= 0)
    {
        ::close(stdout_fd_);
        stdout_fd_ = -1;
    }
    if (reader_.joinable())
        reader_.join();
}

bool LocalAsrClient::Launch()
{
    const std::string helper = HelperPath();
    if (helper.empty())
    {
        std::lock_guard lock(mutex_);
        error_ = "找不到本地识别组件 msime-voice-local，请重新安装输入法。";
        return false;
    }
    if (!ModelDirectoryInstalled(model_path_))
    {
        std::lock_guard lock(mutex_);
        error_ = "本地语音模型未安装或已被移动，请在语音设置中重新选择模型目录。";
        return false;
    }
    bool reuse = false;
    {
        std::lock_guard lock(mutex_);
        reuse = pid_ > 0 && stdin_fd_ >= 0 && stdout_fd_ >= 0 && !cancelled_ && !writer_stopping_ &&
                error_.empty() && final_received_;
    }
    if (reuse && ::waitpid(static_cast<pid_t>(pid_), nullptr, WNOHANG) != 0)
        reuse = false;
    if (!reuse && (pid_ > 0 || stdin_fd_ >= 0 || stdout_fd_ >= 0 || writer_.joinable() || reader_.joinable()))
        StopProcess();
    if (!reuse)
    {
        int in_pipe[2]{};
        int out_pipe[2]{};
        if (::pipe(in_pipe) != 0 || ::pipe(out_pipe) != 0)
        {
            std::lock_guard lock(mutex_);
            error_ = "无法创建本地识别管道。";
            return false;
        }
        // 别让同时启动的另一个识别进程继承这些端，否则关掉 stdin 时对方收不到 EOF。dup2 出来的标准输入输出不带此标志。
        for (const int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1]})
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        const pid_t pid = ::fork();
        if (pid < 0)
        {
            ::close(in_pipe[0]); ::close(in_pipe[1]); ::close(out_pipe[0]); ::close(out_pipe[1]);
            std::lock_guard lock(mutex_);
            error_ = "无法启动本地识别组件。";
            return false;
        }
        if (pid == 0)
        {
            ::dup2(in_pipe[0], STDIN_FILENO);
            ::dup2(out_pipe[1], STDOUT_FILENO);
            const int devnull = ::open("/dev/null", O_WRONLY);
            if (devnull >= 0)
                ::dup2(devnull, STDERR_FILENO);
            ::close(in_pipe[0]); ::close(in_pipe[1]); ::close(out_pipe[0]); ::close(out_pipe[1]);
            const char *argv[] = {helper.c_str(), nullptr};
            ::execv(helper.c_str(), const_cast<char *const *>(argv));
            ::_exit(127);
        }
        ::close(in_pipe[0]);
        ::close(out_pipe[1]);
        stdin_fd_ = in_pipe[1];
        stdout_fd_ = out_pipe[0];
        ::fcntl(stdin_fd_, F_SETNOSIGPIPE, 1);
        pid_ = pid;
    }
    {
        std::lock_guard lock(mutex_);
        writer_stopping_ = false;
        started_ = false;
        final_received_ = false;
        cancelled_ = false;
        cancel_acked_ = false;
        result_.clear();
        error_.clear();
        write_queue_.clear();
        ++session_id_;
    }
    if (!reuse)
    {
        writer_ = std::thread([this] { WriterLoop(); });
        reader_ = std::thread([this] { ReaderLoop(); });
    }
    const std::uint64_t session = [this] {
        std::lock_guard lock(mutex_);
        return session_id_;
    }();
    if (!EnqueueLine(nlohmann::json{{"op", "start"},
                                    {"id", session},
                                    {"model", model_path_},
                                    {"language", language_},
                                    {"threads", 0}}
                         .dump() +
                     "\n"))
    {
        std::lock_guard lock(mutex_);
        if (error_.empty())
            error_ = "无法发送本地识别启动请求。";
        return false;
    }
    return true;
}

bool LocalAsrClient::WaitStarted()
{
    std::unique_lock lock(mutex_);
    cv_.wait_for(lock, std::chrono::seconds(30),
                 [this] { return started_ || cancelled_ || !error_.empty(); });
    if (!started_ && error_.empty())
        error_ = "本地识别进程启动超时。";
    return started_ && error_.empty();
}

bool LocalAsrClient::Start()
{
    return Launch() && WaitStarted();
}

void LocalAsrClient::SetTranscriptCallback(TranscriptCallback transcript_callback)
{
    std::lock_guard lock(mutex_);
    transcript_callback_ = std::move(transcript_callback);
}

bool LocalAsrClient::IsReusable() const
{
    std::lock_guard lock(mutex_);
    if (pid_ <= 0 || cancelled_ || writer_stopping_ || !final_received_ || !error_.empty())
        return false;
    return ::waitpid(static_cast<pid_t>(pid_), nullptr, WNOHANG) == 0;
}

bool LocalAsrClient::PrepareIdle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(mutex_);
    if (cancelled_)
    {
        if (!cancel_acked_ && !final_received_ && error_.empty())
            cv_.wait_for(lock, timeout, [this] { return cancel_acked_ || final_received_ || !error_.empty(); });
        if ((!cancel_acked_ && !final_received_) || !error_.empty())
            return false;
        cancelled_ = false;
        cancel_acked_ = false;
        final_received_ = true;
        started_ = false;
        result_.clear();
    }
    if (pid_ <= 0 || writer_stopping_ || !final_received_ || !error_.empty())
        return false;
    return ::waitpid(static_cast<pid_t>(pid_), nullptr, WNOHANG) == 0;
}

bool LocalAsrClient::WriteAll(const std::string &line)
{
    const char *bytes = line.data();
    std::size_t remaining = line.size();
    while (remaining > 0)
    {
        const ssize_t written = ::write(stdin_fd_, bytes, remaining);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
        {
            if (errno != EPIPE)
                Fail("本地识别进程已停止响应。");
            return false;
        }
        bytes += written;
        remaining -= static_cast<std::size_t>(written);
    }
    return true;
}

bool LocalAsrClient::EnqueueLine(std::string line)
{
    {
        std::lock_guard lock(mutex_);
        if (cancelled_ || writer_stopping_)
            return false;
        write_queue_.push_back(std::move(line));
    }
    cv_.notify_one();
    return true;
}

void LocalAsrClient::WriterLoop()
{
    std::unique_lock lock(mutex_);
    for (;;)
    {
        cv_.wait(lock, [this] { return writer_stopping_ || !write_queue_.empty(); });
        if (writer_stopping_ && write_queue_.empty())
            break;
        if (write_queue_.empty())
            continue;
        std::string line = std::move(write_queue_.front());
        write_queue_.pop_front();
        lock.unlock();
        const bool ok = WriteAll(line);
        lock.lock();
        if (!ok)
            break;
    }
}

void LocalAsrClient::ReaderLoop()
{
    std::string pending;
    std::array<char, 8192> buffer{};
    for (;;)
    {
        const ssize_t count = ::read(stdout_fd_, buffer.data(), buffer.size());
        if (count > 0)
        {
            pending.append(buffer.data(), static_cast<std::size_t>(count));
            for (;;)
            {
                const auto newline = pending.find('\n');
                if (newline == std::string::npos)
                    break;
                std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                if (line.empty())
                    continue;
                nlohmann::json message = nlohmann::json::parse(line, nullptr, false);
                if (!message.is_object())
                    continue;
                const std::string type = message.value("type", std::string());
                if (type == "started")
                {
                    std::lock_guard lock(mutex_);
                    started_ = true;
                    cv_.notify_all();
                }
                else if (type == "partial")
                {
                    const std::string text = message.value("text", std::string());
                    TranscriptCallback callback;
                    {
                        std::lock_guard lock(mutex_);
                        callback = transcript_callback_;
                    }
                    if (callback)
                        callback(msime::voice::tidy_local_transcript(text));
                }
                else if (type == "final")
                {
                    std::lock_guard lock(mutex_);
                    result_ = message.value("text", std::string());
                    final_received_ = true;
                    cv_.notify_all();
                }
                else if (type == "cancelled")
                {
                    std::lock_guard lock(mutex_);
                    cancelled_ = true;
                    cancel_acked_ = true;
                    cv_.notify_all();
                }
                else if (type == "error")
                {
                    std::lock_guard lock(mutex_);
                    error_ = message.value("message", std::string("本地语音识别失败"));
                    cv_.notify_all();
                }
            }
        }
        else if (count == 0)
            break;
        else if (errno != EINTR)
            break;
    }
    {
        std::lock_guard lock(mutex_);
        if (!final_received_ && !cancel_acked_ && error_.empty())
            error_ = "本地识别进程意外退出。";
        cv_.notify_all();
    }
}

void LocalAsrClient::PushFloatSamples(const float *samples, std::size_t count)
{
    if (!samples || count == 0)
        return;
    for (std::size_t offset = 0; offset < count; offset += kMaxAudioChunkSamples)
    {
        const std::size_t chunk = (std::min)(kMaxAudioChunkSamples, count - offset);
        std::vector<std::uint8_t> bytes(chunk * 2);
        for (std::size_t i = 0; i < chunk; ++i)
        {
            const float sample = samples[offset + i];
            const float clamped = std::isfinite(sample) ? (std::max)(-1.0f, (std::min)(1.0f, sample)) : 0.0f;
            const auto value = static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lrint(clamped * 32767.0f)));
            bytes[2 * i] = static_cast<std::uint8_t>(value & 0xff);
            bytes[2 * i + 1] = static_cast<std::uint8_t>(value >> 8);
        }
        EnqueueLine(nlohmann::json{{"op", "audio"}, {"pcm16", Base64Encode(bytes.data(), bytes.size())}}.dump() +
                    "\n");
    }
}

std::string LocalAsrClient::Finish()
{
    {
        std::lock_guard lock(mutex_);
        if (cancelled_)
            return {};
    }
    EnqueueLine(nlohmann::json{{"op", "finish"}}.dump() + "\n");
    std::unique_lock lock(mutex_);
    cv_.wait_for(lock, std::chrono::seconds(180), [this] {
        return final_received_ || cancelled_ || !error_.empty();
    });
    if (!error_.empty())
        return {};
    return result_;
}

std::string LocalAsrClient::LastError() const
{
    std::lock_guard lock(mutex_);
    return error_;
}

void LocalAsrClient::Fail(const std::string &error)
{
    std::lock_guard lock(mutex_);
    if (error_.empty())
        error_ = error;
    cv_.notify_all();
}

void LocalAsrClient::Cancel()
{
    {
        std::lock_guard lock(mutex_);
        if (cancelled_ || final_received_)
            return;
        cancelled_ = true;
        cancel_acked_ = false;
        write_queue_.clear();
        write_queue_.push_back(nlohmann::json{{"op", "cancel"}}.dump() + "\n");
    }
    cv_.notify_all();
}
