#pragma once
// Shared look: DPI scale, fonts, GDI+ lifetime and the drawing primitives the overlay uses.
#include <windows.h>
#include <gdiplus.h>
#include <commctrl.h>
namespace gp = Gdiplus;

// A message (TaskDialog: silent, unlike MessageBox). Returns the pressed button (IDOK, IDYES...), 0 if not shown.
int ui_dialog(HWND owner, const wchar_t* main, const wchar_t* content, TASKDIALOG_COMMON_BUTTON_FLAGS buttons, PCWSTR icon);

int S(int v);                 // scale a 96-DPI pixel value to the overlay's DPI
void ui_set_scale(double s);  // for tests; ui_open sets it from the window
void ui_prewarm();            // start GDI+ ahead of the first capture
void ui_open(HWND w);         // per overlay: DPI scale + fonts (fonts are reused while the DPI stays the same)
void ui_close();              // frees fonts
void ui_shutdown();           // at exit: fonts + GDI+

HFONT ui_icon_font();  // Segoe Fluent Icons / MDL2 Assets
HFONT ui_text_font();  // Segoe UI

gp::RectF rf(RECT r);
gp::Color gc(COLORREF c, BYTE a = 255);
void fill_round(gp::Graphics& g, RECT r, float rad, gp::Color c, const gp::Pen* border = nullptr);
// GDI text: hinted ClearType, pixel-aligned. Call g.Flush() first so GDI+ shapes underneath are on the DC.
void draw_text(HDC dc, const wchar_t* s, int len, HFONT f, RECT r, COLORREF c);
// Rounded dark badge with text; x is the left edge, or the center when centerX.
void draw_badge(gp::Graphics& g, HDC dc, const wchar_t* s, int x, int y, int h, bool centerX);
