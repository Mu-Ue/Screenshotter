#pragma once
#include <windows.h>

// Grabs monitor `mon` (rect `r` in virtual-screen pixels) into a 32bpp top-down DIB section.
// DXGI Desktop Duplication first (sees fullscreen games), GDI fallback. Null on failure.
HBITMAP capture(HMONITOR mon, RECT r);

// Create the D3D device ahead of time (it costs ~30 ms), so PrtSc doesn't pay for it.
void capture_prewarm();

// Free the per-capture GPU objects. Call after the overlay is visible: releasing them takes milliseconds
// that the user shouldn't wait for.
void capture_release();
