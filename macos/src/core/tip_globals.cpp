#include "tip_globals.h"

#include <cwchar>
#include <mutex>

#include "key_input.h"
#include "key_policies.h"

namespace Global
{
BOOL ResolveFollowedPunctuationOpen(BOOL imeOpen)
{
    return ResolvePunctuationOpen(
        FollowedPunctuationOpen(imeOpen != FALSE, CapsLockEnabled.load(std::memory_order_relaxed)) ? TRUE : FALSE);
}

// 全角字符表（参考实现 Globals.cpp），下标是 wch - 0x20。
extern const WCHAR FullWidthCharTable[] = {
    0x3000, 0xFF01, 0xFF02, 0xFF03, 0xFF04, 0xFF05, 0xFF06, 0xFF07, 0xFF08, 0xFF09, 0xFF0A, 0xFF0B,
    0xFF0C, 0xFF0D, 0xFF0E, 0xFF0F, 0xFF10, 0xFF11, 0xFF12, 0xFF13, 0xFF14, 0xFF15, 0xFF16, 0xFF17,
    0xFF18, 0xFF19, 0xFF1A, 0xFF1B, 0xFF1C, 0xFF1D, 0xFF1E, 0xFF1F, 0xFF20, 0xFF21, 0xFF22, 0xFF23,
    0xFF24, 0xFF25, 0xFF26, 0xFF27, 0xFF28, 0xFF29, 0xFF2A, 0xFF2B, 0xFF2C, 0xFF2D, 0xFF2E, 0xFF2F,
    0xFF30, 0xFF31, 0xFF32, 0xFF33, 0xFF34, 0xFF35, 0xFF36, 0xFF37, 0xFF38, 0xFF39, 0xFF3A, 0xFF3B,
    0xFF3C, 0xFF3D, 0xFF3E, 0xFF3F, 0xFF40, 0xFF41, 0xFF42, 0xFF43, 0xFF44, 0xFF45, 0xFF46, 0xFF47,
    0xFF48, 0xFF49, 0xFF4A, 0xFF4B, 0xFF4C, 0xFF4D, 0xFF4E, 0xFF4F, 0xFF50, 0xFF51, 0xFF52, 0xFF53,
    0xFF54, 0xFF55, 0xFF56, 0xFF57, 0xFF58, 0xFF59, 0xFF5A, 0xFF5B, 0xFF5C, 0xFF5D, 0xFF5E};

// '<' and '>' are deliberately absent: they belong to the nest pair set up in
// SetupPunctuationPair, and GetPunctuation searches this table first.
extern const _PUNCTUATION PunctuationTable[23] = {
    {L'`', L"·"},  {L'~', L"~"},  {L'!', L"！"}, {L'@', L"@"},  {L'#', L"#"},  {L'$', L"￥"},
    {L'%', L"%"},  {L'^', L"……"}, {L'&', L"&"},  {L'*', L"*"},  {L'(', L"（"}, {L')', L"）"},
    {L'_', L"——"}, {L'[', L"【"}, {L']', L"】"}, {L'{', L"{"},  {L'}', L"}"},  {L'\\', L"、"},
    {L';', L"；"}, {L':', L"："}, {L',', L"，"}, {L'.', L"。"}, {L'?', L"？"},
};

// Will commit the highlighted candidate string with a punctuation character.
extern const std::unordered_set<WCHAR> CommitWithHighlightedCandPunc = {
    L'`', L'!', L'@', L'#', L'$', L'%', L'^', L'&', L'*', L'(', L')', L'-', L'_', L'=',
    L'+', L'[', L']', L'\\', L'/', L';', L':', L'\'', L'"', L',', L'<', L'.', L'>', L'?'};

#define TF_MOD_ALLALT (TF_MOD_RALT | TF_MOD_LALT | TF_MOD_ALT)
#define TF_MOD_ALLCONTROL (TF_MOD_RCONTROL | TF_MOD_LCONTROL | TF_MOD_CONTROL)
#define TF_MOD_ALLSHIFT (TF_MOD_RSHIFT | TF_MOD_LSHIFT | TF_MOD_SHIFT)
#define TF_MOD_RLALT (TF_MOD_RALT | TF_MOD_LALT)
#define TF_MOD_RLCONTROL (TF_MOD_RCONTROL | TF_MOD_LCONTROL)
#define TF_MOD_RLSHIFT (TF_MOD_RSHIFT | TF_MOD_LSHIFT)

#define CheckMod(m0, m1, mod)                                                                                          \
    if (m1 & TF_MOD_##mod)                                                                                             \
    {                                                                                                                  \
        if (!(m0 & TF_MOD_##mod))                                                                                      \
        {                                                                                                              \
            return FALSE;                                                                                              \
        }                                                                                                              \
    }                                                                                                                  \
    else                                                                                                               \
    {                                                                                                                  \
        if ((m1 ^ m0) & TF_MOD_RL##mod)                                                                                \
        {                                                                                                              \
            return FALSE;                                                                                              \
        }                                                                                                              \
    }

BOOL CheckModifiers(UINT modCurrent, UINT mod)
{
    mod &= ~TF_MOD_ON_KEYUP;

    if (mod & TF_MOD_IGNORE_ALL_MODIFIER)
    {
        return TRUE;
    }

    if (modCurrent == mod)
    {
        return TRUE;
    }

    if (modCurrent && !mod)
    {
        return FALSE;
    }

    CheckMod(modCurrent, mod, ALT);
    CheckMod(modCurrent, mod, SHIFT);
    CheckMod(modCurrent, mod, CONTROL);

    return TRUE;
}

void UpdateModifiers(const KeyInput &input)
{
    const KeyModifiers &m = input.mods;
    const bool down = input.kind == KeyInput::Kind::ModifierDown || input.kind == KeyInput::Kind::KeyDown;
    PureShiftKeyUp = FALSE;

    switch (input.vk)
    {
    case VK_MENU:
        if (m.alt && down)
        {
            ModifiersValue |= input.rightSide ? (TF_MOD_RALT | TF_MOD_ALT) : (TF_MOD_LALT | TF_MOD_ALT);
            if (!input.repeat)
            {
                if (!m.ctrl && !m.shift)
                    IsAltKeyDownOnly = TRUE;
                else
                    IsShiftKeyDownOnly = IsControlKeyDownOnly = IsAltKeyDownOnly = FALSE;
            }
        }
        break;
    case VK_CONTROL:
        if (m.ctrl && down)
        {
            ModifiersValue |=
                input.rightSide ? (TF_MOD_RCONTROL | TF_MOD_CONTROL) : (TF_MOD_LCONTROL | TF_MOD_CONTROL);
            if (!input.repeat)
            {
                if (!m.shift && !m.alt)
                    IsControlKeyDownOnly = TRUE;
                else
                    IsShiftKeyDownOnly = IsControlKeyDownOnly = IsAltKeyDownOnly = FALSE;
            }
        }
        break;
    case VK_SHIFT:
        if (m.shift && down)
        {
            PureShiftKeyDown = TRUE;
            ModifiersValue |= input.rightSide ? (TF_MOD_RSHIFT | TF_MOD_SHIFT) : (TF_MOD_LSHIFT | TF_MOD_SHIFT);
            if (!input.repeat)
            {
                if (!m.alt && !m.ctrl)
                    IsShiftKeyDownOnly = TRUE;
                else
                    IsShiftKeyDownOnly = IsControlKeyDownOnly = IsAltKeyDownOnly = FALSE;
            }
        }
        else if (PureShiftKeyDown)
        {
            PureShiftKeyUp = TRUE;
        }
        break;
    default:
        IsShiftKeyDownOnly = FALSE;
        IsControlKeyDownOnly = FALSE;
        IsAltKeyDownOnly = FALSE;
        PureShiftKeyDown = FALSE;
        break;
    }

    if (!m.alt)
        ModifiersValue &= ~TF_MOD_ALLALT;
    if (!m.ctrl)
        ModifiersValue &= ~TF_MOD_ALLCONTROL;
    if (!m.shift)
        ModifiersValue &= ~TF_MOD_ALLSHIFT;
    // macOS：按着的修饰键以每个事件自带的标志为准（宿主可能没把修饰键本身的事件交给输入法）。
    if (m.shift && (ModifiersValue & TF_MOD_ALLSHIFT) == 0)
        ModifiersValue |= m.rightShift ? (TF_MOD_RSHIFT | TF_MOD_SHIFT) : (TF_MOD_LSHIFT | TF_MOD_SHIFT);
    if (m.ctrl && (ModifiersValue & TF_MOD_ALLCONTROL) == 0)
        ModifiersValue |= m.rightCtrl ? (TF_MOD_RCONTROL | TF_MOD_CONTROL) : (TF_MOD_LCONTROL | TF_MOD_CONTROL);
    if (m.alt && (ModifiersValue & TF_MOD_ALLALT) == 0)
        ModifiersValue |= m.rightAlt ? (TF_MOD_RALT | TF_MOD_ALT) : (TF_MOD_LALT | TF_MOD_ALT);
}
} // namespace Global

namespace GlobalSettings
{
namespace
{
std::string &Storage()
{
    static std::string style = std::string(TsfPreeditStyle::Raw);
    return style;
}

std::string Normalize(std::string_view style)
{
    if (style == TsfPreeditStyle::Pinyin || style == TsfPreeditStyle::Empty)
        return std::string(style);
    return std::string(TsfPreeditStyle::Raw);
}
} // namespace

const std::string &getTsfPreeditStyle()
{
    return Storage();
}

void setTsfPreeditStyle(std::string_view newStyle)
{
    Storage() = Normalize(newStyle);
}

void setTsfPreeditStyleFromWide(const wchar_t *style)
{
    if (!style)
        setTsfPreeditStyle(TsfPreeditStyle::Raw);
    else if (std::wcscmp(style, L"pinyin") == 0)
        setTsfPreeditStyle(TsfPreeditStyle::Pinyin);
    else if (std::wcscmp(style, L"empty") == 0)
        setTsfPreeditStyle(TsfPreeditStyle::Empty);
    else
        setTsfPreeditStyle(TsfPreeditStyle::Raw);
}

bool isKnownTsfPreeditStyleWide(const wchar_t *style)
{
    return style && (std::wcscmp(style, L"raw") == 0 || std::wcscmp(style, L"pinyin") == 0 ||
                     std::wcscmp(style, L"empty") == 0);
}
} // namespace GlobalSettings
