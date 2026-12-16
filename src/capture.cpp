#include "capture.h"
#include <limits.h>

// GDI, not DXGI Desktop Duplication: no D3D device, so no GPU driver state in this process
// (measured: ~30-45 MB less commit, ~600 fewer handles, ~40 ms less startup) for ~15 ms more per PrtSc.
// Nearly all of the time is DWM reading the screen back inside BitBlt (measured 13-17 ms at 2560x1440).
HBITMAP capture(RECT r) {
    if (IsRectEmpty(&r) || (long long)r.right - r.left > INT_MAX / 4 ||
        (long long)r.bottom - r.top > INT_MAX) return nullptr;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (4ULL * w * h > MAXDWORD) return nullptr;  // DIB byte size must fit a DWORD
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* bits;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!b) return nullptr;
    HDC s = GetDC(nullptr), m = s ? CreateCompatibleDC(s) : nullptr;
    HGDIOBJ o = m ? SelectObject(m, b) : nullptr;
    BOOL ok = o && BitBlt(m, 0, 0, w, h, s, r.left, r.top, SRCCOPY | CAPTUREBLT);  // CAPTUREBLT: include layered windows
    if (m) DeleteDC(m);
    if (s) ReleaseDC(nullptr, s);
    if (!ok) { DeleteObject(b); return nullptr; }
    return b;
}
