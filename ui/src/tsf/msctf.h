#pragma once

// 编辑器（TextEditor / TextLayout / TextContainer）原样保留所需的最小 TSF / Win32 替身，只对 ui/src/tsf
// 可见。TSF 本身在 macOS 上换成了 NSTextInputClient（TextStore.h）；这里只剩显示属性的结构（组合串
// 下划线样式），以及这几个文件用到的 Local* 内存函数、GetSysColor、lstrlen。
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <malloc/malloc.h>

// ---- 显示属性（msctf.h 中 TF_DISPLAYATTRIBUTE 的定义，数值一致） --------------------------------
enum TF_DA_COLORTYPE
{
    TF_CT_NONE = 0,
    TF_CT_SYSCOLOR = 1,
    TF_CT_COLORREF = 2,
};
struct TF_DA_COLOR
{
    TF_DA_COLORTYPE type;
    union
    {
        int nIndex;
        COLORREF cr;
    };
};
enum TF_DA_LINESTYLE
{
    TF_LS_NONE = 0,
    TF_LS_SOLID = 1,
    TF_LS_DOT = 2,
    TF_LS_DASH = 3,
    TF_LS_SQUIGGLE = 4,
};
enum TF_DA_ATTR_INFO
{
    TF_ATTR_INPUT = 0,
    TF_ATTR_TARGET_CONVERTED = 1,
    TF_ATTR_CONVERTED = 2,
    TF_ATTR_TARGET_NOTCONVERTED = 3,
    TF_ATTR_INPUT_ERROR = 4,
    TF_ATTR_FIXEDCONVERTED = 5,
    TF_ATTR_OTHER = -1,
};
struct TF_DISPLAYATTRIBUTE
{
    TF_DA_COLOR crText;
    TF_DA_COLOR crBk;
    TF_DA_LINESTYLE lsStyle;
    BOOL fBoldLine;
    TF_DA_COLOR crLine;
    TF_DA_ATTR_INFO bAttr;
};

// ---- GetSysColor：macOS 浅色外观下对应的系统颜色 --------------------------------------------
#define COLOR_WINDOW 5
#define COLOR_WINDOWTEXT 8
#define COLOR_HIGHLIGHT 13
#define COLOR_HIGHLIGHTTEXT 14
#define COLOR_GRAYTEXT 17
inline DWORD GetSysColor(int index)
{
    switch (index)
    {
    case COLOR_WINDOW:
    case COLOR_HIGHLIGHTTEXT:
        return RGB(255, 255, 255);
    case COLOR_HIGHLIGHT:
        return RGB(0, 122, 255);
    case COLOR_GRAYTEXT:
        return RGB(128, 128, 128);
    case COLOR_WINDOWTEXT:
    default:
        return RGB(0, 0, 0);
    }
}

// ---- Local* 内存函数（只在这几个文件里用，语义：LPTR / LMEM_ZEROINIT 清零） ------------------------
#define LMEM_FIXED 0x0000
#define LMEM_MOVEABLE 0x0002
#define LMEM_ZEROINIT 0x0040
#define LPTR (LMEM_FIXED | LMEM_ZEROINIT)
inline void *LocalAlloc(UINT flags, SIZE_T bytes)
{
    void *memory = std::malloc(bytes ? bytes : 1);
    if (memory && (flags & LMEM_ZEROINIT))
    {
        std::memset(memory, 0, malloc_size(memory));
    }
    return memory;
}
inline void *LocalReAlloc(void *memory, SIZE_T bytes, UINT flags)
{
    const size_t oldSize = memory ? malloc_size(memory) : 0;
    void *grown = std::realloc(memory, bytes ? bytes : 1);
    const size_t newSize = grown ? malloc_size(grown) : 0;
    if (grown && (flags & LMEM_ZEROINIT) && newSize > oldSize)
    {
        std::memset(static_cast<char *>(grown) + oldSize, 0, newSize - oldSize);
    }
    return grown;
}
inline void *LocalFree(void *memory)
{
    std::free(memory);
    return nullptr;
}

// lstrlenW / ZeroMemory 来自 winshim 的 msime_win_sys.h
#ifndef lstrlen
#define lstrlen lstrlenW
#endif

#include <algorithm>
// 参考实现的 private.h 把 std::max / std::min 带进全局（编辑器代码写的是不带前缀的 max/min）。
using std::max;
using std::min;
