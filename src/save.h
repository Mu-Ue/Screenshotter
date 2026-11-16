#pragma once
// Ctrl+S: Save As dialog, opening in Pictures\Screenshotter, writes the bitmap as PNG.
#include <windows.h>

// True when the file was written; false when cancelled or it failed (the user was told).
bool save_dialog(HWND owner, HBITMAP bmp);
