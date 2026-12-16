#pragma once
#include <windows.h>

// Grabs monitor rect `r` (virtual-screen pixels) into a 32bpp top-down DIB section via GDI. Null on failure.
HBITMAP capture(RECT r);
