#pragma once

#include <functional>
#include <string>

// 设置进程 → 输入法进程的文本通知通道，对应参考实现的 Aux 命名管道（FANY_IME_AUX_NAMED_PIPE）。
//
// 用一个具名 CFMessagePort（本机、本用户会话内可见）承载，每条消息是一段 UTF-8 文本，内容与
// 参考实现完全一致："ConfigChanged"、"CandidateSkinRefresh"、"InputSchemeChanged"、"RestartServer"、
// "StopServerForBackup"、"InstallUpdate|<安装包文件名>"、"ClearDictCache" 等。
//
// 服务端（输入法进程）调用 StartAuxListener 注册回调；回调总在 AppKit 主线程上执行（端口挂在主
// dispatch 队列上），对应参考实现 Aux 监听线程收到消息后 PostMessage 到 UI 线程的那一步。
// 客户端（设置 app，或输入法进程自己）调用 SendAuxMessage。发送方就是监听方所在的进程时不走
// 端口，直接把回调投递到主线程（参考实现里 serverProcessId == GetCurrentProcessId() 的分支）。
//
// 实现在 aux_channel.mm。
namespace msime::mac
{
// 端口名：com.metasequoiaime.inputmethod.MetasequoiaIME.aux。METASEQUOIA_IME_AUX_PORT_NAME 环境变量
// 可以覆盖（测试与开发版并存用，对应参考实现的 METASEQUOIA_IME_SETTINGS_INSTANCE 思路）。
std::string AuxPortName();

using AuxMessageHandler = std::function<void(const std::wstring &message)>;

// 注册本进程为监听方。已注册时替换回调并返回 true。端口名已被别的进程占用（另一个输入法实例
// 在跑）时返回 false。可在任何线程调用。
bool StartAuxListener(AuxMessageHandler handler);
// 注销并关闭端口。
void StopAuxListener();
// 本进程是否已注册为监听方。
bool IsAuxListenerRunning();

// 发送一条消息。timeout_seconds 是等待对端接收的上限（参考实现的 WaitNamedPipe 200ms）。
// 对端不存在或超时返回 false：这条通知只是「尽快处理一下」的提示，配置本身已经落盘。
bool SendAuxMessage(const std::wstring &message, double timeout_seconds = 0.2);
// 同上，但强制走端口，即使本进程就是监听方（测试用）。
bool SendAuxMessageViaPort(const std::wstring &message, double timeout_seconds = 0.2);
} // namespace msime::mac
