// demo 的入口：macOS 没有 wWinMain，这里转调各 demo 原样保留的 wWinMain。
#include <windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR commandLine, int showCommand);

int main(int, char **)
{
    return wWinMain(nullptr, nullptr, nullptr, SW_SHOWNORMAL);
}
