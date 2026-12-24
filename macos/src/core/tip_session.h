#pragma once

// 参考实现 IPC/Ipc.cpp 里随「当前绑定的服务」变化的那几个查询（SupportsCompositionRestore、
// GetTemporaryJapanesePolicy……）。参考实现用线程局部变量把它们绑到当前 TSF 线程的
// CMetasequoiaIME（BindNamedpipeFocusState）；macOS 上所有 IMK 控制器都在主线程，处理事件的那个
// TextService 在入口处 TipBind 自己的状态（只在主线程上读写）。

#include <cstdint>

#include "engine/contracts/multilingual_input.h"

#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/temporary_japanese_input.h"

struct TipBoundState
{
    // 主连接已完成协商（参考实现：hPipe 有效）。
    bool mainConnected = false;
    std::uint32_t negotiatedCapabilities = 0;
    FanyImeTemporaryJapanese::Policy temporaryJapanesePolicy = 0;
};

void TipBind(const TipBoundState *state);
const TipBoundState &TipBound();

inline FanyImeTemporaryJapanese::Policy GetTemporaryJapanesePolicy()
{
    // 方案保持日语时按 R 临时输入中文（全拼）；连接支持时才放行，和参考实现一样并进策略位。
    const bool reverse = TipBound().mainConnected &&
                         (TipBound().negotiatedCapabilities & FanyImeProtocol::ReverseTemporaryInput) != 0;
    return static_cast<FanyImeTemporaryJapanese::Policy>(TipBound().temporaryJapanesePolicy |
                                                         (reverse ? FanyImeTemporaryJapanese::Reverse : 0));
}

inline bool TipHasCapability(std::uint32_t capability)
{
    return TipBound().mainConnected && (TipBound().negotiatedCapabilities & capability) != 0;
}

inline bool SupportsCharacterSetShortcut()
{
    return TipHasCapability(FanyImeProtocol::CharacterSetShortcut);
}
inline bool SupportsCompositionRestore()
{
    return TipHasCapability(FanyImeProtocol::CompositionRestore);
}
inline bool SupportsCaretStateIndicator()
{
    return TipHasCapability(FanyImeProtocol::CaretStateIndicator);
}
inline bool SupportsLanguageSwitchTarget()
{
    return TipHasCapability(FanyImeProtocol::LanguageSwitchTarget);
}
inline bool SupportsJapaneseCandidateKeys()
{
    return TipHasCapability(FanyImeProtocol::JapaneseCandidateKeys);
}
inline bool SupportsJapaneseScriptKeys()
{
    return TipHasCapability(FanyImeProtocol::JapaneseScriptKeys);
}
inline bool SupportsJapaneseStandaloneMarks()
{
    return TipHasCapability(FanyImeProtocol::JapaneseStandaloneMarks);
}
inline bool SupportsReverseTemporaryInput()
{
    return TipHasCapability(FanyImeProtocol::ReverseTemporaryInput);
}
inline bool SupportsInputStateShortcuts()
{
    return TipHasCapability(FanyImeProtocol::InputStateShortcuts);
}
inline bool SupportsJapaneseModeShortcut()
{
    return TipHasCapability(FanyImeProtocol::JapaneseModeShortcut);
}
// 横排候选左右键交给 server。
bool UsesHorizontalArrowSelection();
bool UsesDirectHelpcodeEndTrigger();
FanyImeMultilingualInput::Target GetEffectiveLanguageSwitchTarget();
