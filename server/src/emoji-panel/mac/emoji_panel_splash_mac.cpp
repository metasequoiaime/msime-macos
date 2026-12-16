// macOS：参考实现的启动遮罩（emoji_panel_splash.cpp）是独立 exe 冷启动时盖在面板上的一个 Direct2D
// 小窗，靠自己泵消息让转圈动画在加载目录期间也能动。进程内面板在主线程上同步建好、第一次绘制前
// 不会让出主线程，遮罩既没有机会绘制也不需要，所以这里是空实现（接口保持不变）。
#include "emoji-panel/emoji_panel_splash.h"

namespace EmojiPanelSplash
{
bool Show(HWND, bool)
{
    return false;
}

void Dismiss()
{
}

void SyncToOwner()
{
}

bool IsVisible()
{
    return false;
}

void Pump()
{
}
} // namespace EmojiPanelSplash
