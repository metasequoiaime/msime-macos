#include "key_input.h"

KeyboardState &KeyboardState::Current()
{
    static KeyboardState *state = new KeyboardState();
    return *state;
}

void KeyboardState::Update(const KeyInput &input)
{
    mods_ = input.mods;
    if (input.timeMs != 0)
    {
        messageTime_ = input.timeMs;
    }
    switch (input.kind)
    {
    case KeyInput::Kind::KeyDown:
    case KeyInput::Kind::ModifierDown:
        downKeys_.insert(input.vk);
        break;
    case KeyInput::Kind::KeyUp:
    case KeyInput::Kind::ModifierUp:
        downKeys_.erase(input.vk);
        break;
    }
    // 修饰键以事件里的标志为准，免得漏掉的抬起事件让它们一直「按着」。
    const auto sync = [this](UINT vk, bool down) {
        if (down)
            downKeys_.insert(vk);
        else
            downKeys_.erase(vk);
    };
    sync(VK_SHIFT, mods_.shift);
    sync(VK_CONTROL, mods_.ctrl);
    sync(VK_MENU, mods_.alt);
    sync(VK_LWIN, mods_.win);
}

SHORT KeyboardState::GetKeyState(int vk) const
{
    SHORT state = 0;
    bool down = false;
    switch (vk)
    {
    case VK_SHIFT:
        down = mods_.shift;
        break;
    case VK_LSHIFT:
        down = mods_.shift && !mods_.rightShift;
        break;
    case VK_RSHIFT:
        down = mods_.shift && mods_.rightShift;
        break;
    case VK_CONTROL:
        down = mods_.ctrl;
        break;
    case VK_LCONTROL:
        down = mods_.ctrl && !mods_.rightCtrl;
        break;
    case VK_RCONTROL:
        down = mods_.ctrl && mods_.rightCtrl;
        break;
    case VK_MENU:
        down = mods_.alt;
        break;
    case VK_LMENU:
        down = mods_.alt && !mods_.rightAlt;
        break;
    case VK_RMENU:
        down = mods_.alt && mods_.rightAlt;
        break;
    case VK_LWIN:
    case VK_RWIN:
        down = mods_.win;
        break;
    case VK_CAPITAL:
        state = mods_.capsLock ? 0x0001 : 0;
        down = downKeys_.count(VK_CAPITAL) != 0;
        break;
    default:
        down = downKeys_.count(static_cast<UINT>(vk)) != 0;
        break;
    }
    if (down)
    {
        state = static_cast<SHORT>(state | static_cast<SHORT>(0x8000));
    }
    return state;
}

bool KeyboardState::IsNonShiftKeyDown() const
{
    for (const UINT vk : downKeys_)
    {
        if (vk != VK_SHIFT && vk != VK_LSHIFT && vk != VK_RSHIFT && vk != VK_CAPITAL)
            return true;
    }
    return false;
}
