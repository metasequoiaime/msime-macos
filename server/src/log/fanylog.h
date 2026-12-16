#pragma once

// macOS：把 spdlog 的默认 logger 换成 ~/Library/Logs/MetasequoiaIME/<进程名>.log 的滚动文件
// （单个 4MB，保留 3 份）。参考实现这里是空函数，spdlog 用默认的控制台输出。重复调用无副作用。
// 返回 0 表示成功，-1 表示日志目录不可用（此时保持默认 logger）。
int InitializeSpdLog();
