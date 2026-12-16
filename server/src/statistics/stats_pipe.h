#pragma once

// Input statistics intake. The wire contract lives in engine/contracts/windows_ipc.h.
//
// macOS：参考实现是一条会话级命名管道（TSF DLL 每攒一批就连上来写一帧，监听线程逐帧校验、汇总、
// 落库）。macOS 上 IMK 前端与 Server 在同一个进程里，管道换成进程内 API：前端直接交一帧
// （SubmitStatsFrame，同样的线格式与全部校验）或者交解码后的事件（SubmitStatsEvents）。处理在
// 一条后台串行线程上进行（对应原来的监听线程），调用方立即返回；分类、汇总、落库、保留期清理
// 的逻辑与参考实现完全一样。

#include "engine/contracts/windows_ipc.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MsimeStats
{
// BuildStatsPipeName appends the decimal session id to the contract prefix.
// macOS 上没有管道，保留它只为让共享契约的单测与参考实现一致。
inline std::wstring BuildStatsPipeName(uint32_t session_id)
{
    return std::wstring(FANY_IME_STATS_PIPE_NAME_PREFIX) + std::to_wstring(session_id);
}

// 参考实现：ProcessIdToSessionId。macOS：本进程的审计会话 id（getsid 不是登录会话），失败为 0。
uint32_t CurrentStatsSessionId();

// 交一帧（header + events，与 TSF DLL 写进管道的字节完全相同）。帧在调用线程上解码校验，
// 头部声明的 source_process_id 必须是本进程（原来是管道对端进程号）。通过校验后排队处理。
// 返回帧是否通过校验；处理结果（统计开关关着时丢弃）不反映在返回值里。
bool SubmitStatsFrame(const uint8_t *data, size_t size);

// 交解码后的事件。dropped_count 是前端自己丢掉的事件数（只记日志）。
void SubmitStatsEvents(std::vector<FanyImeStatsEvent> events, uint32_t dropped_count = 0);

// 参考实现的监听线程入口。macOS 上没有要监听的东西：立即返回。保留签名，ipc 侧原样调用也无害。
void StatsPipeEventListenerLoopThread();

// 处理完已排队的帧，然后释放共享的数据库句柄。进程退出前调用。
void ShutdownStatsPipe();
} // namespace MsimeStats
