#pragma once
// The captured image plus pen/highlighter strokes with undo/redo. One canvas at a time (the open overlay).
#include <windows.h>

bool canvas_open(HBITMAP bmp, int w, int h);  // takes ownership of bmp (32bpp top-down DIB section)
void canvas_close();                          // frees everything, including undo history
HDC canvas_dc();                              // the current image (with strokes), for painting and copying
void canvas_dim_to(BYTE* dst, RECT r, int y0, RECT selection);  // the image dimmed, for r, into a full-width 32bpp buffer whose row 0 is image row y0

// A stroke in progress. blend is B_COPY (pen) or a highlighter blend; each call returns the dirty rect.
// An empty rect from canvas_stroke_begin means no stroke was started.
RECT canvas_stroke_begin(COLORREF color, int blend, int width, POINT p);
RECT canvas_stroke_add(POINT p);
void canvas_stroke_end();

bool canvas_can_undo();
bool canvas_can_redo();
bool canvas_undo();  // true if the image changed
bool canvas_redo();
