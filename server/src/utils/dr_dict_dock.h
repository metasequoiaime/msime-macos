#pragma once

// macOS：让 DR Dict 的查词弹窗停靠在候选卡片旁（对应参考实现的 utils/dr_dict_dock.h）。
// 协议用 CFMessagePort com.yldm.drdict.lookup 消息号 "DOCK"，负载与 dr_dict_dock_policy.h 相同。
#include <Windows.h>


#include <string>

namespace DrDictDock
{
void Start();
void Stop();
void Show(const std::wstring &word, const RECT &card);
void Hide();
} // namespace DrDictDock
