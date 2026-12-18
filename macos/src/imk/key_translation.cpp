#include "imk/key_translation.h"

#include "imk/key_codes.h"

using namespace KeyCode;

namespace
{
struct MacKeyMapping
{
    unsigned macKeyCode;
    unsigned logicalKey;
};

// Carbon Events.h 的 kVK_*（ANSI 位置）→ 逻辑键值。
constexpr MacKeyMapping kMacKeyMap[] = {
    {0x00, kKeyA + 0},  {0x01, kKeyA + 18}, {0x02, kKeyA + 3},  {0x03, kKeyA + 5},  {0x04, kKeyA + 7},
    {0x05, kKeyA + 6},  {0x06, kKeyA + 25}, {0x07, kKeyA + 23}, {0x08, kKeyA + 2},  {0x09, kKeyA + 21},
    {0x0A, kKeyIntlBackslash},                                  {0x0B, kKeyA + 1},  {0x0C, kKeyA + 16},
    {0x0D, kKeyA + 22}, {0x0E, kKeyA + 4},  {0x0F, kKeyA + 17}, {0x10, kKeyA + 24}, {0x11, kKeyA + 19},
    {0x12, kKey0 + 1},  {0x13, kKey0 + 2},  {0x14, kKey0 + 3},  {0x15, kKey0 + 4},  {0x16, kKey0 + 6},
    {0x17, kKey0 + 5},  {0x18, kKeyEqual},  {0x19, kKey0 + 9},  {0x1A, kKey0 + 7},  {0x1B, kKeyMinus},
    {0x1C, kKey0 + 8},  {0x1D, kKey0 + 0},  {0x1E, kKeyRightBracket},                {0x1F, kKeyA + 14},
    {0x20, kKeyA + 20}, {0x21, kKeyLeftBracket},                {0x22, kKeyA + 8},  {0x23, kKeyA + 15},
    {0x24, kKeyReturn}, {0x25, kKeyA + 11}, {0x26, kKeyA + 9},  {0x27, kKeyQuote},  {0x28, kKeyA + 10},
    {0x29, kKeySemicolon},                  {0x2A, kKeyBackslash},                  {0x2B, kKeyComma},
    {0x2C, kKeySlash},  {0x2D, kKeyA + 13}, {0x2E, kKeyA + 12}, {0x2F, kKeyPeriod}, {0x30, kKeyTab},
    {0x31, kKeySpace},  {0x32, kKeyGrave},  {0x33, kKeyBack},   {0x35, kKeyEscape},
    {0x36, kKeyRightCommand},               {0x37, kKeyLeftCommand},                {0x38, kKeyShift},
    {0x39, kKeyCapital},                    {0x3A, kKeyMenu},   {0x3B, kKeyControl},
    {0x3C, kKeyShift},  {0x3D, kKeyMenu},   {0x3E, kKeyControl},
    {0x40, kKeyF1 + 16},                    {0x41, kKeyDecimal},                    {0x43, kKeyMultiply},
    {0x45, kKeyAdd},    {0x47, kKeyClear},  {0x4B, kKeyDivide}, {0x4C, kKeyReturn}, {0x4E, kKeySubtract},
    {0x4F, kKeyF1 + 17},                    {0x50, kKeyF1 + 18},
    {0x52, kKeyNumpad0 + 0},                {0x53, kKeyNumpad0 + 1},                {0x54, kKeyNumpad0 + 2},
    {0x55, kKeyNumpad0 + 3},                {0x56, kKeyNumpad0 + 4},                {0x57, kKeyNumpad0 + 5},
    {0x58, kKeyNumpad0 + 6},                {0x59, kKeyNumpad0 + 7},                {0x5A, kKeyF1 + 19},
    {0x5B, kKeyNumpad0 + 8},                {0x5C, kKeyNumpad0 + 9},
    {0x60, kKeyF1 + 4}, {0x61, kKeyF1 + 5}, {0x62, kKeyF1 + 6}, {0x63, kKeyF1 + 2}, {0x64, kKeyF1 + 7},
    {0x65, kKeyF1 + 8}, {0x67, kKeyF1 + 10},                    {0x69, kKeyF1 + 12},
    {0x6A, kKeyF1 + 15},                    {0x6B, kKeyF1 + 13},                    {0x6D, kKeyF1 + 9},
    {0x6F, kKeyF1 + 11},                    {0x71, kKeyF1 + 14},                    {0x72, kKeyHelp},
    {0x73, kKeyHome},   {0x74, kKeyPrior},  {0x75, kKeyDelete}, {0x76, kKeyF1 + 3}, {0x77, kKeyEnd},
    {0x78, kKeyF1 + 1}, {0x79, kKeyNext},   {0x7A, kKeyF1 + 0}, {0x7B, kKeyLeft},   {0x7C, kKeyRight},
    {0x7D, kKeyDown},   {0x7E, kKeyUp},
    // JIS 键盘独有的两个键：¥（kVK_JIS_Yen）与 _ ろ（kVK_JIS_Underscore），对应 Windows JIS 布局的
    // VK_OEM_5 与 VK_OEM_102。
    {0x5D, kKeyBackslash},                  {0x5E, kKeyIntlBackslash},
};

// kVK_* → PC Set 1 扫描码，按物理位置一一对应（ANSI 与 JIS 键盘的主键区位置相同；JIS 的 ^ @ [ : ] 键
// 分别占 = [ ] ' \ 的位置）。
constexpr MacKeyMapping kMacScanCodeMap[] = {
    {0x12, 0x02}, {0x13, 0x03}, {0x14, 0x04}, {0x15, 0x05}, {0x17, 0x06}, {0x16, 0x07}, {0x1A, 0x08},
    {0x1C, 0x09}, {0x19, 0x0A}, {0x1D, 0x0B}, {0x1B, 0x0C}, {0x18, 0x0D}, {0x0C, 0x10}, {0x0D, 0x11},
    {0x0E, 0x12}, {0x0F, 0x13}, {0x11, 0x14}, {0x10, 0x15}, {0x20, 0x16}, {0x22, 0x17}, {0x1F, 0x18},
    {0x23, 0x19}, {0x21, 0x1A}, {0x1E, 0x1B}, {0x00, 0x1E}, {0x01, 0x1F}, {0x02, 0x20}, {0x03, 0x21},
    {0x05, 0x22}, {0x04, 0x23}, {0x26, 0x24}, {0x28, 0x25}, {0x25, 0x26}, {0x29, 0x27}, {0x27, 0x28},
    {0x2A, 0x2B}, {0x06, 0x2C}, {0x07, 0x2D}, {0x08, 0x2E}, {0x09, 0x2F}, {0x0B, 0x30}, {0x2D, 0x31},
    {0x2E, 0x32}, {0x2B, 0x33}, {0x2F, 0x34}, {0x2C, 0x35}, {0x5E, 0x73}, {0x5D, 0x7D},
};

bool Has(std::uint64_t flags, std::uint64_t bit)
{
    return (flags & bit) != 0;
}

KeyModifiers ModifiersFromFlags(std::uint64_t flags)
{
    KeyModifiers m;
    m.shift = Has(flags, RawModifierFlag::kShift);
    m.ctrl = Has(flags, RawModifierFlag::kControl);
    m.alt = Has(flags, RawModifierFlag::kOption);
    m.win = Has(flags, RawModifierFlag::kCommand);
    m.capsLock = Has(flags, RawModifierFlag::kCapsLock);
    m.rightShift = Has(flags, RawModifierFlag::kDeviceRightShift) && !Has(flags, RawModifierFlag::kDeviceLeftShift);
    m.rightCtrl =
        Has(flags, RawModifierFlag::kDeviceRightControl) && !Has(flags, RawModifierFlag::kDeviceLeftControl);
    m.rightAlt = Has(flags, RawModifierFlag::kDeviceRightOption) && !Has(flags, RawModifierFlag::kDeviceLeftOption);
    return m;
}

wchar_t SingleCharacter(const std::u16string &text)
{
    if (text.size() != 1)
    {
        return 0;
    }
    return static_cast<wchar_t>(text[0]);
}

// 字母键跟随布局：当前布局在这个键上给出的是 ASCII 字母时用它。
unsigned LayoutLetterKey(const RawKeyEvent &event)
{
    const wchar_t ch = SingleCharacter(event.charactersIgnoringModifiers);
    if (ch >= L'a' && ch <= L'z')
        return kKeyA + static_cast<unsigned>(ch - L'a');
    if (ch >= L'A' && ch <= L'Z')
        return kKeyA + static_cast<unsigned>(ch - L'A');
    return 0;
}

wchar_t CharacterFor(const RawKeyEvent &event, const KeyModifiers &mods, unsigned logicalKey)
{
    if (mods.ctrl)
    {
        // ToUnicode：Ctrl+字母是控制字符，其余组合不出字符。
        if (logicalKey >= kKeyA && logicalKey <= kKeyA + 25)
            return static_cast<wchar_t>(logicalKey - kKeyA + 1);
        return 0;
    }
    wchar_t ch = (mods.alt || mods.win) ? SingleCharacter(event.charactersIgnoringModifiers)
                                        : SingleCharacter(event.characters);
    if (ch == 0x7F)
        ch = 0x08; // 退格
    if (ch == 0x03)
        ch = L'\r'; // 小键盘 Enter
    if (ch == 0x19)
        ch = L'\t'; // Shift+Tab
    if (ch >= 0xF700 && ch <= 0xF8FF)
        ch = 0; // NSUpArrowFunctionKey 等功能键
    if (logicalKey == kKeyDelete)
        ch = 0;
    return ch;
}
} // namespace

unsigned LogicalKeyForMacKeyCode(unsigned macKeyCode)
{
    for (const MacKeyMapping &mapping : kMacKeyMap)
    {
        if (mapping.macKeyCode == macKeyCode)
            return mapping.logicalKey;
    }
    return 0;
}

unsigned Set1ScanCodeForMacKeyCode(unsigned macKeyCode)
{
    for (const MacKeyMapping &mapping : kMacScanCodeMap)
    {
        if (mapping.macKeyCode == macKeyCode)
            return mapping.logicalKey;
    }
    return 0;
}

bool TranslateRawKeyEvent(const RawKeyEvent &event, KeyInput *out)
{
    KeyInput input;
    input.mods = ModifiersFromFlags(event.modifierFlags);
    input.repeat = event.isRepeat;
    input.timeMs = static_cast<std::uint64_t>(event.timestamp * 1000.0);
    input.selfGenerated = event.selfGenerated;

    if (event.type == RawKeyEvent::Type::FlagsChanged)
    {
        const std::uint64_t flags = event.modifierFlags;
        bool down = false;
        switch (event.macKeyCode)
        {
        case 0x38: // kVK_Shift
            input.vk = kKeyShift;
            down = Has(flags, RawModifierFlag::kDeviceLeftShift) ||
                   (Has(flags, RawModifierFlag::kShift) && !Has(flags, RawModifierFlag::kDeviceRightShift));
            break;
        case 0x3C: // kVK_RightShift
            input.vk = kKeyShift;
            input.rightSide = true;
            down = Has(flags, RawModifierFlag::kDeviceRightShift) ||
                   (Has(flags, RawModifierFlag::kShift) && !Has(flags, RawModifierFlag::kDeviceLeftShift));
            break;
        case 0x3B: // kVK_Control
            input.vk = kKeyControl;
            down = Has(flags, RawModifierFlag::kDeviceLeftControl) ||
                   (Has(flags, RawModifierFlag::kControl) && !Has(flags, RawModifierFlag::kDeviceRightControl));
            break;
        case 0x3E: // kVK_RightControl
            input.vk = kKeyControl;
            input.rightSide = true;
            down = Has(flags, RawModifierFlag::kDeviceRightControl) ||
                   (Has(flags, RawModifierFlag::kControl) && !Has(flags, RawModifierFlag::kDeviceLeftControl));
            break;
        case 0x3A: // kVK_Option
            input.vk = kKeyMenu;
            down = Has(flags, RawModifierFlag::kDeviceLeftOption) ||
                   (Has(flags, RawModifierFlag::kOption) && !Has(flags, RawModifierFlag::kDeviceRightOption));
            break;
        case 0x3D: // kVK_RightOption
            input.vk = kKeyMenu;
            input.rightSide = true;
            down = Has(flags, RawModifierFlag::kDeviceRightOption) ||
                   (Has(flags, RawModifierFlag::kOption) && !Has(flags, RawModifierFlag::kDeviceLeftOption));
            break;
        case 0x37: // kVK_Command
            input.vk = kKeyLeftCommand;
            down = Has(flags, RawModifierFlag::kDeviceLeftCommand) ||
                   (Has(flags, RawModifierFlag::kCommand) && !Has(flags, RawModifierFlag::kDeviceRightCommand));
            break;
        case 0x36: // kVK_RightCommand
            input.vk = kKeyRightCommand;
            input.rightSide = true;
            down = Has(flags, RawModifierFlag::kDeviceRightCommand) ||
                   (Has(flags, RawModifierFlag::kCommand) && !Has(flags, RawModifierFlag::kDeviceLeftCommand));
            break;
        case 0x39: // kVK_CapsLock：每次边沿都报一次，状态看 modifierFlags
            input.vk = kKeyCapital;
            down = true;
            break;
        default:
            return false; // Fn 等
        }
        input.kind = down ? KeyInput::Kind::ModifierDown : KeyInput::Kind::ModifierUp;
        *out = input;
        return true;
    }

    unsigned logicalKey = LogicalKeyForMacKeyCode(event.macKeyCode);
    if (logicalKey >= kKeyA && logicalKey <= kKeyA + 25)
    {
        if (const unsigned layoutKey = LayoutLetterKey(event))
            logicalKey = layoutKey;
    }
    if (logicalKey == 0)
    {
        return false;
    }
    input.kind = event.type == RawKeyEvent::Type::KeyDown ? KeyInput::Kind::KeyDown : KeyInput::Kind::KeyUp;
    input.vk = logicalKey;
    input.wch = CharacterFor(event, input.mods, logicalKey);
    input.scanCode = Set1ScanCodeForMacKeyCode(event.macKeyCode);
    *out = input;
    return true;
}
