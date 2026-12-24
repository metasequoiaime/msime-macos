#pragma once

// 参考实现 windows/src/IME/MetasequoiaIMEBaseStructure.h 与 Header/Define.h 里前端用到的枚举、结构与常量。
// 数值与参考实现一致（KEYSTROKE_FUNCTION 只追加，不重排）。

#include <Windows.h>

#include <cstddef>
#include <cstdint>

//---------------------------------------------------------------------
// enum
//---------------------------------------------------------------------
enum KEYSTROKE_CATEGORY
{
    CATEGORY_NONE = 0,
    CATEGORY_COMPOSING,
    CATEGORY_CANDIDATE,
    CATEGORY_INVOKE_COMPOSITION_EDIT_SESSION
};

enum KEYSTROKE_FUNCTION
{
    FUNCTION_NONE = 0,
    FUNCTION_INPUT,

    FUNCTION_CANCEL,
    FUNCTION_TOGGLE_IME_MODE, // Toggle IME mode
    FUNCTION_FINALIZE_TEXTSTORE,
    FUNCTION_FINALIZE_TEXTSTORE_AND_INPUT,
    FUNCTION_FINALIZE_CANDIDATELIST,
    FUNCTION_FINALIZE_CANDIDATELISTForVKReturn,
    FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT,
    FUNCTION_CONVERT,
    FUNCTION_CONVERT_WILDCARD,
    FUNCTION_SELECT_BY_NUMBER,
    FUNCTION_BACKSPACE,
    FUNCTION_DELETE,
    FUNCTION_MOVE_LEFT,
    FUNCTION_MOVE_RIGHT,
    FUNCTION_MOVE_UP,
    FUNCTION_MOVE_DOWN,
    FUNCTION_MOVE_PAGE_UP,
    FUNCTION_MOVE_PAGE_DOWN,
    FUNCTION_MOVE_PAGE_TOP,
    FUNCTION_MOVE_PAGE_BOTTOM,

    // Function Double/Single byte
    FUNCTION_DOUBLE_SINGLE_BYTE,

    // Function Punctuation
    FUNCTION_PUNCTUATION,

    // Raw candidate navigation key; Server decides its configured behavior.
    FUNCTION_SERVER_CANDIDATE_KEY,

    // Unsolicited insert (voice ASR via worker pipe).
    FUNCTION_INSERT_TEXT,
    FUNCTION_UPDATE_VOICE_COMPOSITION,
    FUNCTION_COMMIT_VOICE_COMPOSITION,
    FUNCTION_CANCEL_VOICE_COMPOSITION,
    FUNCTION_TOGGLE_CHARACTER_SET,

    // Reversible smart punctuation: local document rewrites, never sent over IPC.
    FUNCTION_SMART_PUNCTUATION_CONVERT,
    FUNCTION_SMART_PUNCTUATION_REVERT,

    // Ctrl+Backspace inside a composition: Server deletes one input unit.
    FUNCTION_BACKSPACE_SEGMENT,

    // Ctrl+Left / Ctrl+Right inside a composition: Server moves the caret by one unit.
    FUNCTION_MOVE_HOME,
    FUNCTION_MOVE_END,
    FUNCTION_MOVE_LEFT_SEGMENT,
    FUNCTION_MOVE_RIGHT_SEGMENT,

    // Server-authoritative composition text and language destination.
    FUNCTION_LANGUAGE_SWITCH_MODE,
    FUNCTION_TOGGLE_ENGLISH_CANDIDATES,

    // Plain Left / Right while a horizontal candidate window is shown.
    FUNCTION_MOVE_LEFT_CANDIDATE,
    FUNCTION_MOVE_RIGHT_CANDIDATE,

    // Server-authoritative composition rebuild (creating-word payload).
    FUNCTION_APPLY_COMPOSITION_RESTORE,

    // Direct helpcode end trigger rewrite.
    FUNCTION_SERVER_COMPOSITION_REWRITE,
    // JIS kana direct input and romaji editing by kana: the Server edits the spelling and answers
    // with the rebuilt composition (or the text to commit).
    FUNCTION_JIS_KANA,
    FUNCTION_ROMAJI_UNIT_EDIT
};

enum CANDIDATE_MODE
{
    CANDIDATE_NONE = 0,
    CANDIDATE_ORIGINAL,
    CANDIDATE_INCREMENTAL
};

struct _KEYSTROKE_STATE
{
    KEYSTROKE_CATEGORY Category = CATEGORY_NONE;
    KEYSTROKE_FUNCTION Function = FUNCTION_NONE;
};

struct _PUNCTUATION
{
    WCHAR _Code;
    WCHAR _Punctuation[3];
};

//---------------------------------------------------------------------
// defined max pinyin input length / candidate page
//---------------------------------------------------------------------
#define MAX_PINYIN_LENGTH (64)
#define CANDWND_ITEM_CNT_PER_PAGE (8)

// TSF 的 TF_MOD_* 修饰键位（Global::ModifiersValue 用的是这一套，与 IPC 的 0b111 掩码不同）。
#define TF_MOD_ALT 0x0001
#define TF_MOD_CONTROL 0x0002
#define TF_MOD_SHIFT 0x0004
#define TF_MOD_RALT 0x0008
#define TF_MOD_RCONTROL 0x0010
#define TF_MOD_RSHIFT 0x0020
#define TF_MOD_LALT 0x0040
#define TF_MOD_LCONTROL 0x0080
#define TF_MOD_LSHIFT 0x0100
#define TF_MOD_ON_KEYUP 0x0200
#define TF_MOD_IGNORE_ALL_MODIFIER 0x0400

// 触摸键盘发来的翻页键（参考实现 KeyEventSinkInternal.h）。macOS 没有，保留取值以便分类代码原样搬过来。
#define THIRDPARTY_NEXTPAGE static_cast<WORD>(0xF003)
#define THIRDPARTY_PREVPAGE static_cast<WORD>(0xF004)

// 参考实现 KeyEventSinkInternal.h 的 VKeyFromVKPacketAndWchar。macOS 的按键入口不产生 VK_PACKET，
// 原样保留。
inline UINT VKeyFromVKPacketAndWchar(UINT vk, WCHAR wch)
{
    UINT vkRet = vk;
    if (LOWORD(vk) == VK_PACKET)
    {
        if (wch == L' ')
            vkRet = VK_SPACE;
        else if ((wch >= L'0') && (wch <= L'9'))
            vkRet = static_cast<UINT>(wch);
        else if ((wch >= L'a') && (wch <= L'z'))
            vkRet = static_cast<UINT>(L'A') + (static_cast<UINT>(L'z') - static_cast<UINT>(wch));
        else if ((wch >= L'A') && (wch <= L'Z'))
            vkRet = static_cast<UINT>(wch);
        else if (wch == THIRDPARTY_NEXTPAGE)
            vkRet = VK_NEXT;
        else if (wch == THIRDPARTY_PREVPAGE)
            vkRet = VK_PRIOR;
    }
    return vkRet;
}

// 参考实现 Global::INVALID_Y（FanyDefines.h）：宿主没给出可用光标位置时 point[1] 填这个值。
inline constexpr LONG kInvalidCaretY = -100000;
