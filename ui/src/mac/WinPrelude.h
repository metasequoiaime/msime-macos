#pragma once

// ObjC++ 文件的开头先包含这个头（它会 #import AppKit）。
//
// winshim 的 BOOL 是 int（Win32），objc.h 的 BOOL 是 bool，两者不能在一个翻译单元里并存。顺序是：
//   1. 把 BOOL 改名为 MSIME_WIN_BOOL 包含 windows.h（它定义 CFPlugInCOM 的保护宏，必须早于 Apple 头）；
//   2. #undef BOOL，#import AppKit（objc 拿到它自己的 BOOL）；
//   3. 之后再包含 msimeui / compat 头时同样包在 #define BOOL MSIME_WIN_BOOL … #undef BOOL 里
//      （它们的声明因此仍是 int，和 C++ 翻译单元一致）。
#ifdef BOOL
#error "WinPrelude.h must be included before any Objective-C header"
#endif
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <AppKit/AppKit.h>
