#include "clipboard/clipboard_history.h"
#include "utils/common_utils.h"

#include <Windows.h>

#include "platform/mac/named_lock.h"
#include "platform/mac/pasteboard.h"
#include "platform/mac/string_convert.h"

#include <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

namespace
{
// 与 config/ime_config_internal.h 的 ConfigFileLock 是同一把跨进程锁（参考实现是同名的 Win32 互斥量）。
constexpr char kConfigMutexName[] = "MetasequoiaIme.ConfigFile";
constexpr char kStoreMutexName[] = "MetasequoiaIme.ClipboardHistory";
// 参考实现收到 WM_CLIPBOARDUPDATE 后等 80ms 再读（让写剪贴板的程序把所有格式放完）。macOS 没有
// 剪贴板变化通知，只能轮询 NSPasteboard.changeCount：每 kPollIntervalMs 看一次，变了之后同样等
// kCaptureDebounceMs 再读。
constexpr unsigned kPollIntervalMs = 500;
constexpr unsigned kCaptureDebounceMs = 80;

// 参考实现：CreateMutexW + WaitForSingleObject(5000)。
class NamedMutex
{
  public:
    explicit NamedMutex(const char *name) : lock_(name, 5000)
    {
    }

    explicit operator bool() const
    {
        return lock_.locked();
    }

  private:
    msime::mac::NamedMutexLock lock_;
};

std::filesystem::path LocalAppDataDir()
{
    const std::wstring path = CommonUtils::get_ime_data_path_w();
    if (path.empty())
        return {};
    return std::filesystem::path(path);
}

std::filesystem::path ConfigPath()
{
    return LocalAppDataDir() / L"config.toml";
}

std::string WideToUtf8(const std::wstring &text)
{
    return msime::text::WideToUtf8(text);
}

std::wstring Utf8ToWide(const std::string &text)
{
    return msime::text::Utf8ToWide(text);
}

std::string TrimCopy(std::string value)
{
    const size_t first = value.find_first_not_of(" \t\r");
    if (first == std::string::npos)
        return {};
    const size_t last = value.find_last_not_of(" \t\r");
    return value.substr(first, last - first + 1);
}

std::string Unquote(std::string value)
{
    value = TrimCopy(std::move(value));
    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
        return value.substr(1, value.size() - 2);
    return value;
}

bool ParseBoolToken(std::string value)
{
    value = Unquote(std::move(value));
    for (char &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value == "true" || value == "1" || value == "yes" || value == "on";
}

std::string JsonEscape(const std::string &text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char ch : text)
    {
        switch (ch)
        {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20)
            {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                out += buf;
            }
            else
            {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

bool HexValue(char ch, int &value)
{
    if (ch >= '0' && ch <= '9')
    {
        value = ch - '0';
        return true;
    }
    if (ch >= 'a' && ch <= 'f')
    {
        value = ch - 'a' + 10;
        return true;
    }
    if (ch >= 'A' && ch <= 'F')
    {
        value = ch - 'A' + 10;
        return true;
    }
    return false;
}

bool ParseJsonString(const std::string &text, size_t &index, std::string &value)
{
    if (index >= text.size() || text[index] != '"')
        return false;
    ++index;
    value.clear();
    while (index < text.size())
    {
        const char ch = text[index++];
        if (ch == '"')
            return true;
        if (ch != '\\')
        {
            value.push_back(ch);
            continue;
        }
        if (index >= text.size())
            return false;
        const char escaped = text[index++];
        switch (escaped)
        {
        case '"':
        case '\\':
        case '/':
            value.push_back(escaped);
            break;
        case 'n':
            value.push_back('\n');
            break;
        case 'r':
            value.push_back('\r');
            break;
        case 't':
            value.push_back('\t');
            break;
        case 'u': {
            if (index + 4 > text.size())
                return false;
            int code = 0;
            for (int i = 0; i < 4; ++i)
            {
                int digit = 0;
                if (!HexValue(text[index++], digit))
                    return false;
                code = (code << 4) | digit;
            }
            if (code < 0x80)
                value.push_back(static_cast<char>(code));
            else
                value += WideToUtf8(std::wstring(1, static_cast<wchar_t>(code)));
            break;
        }
        default:
            return false;
        }
    }
    return false;
}

std::vector<std::wstring> ParseJsonArray(const std::string &text)
{
    std::vector<std::wstring> items;
    size_t index = 0;
    while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
        ++index;
    if (index >= text.size() || text[index] != '[')
        return items;
    ++index;
    while (index < text.size())
    {
        while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
            ++index;
        if (index < text.size() && text[index] == ']')
            break;
        std::string utf8;
        if (!ParseJsonString(text, index, utf8))
            break;
        auto wide = Utf8ToWide(utf8);
        if (!wide.empty())
            items.push_back(std::move(wide));
        while (index < text.size() && std::isspace(static_cast<unsigned char>(text[index])))
            ++index;
        if (index < text.size() && text[index] == ',')
            ++index;
    }
    return items;
}

std::string SerializeJsonArray(const std::vector<std::wstring> &items)
{
    std::ostringstream out;
    out << "[\n";
    for (size_t i = 0; i < items.size(); ++i)
    {
        out << "  \"" << JsonEscape(WideToUtf8(items[i])) << '"';
        if (i + 1 < items.size())
            out << ',';
        out << '\n';
    }
    out << "]\n";
    return out.str();
}

bool WriteStoreUnlocked(const std::vector<std::wstring> &items)
{
    const auto path = ClipboardHistory::StorePath();
    if (path.empty())
        return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    const std::string payload = SerializeJsonArray(items);
    output.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    return static_cast<bool>(output);
}

std::wstring NormalizeClipboardText(std::wstring text)
{
    while (!text.empty() && (text.back() == L'\0' || text.back() == L'\r'))
        text.pop_back();
    if (text.size() > ClipboardHistory::kMaxChars)
    {
        size_t cut = ClipboardHistory::kMaxChars;
        // wchar_t is UTF-16 here, so the cut can land between a surrogate pair and leave a lone high
        // surrogate, which is not valid UTF-16 and does not survive being written out and read back.
        // Drop the incomplete character rather than half of it.
        if (cut > 0 && text[cut - 1] >= 0xD800 && text[cut - 1] <= 0xDBFF)
            --cut;
        text.resize(cut);
    }
    return text;
}

bool WriteEnabledFlag(bool enabled)
{
    NamedMutex lock(kConfigMutexName);
    if (!lock)
        return false;

    const auto path = ConfigPath();
    if (path.empty())
        return false;

    std::ifstream input(path, std::ios::binary);
    std::string text;
    if (input)
        text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    input.close();

    const std::string replacement = enabled ? "true" : "false";
    bool in_utility = false;
    size_t line_begin = 0;
    bool replaced = false;
    size_t utility_header_end = std::string::npos;

    auto is_section = [](const std::string &line, const char *name) {
        const std::string trimmed = TrimCopy(line);
        return trimmed == name;
    };

    while (line_begin < text.size())
    {
        size_t line_end = text.find('\n', line_begin);
        if (line_end == std::string::npos)
            line_end = text.size();
        const std::string line = text.substr(line_begin, line_end - line_begin);
        const std::string trimmed = TrimCopy(line);
        if (!trimmed.empty() && trimmed.front() == '[')
        {
            in_utility = is_section(line, "[utility]");
            if (in_utility)
                utility_header_end = line_end == text.size() ? text.size() : line_end + 1;
        }
        else if (in_utility)
        {
            const size_t equals = trimmed.find('=');
            if (equals != std::string::npos && TrimCopy(trimmed.substr(0, equals)) == "clipboard_history")
            {
                const size_t eq_pos = text.find('=', line_begin);
                if (eq_pos != std::string::npos && eq_pos < line_end)
                {
                    size_t value_begin = eq_pos + 1;
                    while (value_begin < line_end && (text[value_begin] == ' ' || text[value_begin] == '\t'))
                        ++value_begin;
                    size_t value_end = line_end;
                    while (value_end > value_begin &&
                           (text[value_end - 1] == ' ' || text[value_end - 1] == '\t' || text[value_end - 1] == '\r'))
                    {
                        --value_end;
                    }
                    const size_t comment = text.find('#', value_begin);
                    if (comment != std::string::npos && comment < value_end)
                        value_end = comment;
                    while (value_end > value_begin && (text[value_end - 1] == ' ' || text[value_end - 1] == '\t'))
                        --value_end;
                    text.replace(value_begin, value_end - value_begin, replacement);
                    replaced = true;
                    break;
                }
            }
        }
        line_begin = line_end == text.size() ? text.size() : line_end + 1;
    }

    if (!replaced)
    {
        const std::string line = "clipboard_history = " + replacement + "\n";
        if (utility_header_end != std::string::npos)
            text.insert(utility_header_end, line);
        else
            text += "\n[utility]\n" + line;
    }

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(output);
}

struct MonitorState
{
    std::mutex mutex;
    dispatch_queue_t queue = nullptr;
    dispatch_source_t timer = nullptr;
    std::atomic<bool> running{false};
    long lastSequence = 0;
    // 发现变化后等一个去抖间隔再读，期间又变了就重新计时（参考实现里 SetTimer 被重复调用的效果）。
    long pendingSequence = 0;
};

MonitorState g_monitor;

// 参考实现：IsClipboardFormatAvailable(CF_UNICODETEXT) → GetClipboardSequenceNumber →
// OpenClipboard / GetClipboardData(CF_UNICODETEXT)。macOS 上是 changeCount 与 stringForType。
// 带「隐藏 / 临时」标记的内容（密码管理器复制的密码）不进历史。
void CaptureClipboardText(long sequence)
{
    if (!ClipboardHistory::IsEnabled())
        return;
    if (sequence == g_monitor.lastSequence)
        return;
    g_monitor.lastSequence = sequence;
    if (msime::mac::pasteboard::IsConcealedOrTransient())
        return;

    std::wstring text;
    if (auto value = msime::mac::pasteboard::ReadString())
        text = std::move(*value);

    text = NormalizeClipboardText(std::move(text));
    if (!text.empty())
        ClipboardHistory::AddText(std::move(text));
}

// 定时器回调，跑在监视器自己的串行队列上（对应参考实现的监视线程）。发现 changeCount 变了就
// 在 kCaptureDebounceMs 之后读一次（参考实现 WM_CLIPBOARDUPDATE → SetTimer(80ms) → WM_TIMER），
// 去抖期间又变了，读的时候取的就是最新的那一份。
void PollClipboard()
{
    if (!g_monitor.running || g_monitor.pendingSequence != 0)
        return;
    const long sequence = msime::mac::pasteboard::ChangeCount();
    if (sequence == g_monitor.lastSequence)
        return;
    g_monitor.pendingSequence = sequence;
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, kCaptureDebounceMs * NSEC_PER_MSEC), g_monitor.queue, nullptr,
                     [](void *) {
                         g_monitor.pendingSequence = 0;
                         if (g_monitor.running)
                             CaptureClipboardText(msime::mac::pasteboard::ChangeCount());
                     });
}
} // namespace

std::filesystem::path ClipboardHistory::StorePath()
{
    const auto dir = LocalAppDataDir();
    if (dir.empty())
        return {};
    return dir / L"clipboard_history.json";
}

std::vector<std::wstring> ClipboardHistory::Load()
{
    NamedMutex lock(kStoreMutexName);
    if (!lock)
        return {};
    const auto path = StorePath();
    if (path.empty())
        return {};
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return {};
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    auto items = ParseJsonArray(text);
    if (items.size() > kMaxItems)
        items.resize(kMaxItems);
    return items;
}

bool ClipboardHistory::AddText(std::wstring text)
{
    text = NormalizeClipboardText(std::move(text));
    if (text.empty() || !IsEnabled())
        return false;

    NamedMutex lock(kStoreMutexName);
    if (!lock)
        return false;

    std::vector<std::wstring> items;
    const auto path = StorePath();
    if (!path.empty())
    {
        std::ifstream input(path, std::ios::binary);
        if (input)
        {
            const std::string payload((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            items = ParseJsonArray(payload);
        }
    }

    if (!items.empty() && items.front() == text)
        return false;

    items.erase(std::remove(items.begin(), items.end(), text), items.end());
    items.insert(items.begin(), std::move(text));
    if (items.size() > kMaxItems)
        items.resize(kMaxItems);
    return WriteStoreUnlocked(items);
}

bool ClipboardHistory::RemoveText(const std::wstring &text)
{
    if (text.empty())
        return false;
    NamedMutex lock(kStoreMutexName);
    if (!lock)
        return false;

    std::vector<std::wstring> items;
    const auto path = StorePath();
    if (!path.empty())
    {
        std::ifstream input(path, std::ios::binary);
        if (input)
        {
            const std::string payload((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            items = ParseJsonArray(payload);
        }
    }
    const auto before = items.size();
    items.erase(std::remove(items.begin(), items.end(), text), items.end());
    if (items.size() == before)
        return false;
    return WriteStoreUnlocked(items);
}

void ClipboardHistory::Clear()
{
    NamedMutex lock(kStoreMutexName);
    if (!lock)
        return;
    const auto path = StorePath();
    if (path.empty())
        return;
    std::error_code error;
    if (!std::filesystem::exists(path, error))
        return;
    WriteStoreUnlocked({});
}

bool ClipboardHistory::IsEnabled()
{
    const auto path = ConfigPath();
    if (path.empty())
        return false;
    std::ifstream input(path);
    if (!input)
        return false;

    bool in_utility = false;
    for (std::string line; std::getline(input, line);)
    {
        const std::string trimmed = TrimCopy(line);
        if (!trimmed.empty() && trimmed.front() == '[')
        {
            in_utility = trimmed == "[utility]";
            continue;
        }
        if (!in_utility || trimmed.empty() || trimmed.front() == '#')
            continue;
        const size_t equals = trimmed.find('=');
        if (equals == std::string::npos)
            continue;
        if (TrimCopy(trimmed.substr(0, equals)) != "clipboard_history")
            continue;
        std::string value = trimmed.substr(equals + 1);
        const size_t comment = value.find('#');
        if (comment != std::string::npos)
            value.resize(comment);
        return ParseBoolToken(std::move(value));
    }
    return false;
}

bool ClipboardHistory::SetEnabled(bool enabled)
{
    if (!WriteEnabledFlag(enabled))
        return false;
    if (!enabled)
        Clear();
    ClipboardMonitor::Sync(enabled);
    return true;
}

std::filesystem::file_time_type ClipboardHistory::StoreWriteTime()
{
    std::error_code error;
    const auto time = std::filesystem::last_write_time(StorePath(), error);
    return error ? std::filesystem::file_time_type{} : time;
}

std::filesystem::file_time_type ClipboardHistory::ConfigWriteTime()
{
    std::error_code error;
    const auto time = std::filesystem::last_write_time(ConfigPath(), error);
    return error ? std::filesystem::file_time_type{} : time;
}

void ClipboardMonitor::Start()
{
    std::lock_guard<std::mutex> lock(g_monitor.mutex);
    if (g_monitor.running)
        return;
    if (g_monitor.queue == nullptr)
        g_monitor.queue = dispatch_queue_create("com.metasequoiaime.clipboard-monitor", DISPATCH_QUEUE_SERIAL);
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, g_monitor.queue);
    if (timer == nullptr)
        return;
    // 启动时的剪贴板内容不算新复制（参考实现在监视线程起来时同样先记下当前序号）。
    g_monitor.lastSequence = msime::mac::pasteboard::ChangeCount();
    g_monitor.pendingSequence = 0;
    g_monitor.running = true;
    // 允许 100ms 的合并误差，让系统把唤醒和别的定时器对齐，省电。
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, kPollIntervalMs * NSEC_PER_MSEC),
                              kPollIntervalMs * NSEC_PER_MSEC, 100 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler_f(timer, [](void *) { PollClipboard(); });
    dispatch_resume(timer);
    g_monitor.timer = timer;
}

void ClipboardMonitor::Stop()
{
    std::lock_guard<std::mutex> lock(g_monitor.mutex);
    if (!g_monitor.running && g_monitor.timer == nullptr)
        return;
    g_monitor.running = false;
    if (g_monitor.timer != nullptr)
    {
        dispatch_source_cancel(g_monitor.timer);
        // 等正在执行的那一次回调结束（对应参考实现 WaitForSingleObject 等监视线程退出）。
        dispatch_sync_f(g_monitor.queue, nullptr, [](void *) {});
        dispatch_release(g_monitor.timer);
        g_monitor.timer = nullptr;
    }
}

void ClipboardMonitor::Sync(bool enabled)
{
    if (enabled)
        Start();
    else
        Stop();
}

bool ClipboardMonitor::IsRunning()
{
    return g_monitor.running;
}
