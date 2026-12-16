#pragma once

// macOS：参考实现 server/src/main.cpp（WinMain）的对应物。输入法进程只有一个，server 逻辑在进程内启动：
// IMK 的 main.mm 在建 IMKServer 之前调用 StartImeService，退出前调用 StopImeService。

#include <string>

struct ImeServiceOptions
{
    // 不创建候选窗等界面（测试、命令行工具）。对应参考实现的 --pipe-probe。
    bool headless = false;
    // 启动云候选、AI、更新轮询、剪贴板监视这类联网 / 后台服务。测试里关掉。
    bool background_services = true;
    // 注册 Aux 通知通道（platform/mac/aux_channel.h）。测试里关掉，免得和已安装的输入法抢端口名。
    bool aux_listener = true;
};

// 初始化日志、配置、输入会话，启动 worker 线程与进程内传输（server 线程）。返回 false 表示服务没起来
// （前端随后的 Connect 会失败，按参考实现的离线回退处理按键）。
bool StartImeService(const ImeServiceOptions &options = {});
void StopImeService();
bool IsImeServiceRunning();
// Aux 的 StopServerForBackup / RestartServer：停服务并退出进程（IMK 进程由系统按需重新拉起）。
[[noreturn]] void RequestImeServiceExit(int exit_code);
