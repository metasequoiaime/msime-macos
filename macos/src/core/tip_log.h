#pragma once

// 前端日志：写进 server 同一个 spdlog 默认 logger（~/Library/Logs/MetasequoiaIME/<进程名>.log）。
// 参考实现的 TSF DLL 把诊断行批量交给 server 的 DiagnosticLog（TsfDiagnosticLogChanged 打开时才写）；
// 前端的生命周期 / 失败路径这里直接记一行，按键内容不记。

#include <string>

#include <fmt/format.h>
#include <fmt/xchar.h>

void TipLogLine(const std::wstring &line);

#define TIP_LOG(...) TipLogLine(fmt::format(__VA_ARGS__))
