#pragma once

// macOS：DR Dict 词典联动的进程间入口（对应参考实现的 utils/dr_dict_lookup.h）。
// 协议使用 CFMessagePort（名字 com.yldm.drdict.lookup，消息号 "DRLK"），负载与 Windows 的
// WM_COPYDATA 同一份 UTF-8 JSON（见 dr_dict_lookup_policy.h）；未运行时用 bundle id
// com.yldm.drdict 启动应用并传 --lookup。查询在后台线程执行，不阻塞调用方。
#include <Windows.h>


#include <optional>
#include <string>

namespace DrDictLookup
{
void LookupAtPointer(std::wstring word, POINT at);
void LookupFromKeyboard(std::wstring word, std::optional<RECT> caret);
} // namespace DrDictLookup
