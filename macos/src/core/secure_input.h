#pragma once

// 安全输入（密码框获得焦点时宿主打开 EnableSecureEventInput）。参考实现读焦点输入框的 InputScope
// （IS_PASSWORD 等），macOS 上对应的系统信号就是安全输入。实现在 secure_input.cpp（HIToolbox，
// 与 winshim 的类型名隔开）。
bool TipIsSecureEventInputEnabled();
