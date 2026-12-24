#pragma once

// 进程内传输：替代参考实现的 Main / ToTsf / ToTsfWorker / Aux / Diagnostic / Stats 六条命名管道。
//
// 参考实现里 TSF DLL（宿主进程）和 Server（独立进程）之间是命名管道：
//   Main          TSF → Server  FanyImeNamedpipeData（键、生命周期、候选窗显示/移动/隐藏……）
//   ToTsf         Server → TSF  FanyImeNamedpipeDataToTsf（按 request_id 配对的回复）
//   ToTsfWorker   Server → TSF  FanyImeNamedpipeDataToTsfWorkerThread（主动推送：模式切换、配置派生的
//                               按键策略、InsertText、语音组字……）
//   Aux / Diagnostic / Stats   会话无关的旁路通道
//
// macOS 上两侧在同一个进程里：IMK 控制器（前端，主线程）与 server 逻辑（server 线程 + 原样保留的
// worker 线程）。这个头是两侧唯一共享的传输接口（见 docs/PORTING.md「进程模型」）：
//
//   * 前端每个 IMK 控制器调用 Connect() 得到一个 client_id，相当于参考实现里一个 TSF 线程连上了
//     ToTsf + ToTsfWorker 两条反向管道（各自收到 PipeReady，worker 端随后收到全套配置帧）。
//   * PostMain() 把一帧 Main 数据按 FIFO 投递到 server 线程，立即返回；server 线程执行参考实现
//     MainPipeClientThread 的那段帧处理（握手、激活/停用、按键入队……）。
//   * 回复与推送帧经 ClientSink 回到主线程，顺序与 server 侧写出的顺序一致。
//   * client_id、激活纪元（activation epoch）、焦点令牌（focus token，ClientActivated 的 request_id）
//     的语义与参考实现完全一致，过期回复的防护照常生效。
//   * 主线程绝不能同步等待 server 线程：选词时 worker 线程会等主线程的「已绘制代次」回声。
//
// 握手与能力协商保持参考实现的语义（engine/contracts/ipc_negotiation.h）：前端在 Connect() 之后
// 发版本化 ClientHello，等 ProtocolReady（经 OnReply 回来，request_id 与 hello 相同）之后才发键。
// 进程内前端声明全部能力位（kInprocClientCapabilities）。
//
// 唯一新增的语义是 OnRequestSettled：参考实现的 TSF 只能靠超时（50ms 软等待、1500ms 提交窗口）判断
// 「这个键不会再有回复了」，进程内可以精确知道——worker 线程处理完一个 KeyEvent/InputStateAction
// 任务后（或该帧在路由阶段被丢弃时），对这个 request_id 发一次 OnRequestSettled，它一定排在该任务
// 产生的全部回复之后到达。前端据此代替超时，opcode 与回复内容都不变。

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/windows_ipc.h"

namespace FanyImeInproc
{
// 进程内前端声明的能力：参考实现 server 支持的全部能力位。
inline constexpr std::uint32_t kInprocClientCapabilities =
    FanyImeProtocol::Capabilities | FanyImeProtocol::CharacterSetShortcut | FanyImeProtocol::CompositionRestore |
    FanyImeProtocol::CaretStateIndicator | FanyImeProtocol::LanguageSwitchRequest |
    FanyImeProtocol::LanguageSwitchTarget | FanyImeProtocol::InputStateShortcuts |
    FanyImeProtocol::TemporaryJapaneseLongVowel | FanyImeProtocol::ReverseTemporaryInput |
    FanyImeProtocol::JapaneseCandidateKeys | FanyImeProtocol::JapaneseScriptKeys |
    FanyImeProtocol::JapaneseStandaloneMarks | FanyImeProtocol::JapaneseBracketCandidates |
    FanyImeProtocol::JapaneseUnitEditing |
    FanyImeProtocol::JapaneseKanaLayout | FanyImeProtocol::JapaneseModeShortcut |
    FanyImeProtocol::VerbatimCandidate | FanyImeProtocol::VoiceInsertReceipt;

// 一个客户端（一个 IMK 控制器）的接收端。所有回调都在主线程执行（测试可用 SetMainExecutor 换成
// 自己的队列），同一客户端的帧按 server 写出的顺序到达。回调里可以再调用本头的任何函数。
class ClientSink
{
  public:
    virtual ~ClientSink() = default;
    // ToTsf：FanyImeReplyType 的 opcode，包括注册期的 PipeReady 与 ProtocolReady/ProtocolMismatch。
    // ProtocolReady/Mismatch 的 payload 是 ipc_negotiation.h 里 Reply() 写进 candidate_string 的前 6 个
    // UTF-16 码元（逐个放进 wchar_t），用 ProtocolReplyFromPayload 还原。
    virtual void OnReply(std::uint32_t msg_type, std::uint64_t request_id, const std::wstring &payload) = 0;
    // ToTsfWorker：FanyImeWorkerReplyType 的 opcode。语音组字的分帧照旧（voice_composition_pipe.h），
    // 一个快照的全部帧连续到达。
    virtual void OnWorker(std::uint32_t msg_type, const std::wstring &payload) = 0;
    // 见文件头：request_id 的全部回复都已送达，之后不会再有。
    virtual void OnRequestSettled(std::uint64_t request_id) = 0;
    // server 侧断开了这个客户端（Main 帧非法、服务停止、端点被替换……），相当于参考实现里 worker 管道
    // 读失败（WM_IpcWorkerDisconnected）。之后这个 client_id 不再可用，前端需要重新 Connect。
    virtual void OnDisconnected()
    {
    }
};

// 把 ProtocolReady/Mismatch 回复的 payload 还原成线格式结构，交给 FanyImeProtocol::AcceptReply 等函数。
FanyImeNamedpipeDataToTsf ProtocolReplyFromPayload(std::uint32_t msg_type, std::uint64_t request_id,
                                                  const std::wstring &payload);

// 注册一个客户端：分配 client_id，登记 reply 与 worker 两个反向端点（各推送一帧 PipeReady，worker 端
// 随后推送全套配置帧，与参考实现 RegisteredPipeMonitorThread 一致）。sink 由调用方持有，传输层只
// 保留弱引用；sink 销毁后发往它的帧被丢弃，相当于管道断开。服务未运行时返回 0。
std::uint64_t Connect(std::weak_ptr<ClientSink> sink);
// 断开：相当于三条管道都关闭（server 侧注销端点，必要时入队 ClientSuspended）。在 server 线程上
// 按 FIFO 执行，排在这个客户端之前投递的帧之后。
void Disconnect(std::uint64_t client_id);
// Main 帧：投递到 server 线程，立即返回。frame.client_id 由传输层填写。服务未运行或客户端未注册时
// 返回 false（相当于参考实现的 DefinitelyNotSent）。
bool PostMain(std::uint64_t client_id, const FanyImeNamedpipeData &frame);

// 「用户正在看的那个输入线程」：参考实现用 GetForegroundWindow + GUI 线程信息判断某个 client 是否
// 拥有前台输入（PipeClientOwnsForegroundInput）。macOS 上由前端在 activateServer/deactivateServer
// 时设置当前拥有键盘焦点的客户端；0 表示没有。
void SetForegroundClient(std::uint64_t client_id);
std::uint64_t ForegroundClient();

// TSF 诊断日志批次（替代 Diagnostic 管道）：前端开启诊断日志时把行交给 server 的 DiagnosticLog。
void SubmitTsfDiagnosticLines(const std::wstring &lines);
// 输入统计帧（替代 Stats 管道）：FanyImeStatsBatchHeader + events，与线格式逐字节相同。
void SubmitStatsFrame(std::vector<std::uint8_t> frame);

// ---------------------------------------------------------------------------------------------
// 以下只给 server 侧（ipc.cpp、event_listener*.cpp、main.cpp）和测试用。
// ---------------------------------------------------------------------------------------------

// 主线程执行器：默认是 msime::mac::PostToMainThread。测试可以换成手动排空的队列。
using MainExecutor = std::function<void(std::function<void()>)>;
void SetMainExecutor(MainExecutor executor);
void PostToClientThread(std::function<void()> task);

// server 线程：StartServerThread 之后 PostMain 才可用。StopServerThread 排空已投递的帧后退出。
// frame_handler 在 server 线程上执行，参数与参考实现 MainPipeClientThread 的循环体一致。
struct MainFrameHandlers
{
    // 返回值是这个客户端的 Main 注册号（RegisterMainPipeClient 的返回值），0 表示握手失败。
    std::function<std::uint64_t(std::uint64_t client_id, const FanyImeNamedpipeData &hello)> hello;
    // 返回 false 相当于参考实现读线程 break：断开这个客户端的 Main 连接。
    std::function<bool(std::uint64_t client_id, std::uint64_t registration_id, const FanyImeNamedpipeData &frame)>
        frame;
    std::function<void(std::uint64_t client_id, std::uint64_t registration_id)> disconnect;
    // Connect() 在调用线程上登记两个反向端点；返回 false 时 Connect 失败。
    std::function<bool(std::uint64_t client_id)> connect;
};
bool StartServerThread(MainFrameHandlers handlers);
void StopServerThread();
bool IsServerThreadRunning();
// 在 server 线程上执行（排在已投递的帧之后）。
void PostToServerThread(std::function<void()> task);
bool IsOnServerThread();

// 某个客户端的 sink 还在吗（弱引用未过期）。
bool IsClientAlive(std::uint64_t client_id);
// server 侧写回复/推送：在主线程上调用该客户端 sink 的对应回调。sink 已销毁时返回 false
// （相当于管道写失败）。
bool DeliverReply(std::uint64_t client_id, std::uint32_t msg_type, std::uint64_t request_id, std::wstring payload);
bool DeliverWorker(std::uint64_t client_id, std::uint32_t msg_type, std::wstring payload);
bool DeliverWorkerBatch(std::uint64_t client_id, std::uint32_t msg_type, std::vector<std::wstring> payloads);
void DeliverRequestSettled(std::uint64_t client_id, std::uint64_t request_id);

// worker 线程每处理完一个任务（或任务被判过期丢弃）时调用；只有 KeyEvent/InputStateAction 任务
// 携带非零 request_id，会向客户端发 OnRequestSettled。
class ScopedRequestSettlement
{
  public:
    ScopedRequestSettlement(std::uint64_t client_id, std::uint64_t request_id)
        : client_id_(client_id), request_id_(request_id)
    {
    }
    ~ScopedRequestSettlement()
    {
        if (client_id_ != 0 && request_id_ != 0 && request_id_ != FANY_IME_NO_REQUEST_ID)
            DeliverRequestSettled(client_id_, request_id_);
    }
    ScopedRequestSettlement(const ScopedRequestSettlement &) = delete;
    ScopedRequestSettlement &operator=(const ScopedRequestSettlement &) = delete;

  private:
    std::uint64_t client_id_;
    std::uint64_t request_id_;
};

// 诊断与统计的接收方（server 侧在启动时设置；未设置时丢弃）。
void SetTsfDiagnosticSink(std::function<void(const std::wstring &)> sink);
void SetStatsFrameSink(std::function<void(const std::vector<std::uint8_t> &)> sink);
} // namespace FanyImeInproc
