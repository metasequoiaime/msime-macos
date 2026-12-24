#pragma once

// 前端的全局状态：参考实现 windows/src/IPC/Ipc.h 的 Global 原子量（由 server 的 worker 推送帧设置的
// 按键策略开关）、Global/Globals.h 的标点表与全角表、Global/FanyDefines.h 的预编辑样式与宿主排除名单。
//
// 参考实现里这些是每个宿主进程一份（DLL 注入到每个进程）。macOS 上所有 IMK 控制器在同一个进程里，
// server 推送的配置本来就是全局的，所以照样是一份；随焦点会话变化的状态（造词前缀、预编辑覆盖值等）
// 放在每个 TextService 里。

#include <Windows.h>

#include <atomic>
#include <string>
#include <string_view>
#include <unordered_set>

#include "tip_defs.h"
#include "engine/contracts/enumeration_comma.h"
#include "engine/contracts/multilingual_input.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "engine/contracts/v_mode_input.h"

struct KeyInput;

namespace Global
{
namespace PunctuationLock
{
constexpr int Follow = 0;
constexpr int AlwaysChinese = 1;
constexpr int AlwaysEnglish = 2;
} // namespace PunctuationLock

inline std::atomic<int> PunctuationLockMode{PunctuationLock::Follow};

inline BOOL ResolvePunctuationOpen(BOOL followImeOpen)
{
    switch (PunctuationLockMode.load(std::memory_order_relaxed))
    {
    case PunctuationLock::AlwaysChinese:
        return TRUE;
    case PunctuationLock::AlwaysEnglish:
        return FALSE;
    default:
        return followImeOpen;
    }
}

inline bool IsPunctuationLocked()
{
    return PunctuationLockMode.load(std::memory_order_relaxed) != PunctuationLock::Follow;
}

// 默认值与参考实现相同；server 在 worker 端点注册时推送真实配置。
inline std::atomic_bool PagingCommaPeriodEnabled{false};
inline std::atomic_bool SmartPunctuationEnabled{false};
inline std::atomic_bool SmartPunctuationRepeatToChineseEnabled{false};
inline std::atomic_bool SmartPunctuationSpaceConvertEnabled{false};
inline std::atomic_bool SmartPunctuationDirectDigitEnabled{false};
inline std::atomic_bool SmartPunctuationDirectLetterEnabled{false};
inline std::atomic_bool PairedPunctuationEnabled{true};
inline std::atomic<unsigned> EnumerationCommaKeys{FanyImeEnumerationComma::kLegacyKeys};
inline std::atomic_bool HorizontalArrowSelectionEnabled{false};
inline std::atomic_bool MicrosoftShuangpinEnabled{false};
inline std::atomic_bool MidSentenceHelpcodeEnabled{false};
inline std::atomic_bool MidSentenceHelpcodeSemicolonEnabled{false};
inline std::atomic_bool MidSentenceHelpcodeUppercaseEnabled{false};
inline std::atomic<unsigned> EndHelpcodeTriggers{0};
inline std::atomic_bool DirectHelpcodeEnabled{false};
inline std::atomic_bool DirectHelpcodeSlashEnabled{true};
inline std::atomic<unsigned> PagingHelpcodeKeys{0};
inline std::atomic<unsigned> DirectHelpcodeEndTriggerKeys{0};
inline std::atomic<FanyImeVModeInput::Trigger> VModeTrigger{FanyImeVModeInput::Trigger::Off};
// 离开时清除未选词的拼音（DiscardSpellingOnBlurChanged）。默认关：拼音留在原处，和收不到这个消息的旧 Server 一样。
inline std::atomic_bool DiscardSpellingOnBlurEnabled{false};
// 中英文间加空格（ChineseAsciiSpacingChanged）。默认关：收到 Server 的值之前上屏文字原样写入。
inline std::atomic_bool ChineseAsciiSpacingEnabled{false};
// 二三候选键（CandidateSelectKeysChanged）此刻生效的键，FanyImeCandidateSelectKeys::kSemicolon 等的组合。Server
// 已按方案算好（日语、注音为 0，全拼没开单引号选词时不含 kQuote）。默认 0：; ' 与左右 Shift / Ctrl 照旧。
// 规则见 engine/contracts/candidate_select_keys.h。
inline std::atomic<unsigned> CandidateSelectKeys{0};
inline std::atomic_bool JapaneseInputModeEnabled{false};
// 切换输入语言快捷键的目标（LanguageSwitchTargetChanged）：跟随默认语言，或中文 ↔ 日文。
inline std::atomic<FanyImeMultilingualInput::Target> LanguageSwitchTarget{FanyImeMultilingualInput::Target::Follow};
// 全半角跟随语言（FullwidthFollowsLanguageChanged）：开关与中文、日语各自记住的宽度。
inline std::atomic_bool FullwidthFollowsLanguageEnabled{false};
inline std::atomic_bool ChineseFullwidthEnabled{false};
inline std::atomic_bool JapaneseFullwidthEnabled{false};
inline std::atomic_bool CapsLockEnabled{false};
inline std::atomic_bool TsfDiagnosticLogEnabled{false};
inline std::atomic_bool StatisticsEnabled{false};
inline std::atomic_bool AiContextUploadEnabled{false};

// The punctuation the mode-following paths select; a configured lock still wins.
BOOL ResolveFollowedPunctuationOpen(BOOL imeOpen);

extern const WCHAR FullWidthCharTable[];
extern const _PUNCTUATION PunctuationTable[23];
extern const std::unordered_set<WCHAR> CommitWithHighlightedCandPunc;

// 参考实现 Globals.cpp 的修饰键跟踪（UpdateModifiers 由 GetKeyState 与 lParam 推出左右与「只按了某个
// 修饰键」），这里由 KeyInput 直接给出。
BOOL CheckModifiers(UINT uModCurrent, UINT uMod);
void UpdateModifiers(const ::KeyInput &input);
inline USHORT ModifiersValue = 0;
inline BOOL IsShiftKeyDownOnly = FALSE;
inline BOOL IsControlKeyDownOnly = FALSE;
inline BOOL IsAltKeyDownOnly = FALSE;
inline BOOL PureShiftKeyDown = FALSE;
inline BOOL PureShiftKeyUp = FALSE;

// 参考实现 FanyDefines.h：成对标点自动补全在这些宿主中禁用（Excel 的单元格编辑不接受补全后的
// 光标左移）。macOS 上按 bundle id 认。
inline bool IsPairedPunctuationExcludedProcess(const std::string &bundleIdentifier)
{
    return bundleIdentifier == "com.microsoft.Excel";
}
} // namespace Global

namespace GlobalSettings
{
// 支持的预编辑格式（参考实现 FanyDefines.h）
//  - raw: 原始按键序列
//  - pinyin: 分词后的拼音序列（server 回 Preedit）
//  - empty: 行内不显示预编辑
namespace TsfPreeditStyle
{
constexpr std::string_view Raw = "raw";
constexpr std::string_view Pinyin = "pinyin";
constexpr std::string_view Empty = "empty";
constexpr std::string_view Cand = "cand";
} // namespace TsfPreeditStyle

bool isKnownTsfPreeditStyleWide(const wchar_t *style);
void setTsfPreeditStyleFromWide(const wchar_t *style);
const std::string &getTsfPreeditStyle();
void setTsfPreeditStyle(std::string_view newStyle);
} // namespace GlobalSettings
