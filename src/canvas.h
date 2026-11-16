#pragma once
// The captured image plus pen/highlighter strokes with undo/redo. One canvas at a time (the open overlay).
#include <windows.h>

void canvas_open(HBITMAP bmp, int w, int h);  // takes ownership of bmp (32bpp top-down DIB section)
void canvas_close();                          // frees everything, including undo history
HDC canvas_dc();                              // the current image (with strokes), for painting and copying
HDC canvas_dim_dc();                          // the same image pre-dimmed, for everything outside the selection

// A stroke in progress. blend is B_COPY (pen) or a highlighter blend; each call returns the dirty rect.
RECT canvas_stroke_begin(COLORREF color, int blend, int width, POINT p);
RECT canvas_stroke_add(POINT p);
void canvas_stroke_end();

bool canvas_can_undo();
bool canvas_can_redo();
bool canvas_undo();  // true if the image changed
bool canvas_redo();
