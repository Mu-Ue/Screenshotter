#pragma once
// The fullscreen capture overlay: selection, drawing, toolbar, clipboard.
#include <windows.h>

void overlay_register(HINSTANCE inst);  // once at startup
void overlay_prewarm();                 // create the (hidden, reused) overlay window ahead of the first PrtSc
void overlay_open();                    // capture the monitor under the mouse and show the overlay
void overlay_close();                   // no-op if not open
