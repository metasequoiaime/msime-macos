// Runs the reference test unchanged. EqualRect / IsRectEmpty are Win32 user32 helpers the
// winshim does not provide; they are mapped to local equivalents by macro so a later winshim
// definition cannot collide.
#include <windows.h>

static bool MsimeTestEqualRect(const RECT *a, const RECT *b)
{
    return a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom;
}
static bool MsimeTestIsRectEmpty(const RECT *rect)
{
    return rect->right <= rect->left || rect->bottom <= rect->top;
}
#define EqualRect MsimeTestEqualRect
#define IsRectEmpty MsimeTestIsRectEmpty
#include <cstdlib>

#include "../../../tests/src/test_voice_overlay_layout.cpp"
