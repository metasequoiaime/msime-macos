#pragma once

#include <functional>
#include <string>
#include <vector>

// 启动 / 激活 / 退出其他 app、打开文件与网址、跨进程广播。对应参考实现里的 ShellExecuteW、
// FindWindowW + SetForegroundWindow、PostMessage(WM_CLOSE) 到别的进程。实现在 workspace.mm。
namespace msime::mac::workspace
{
// 用默认程序打开网址（http(s)、x-apple.systempreferences: 等）。
bool OpenUrl(const std::string &url);
// 用默认程序打开文件（.pkg 交给「安装器」）。
bool OpenFile(const std::string &path);
// 在访达里选中文件。
bool RevealInFinder(const std::string &path);

// 启动一个 .app（已在运行时激活它并把 arguments 交给它：NSWorkspace 的
// openApplicationAtURL:configuration:，createsNewApplicationInstance = NO）。异步，不等待启动完成。
bool LaunchApplication(const std::string &app_path, const std::vector<std::string> &arguments, bool activate = true);

// 已在运行的、bundle id 匹配的进程 id；没有时返回空。
std::vector<int> RunningApplicationPids(const std::string &bundle_id);
// 激活（带到前台）该 bundle id 的第一个运行实例。没有运行的实例返回 false。
bool ActivateRunningApplication(const std::string &bundle_id);
// 请求该 bundle id 的所有运行实例正常退出（NSRunningApplication terminate）。
bool TerminateRunningApplications(const std::string &bundle_id);
// LaunchServices 记录的 bundle id 对应的 .app 路径；未知时返回空。
std::string ApplicationPathForBundleId(const std::string &bundle_id);

// 本用户会话内的跨进程广播（NSDistributedNotificationCenter）。userInfo 只带一段文本。
void PostDistributedNotification(const std::string &name, const std::string &payload = {});
// 在主线程上接收 name 的广播。返回的 token 交给 RemoveDistributedObserver 注销。
void *AddDistributedObserver(const std::string &name, std::function<void(const std::string &payload)> handler);
void RemoveDistributedObserver(void *token);
} // namespace msime::mac::workspace
