#pragma once
#include <windows.h>

// Grabs monitor `mon` (rect `r` in virtual-screen pixels) into a 32bpp top-down DIB section.
// DXGI Desktop Duplication first (sees fullscreen games), GDI fallback. Null on failure.
HBITMAP capture(HMONITOR mon, RECT r);
