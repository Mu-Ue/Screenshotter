#include <windows.h>
#include <cassert>

// Substitute only clipboard operations. The selection, GDI bitmaps and cleanup are real.
namespace {
int attempts, closes, busy;
bool canEmpty, canSet;
HBITMAP accepted;

BOOL try_open(HWND) { return ++attempts > busy; }
BOOL try_empty() { return canEmpty; }
HANDLE try_set(UINT format, HANDLE image) {
    assert(format == CF_BITMAP && !accepted);
    if (!canSet) return nullptr;
    accepted = static_cast<HBITMAP>(image);
    return image;
}
BOOL close_test_clipboard() { ++closes; return TRUE; }
}

#define OpenClipboard try_open
#define EmptyClipboard try_empty
#define SetClipboardData try_set
#define CloseClipboard close_test_clipboard
#include "../src/overlay.cpp"
#undef OpenClipboard
#undef EmptyClipboard
#undef SetClipboardData
#undef CloseClipboard

void test_clipboard() {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), 64, -64, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP image = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    assert(image && bits);
    memset(bits, 0x55, 64 * 64 * 4);
    assert(canvas_open(image, 64, 64));
    g_w = g_h = 64;
    g_a = {1, 2};
    g_b = {32, 34};
    busy = 10;
    assert(!copy_to_clipboard() && attempts == 10 && !closes);
    busy = attempts = 0;
    assert(!copy_to_clipboard() && closes == 1 && !accepted);
    canEmpty = true;
    assert(!copy_to_clipboard() && closes == 2 && !accepted);
    attempts = 0;
    busy = 1;
    canSet = true;
    assert(copy_to_clipboard() && attempts == 2 && closes == 3 && accepted);
    BITMAP out{};
    assert(GetObject(accepted, sizeof(out), &out) && out.bmWidth == 31 && out.bmHeight == 32);
    DeleteObject(accepted);
    accepted = nullptr;
    g_b.x = 65;
    assert(!copy_to_clipboard() && attempts == 2);
    canvas_close();
}
