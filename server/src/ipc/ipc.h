#pragma once

// macOS：参考实现 server/src/ipc/ipc.h 的对应物。命名管道没有了（见 ipc/inproc_transport.h），
// 这里保留 server 侧的连接状态（客户端登记、协商结果、激活纪元、焦点令牌）和对外 API：
// SendToTsf*/Broadcast*/Negotiated*/ActivatePipeClient… 这些函数名与参数与参考实现一致，
// 其他模块（voice-input、settings/update_check、window/…）照旧调用。改了签名的只有原来带
// HANDLE 的注册函数（Register*PipeClient / UnregisterPipeClientHandle），见 docs/porting-log.md。

#include "ipc_protocol_limits.h"
#include "voice_composition_pipe.h"

#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/contracts/windows_ipc.h"

// 参考实现的管道访问掩码与 DACL 生成函数。macOS 上没有命名管道，这两项不再用于创建端点，
// 但保留为纯函数（协议常量测试仍核对它们的取值）。
#ifndef FILE_READ_DATA
#define FILE_READ_DATA 0x0001u
#endif
#ifndef FILE_WRITE_DATA
#define FILE_WRITE_DATA 0x0002u
#endif
#ifndef FILE_APPEND_DATA
#define FILE_APPEND_DATA 0x0004u
#endif
#ifndef FILE_CREATE_PIPE_INSTANCE
#define FILE_CREATE_PIPE_INSTANCE 0x0004u
#endif
#ifndef FILE_READ_EA
#define FILE_READ_EA 0x0008u
#endif
#ifndef FILE_WRITE_EA
#define FILE_WRITE_EA 0x0010u
#endif
#ifndef FILE_READ_ATTRIBUTES
#define FILE_READ_ATTRIBUTES 0x0080u
#endif
#ifndef FILE_WRITE_ATTRIBUTES
#define FILE_WRITE_ATTRIBUTES 0x0100u
#endif
#ifndef READ_CONTROL
#define READ_CONTROL 0x00020000u
#endif
#ifndef SYNCHRONIZE
#define SYNCHRONIZE 0x00100000u
#endif
#ifndef STANDARD_RIGHTS_READ
#define STANDARD_RIGHTS_READ READ_CONTROL
#endif
#ifndef STANDARD_RIGHTS_WRITE
#define STANDARD_RIGHTS_WRITE READ_CONTROL
#endif
#ifndef FILE_GENERIC_READ
#define FILE_GENERIC_READ (STANDARD_RIGHTS_READ | FILE_READ_DATA | FILE_READ_ATTRIBUTES | FILE_READ_EA | SYNCHRONIZE)
#endif
#ifndef FILE_GENERIC_WRITE
#define FILE_GENERIC_WRITE                                                                                             \
    (STANDARD_RIGHTS_WRITE | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA | FILE_APPEND_DATA | SYNCHRONIZE)
#endif

namespace FanyImeIpc
{
inline constexpr DWORD kPipeClientAccessMask =
    (FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~static_cast<DWORD>(FILE_CREATE_PIPE_INSTANCE);
static_assert(kPipeClientAccessMask == 0x0012019Bu,
              "The connect-only pipe mask must stay equal to the hexadecimal form spelled in the SDDL below");

inline std::wstring BuildPipeSecurityDescriptorSddl(const std::wstring &owner_sid)
{
    if (owner_sid.empty())
    {
        return std::wstring();
    }

    return L"S:(ML;;NW;;;LW)D:(A;;FA;;;SY)(A;;FA;;;" + owner_sid + L")(A;;0x12019b;;;AC)";
}
} // namespace FanyImeIpc

// 参考实现的反向管道缓冲容量。进程内端点不限长度（帧直接排进主线程队列），常量保留以便协议
// 测试照旧核对「至少能排下这么多帧」的约定。
inline constexpr DWORD FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY = 64;
inline constexpr DWORD FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY = 32;

// 当前任务的 Main 帧（参考实现里由管道读线程写、worker 线程在任务开始时覆盖）。只在 worker 线程读写。
inline FanyImeNamedpipeData namedpipeData;

static_assert(sizeof(FanyImeNamedpipeDataToTsf) * FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY >=
                  sizeof(FanyImeNamedpipeDataToTsf) * 64,
              "The TSF reply pipe must buffer at least 64 complete replies");
static_assert(sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY >=
                  sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * 16,
              "The TSF worker pipe must buffer at least 16 complete notifications");

int InitIpc();
bool NegotiateMainPipeClient(const FanyImeNamedpipeData &hello, uint64_t registration_id);
int CloseIpc();
int WriteDataToSharedMemory(              //
    const std::wstring &candidate_string, //
    bool write_flag                       //
);
/*
    read_flag:
        firth bit: read keycode
        second bit: read modifiers_down
        third bit: read point
        fourth bit: read pinyin_length
        fifth bit: read pinyin_string
*/
int ReadDataFromSharedMemory(UINT read_flag);
int ReadDataFromNamedPipe(UINT read_flag);

// 进程内端点注册（对应参考实现 RegisterMainPipeClient / RegisterToTsfPipeClient /
// RegisterToTsfWorkerThreadPipeClient，原来的 HANDLE 参数换成「这个 client 的 sink」——由
// FanyImeInproc 按 client_id 找到）。返回注册号，0 表示失败。
uint64_t RegisterMainPipeClient(uint64_t client_id);
uint64_t RegisterToTsfPipeClient(uint64_t client_id);
uint64_t RegisterToTsfWorkerThreadPipeClient(uint64_t client_id);
// True only when this main-pipe client's versioned hello advertised the
// optional CompositionRestore capability. Server-to-client replies that older
// DLLs would reject must be gated on it.
bool ClientNegotiatedCompositionRestore(uint64_t client_id);
bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id);
bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id);
bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id);
bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id);
// True only for a versioned client that advertised CaretStateIndicator, i.e.
// its character-set shortcut KeyEvent carries a caret anchor in point[].
bool ClientNegotiatedCaretStateIndicator(uint64_t client_id);
// Only clients that advertised the language-switch destination reply can receive it.
bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id);
bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id);
bool ClientNegotiatedInputStateShortcuts(uint64_t client_id);
bool ClientNegotiatedTemporaryJapanese(uint64_t client_id);
bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id);
bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id);
bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id);
// Whether the client understands NormalVerbatim candidate replies and keeps quick phrases out of width conversion.
bool ClientNegotiatedVerbatimCandidate(uint64_t client_id);
bool ClientNegotiatedVoiceInsertReceipt(uint64_t client_id);
struct PipeClientActivation
{
    uint64_t client_id = 0;
    uint64_t epoch = 0;
    bool changed = false;
    uint64_t focus_token = 0;
};

struct PipeClientUnregisterResult
{
    bool removed = false;
    uint64_t deactivation_epoch = 0;
};

PipeClientUnregisterResult UnregisterPipeClientHandle(uint64_t client_id, UINT pipe_role, uint64_t registration_id);
bool IsPipeClientRegistrationCurrent(uint64_t client_id, UINT pipe_role, uint64_t registration_id);
PipeClientActivation ActivatePipeClient(uint64_t client_id, uint64_t main_registration_id,
                                        bool wait_for_reverse_pipe = false, uint64_t focus_token = 0,
                                        bool update_focus_token = false);
uint64_t DeactivatePipeClient(uint64_t client_id, uint64_t main_registration_id);
uint64_t DeactivatePipeClientByFocusToken(uint64_t client_id, uint64_t focus_token);
uint64_t ResolvePipeClientTerminalDeactivationEpoch(uint64_t client_id, uint64_t transition_epoch = 0);
// Terminal deactivation from a client that does not own routing, accepted only
// because it comes from the user's foreground thread. See the call site.
uint64_t DeactivatePipeRouteForForegroundClient(uint64_t client_id, uint64_t main_registration_id);
// macOS: the user switched to another input method. Retires whichever route is
// left, even when its client has already suspended or disconnected.
uint64_t RetirePipeRouteForInputMethodSwitch();
PipeClientActivation GetActivePipeClient();
bool IsActivePipeClient(uint64_t client_id, uint64_t activation_epoch = 0);
bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch);
// Whether the focused window's input thread belongs to a TSF client that is still
// connected. macOS: whether the IMK controller that owns keyboard focus
// (FanyImeInproc::SetForegroundClient) is a connected client.
bool IsForegroundInputThreadConnectedPipeClient();
// Whether this one client owns the focused window's input thread. macOS: the
// controller reported by FanyImeInproc::SetForegroundClient.
bool PipeClientOwnsForegroundInput(uint64_t client_id);
void ShutdownPipeClients();
bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type, uint64_t request_id,
                                 const std::wstring &pipeData);
bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type, const std::wstring &pipeData);
bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                             const std::wstring &pipeData);
// Full-snapshot voice composition. Frames are written under one worker lock so
// the TIP can assemble them before touching ITfComposition.
bool SendVoiceCompositionToTsfWorker(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                     const std::wstring &text);
void SendToTsfViaNamedpipe(UINT msg_type, const std::wstring &pipeData);
void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData);
// Config-style notifications must reach every connected TIP, not only the
// currently focused client (settings UI often steals activation).
void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData,
                                            uint64_t excluded_client_id = 0);
// Sends active language and scheme-dependent key policies without reloading a session.
void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id = 0);
// Sends the legacy cycle flag ("0") to clients that negotiated LanguageSwitchRequest and
// LanguageSwitchTargetChanged to clients that negotiated LanguageSwitchTarget.
// A non-zero activation_epoch also requires that activation to be current.
bool SendLanguageSwitchState(uint64_t client_id, uint64_t activation_epoch = 0);
void BroadcastLanguageSwitchState();

namespace Global
{
inline UINT Keycode = 0;
inline WCHAR Wch = 0;
inline UINT ModifiersDown = 0;
inline int Point[2] = {100, 100};
inline int PinyinLength = 0;
inline std::wstring PinyinString = L"";
inline std::wstring CandidateString = L"";

namespace DataFromServerMsgType = FanyImeReplyType;

inline UINT MsgTypeToTsf = DataFromServerMsgType::Normal; // 默认为 Normal

namespace DataFromServerMsgTypeToTsfWorkerThread = FanyImeWorkerReplyType;

} // namespace Global
