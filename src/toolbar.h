#pragma once
// The floating toolbar: item model, layout next to the selection, hit-testing and drawing.
#include "ui.h"

enum { T_SELECT, T_PEN, T_HIGHLIGHT };
enum { A_NONE, A_UNDO, A_REDO, A_COPY, A_CLOSE };

struct Item { int tool, color, action; wchar_t glyph; bool sepAfter; const wchar_t* tip; };
inline const Item kItems[] = {  // glyphs: Segoe Fluent Icons / Segoe MDL2 Assets
    {T_SELECT, -1, A_NONE, 0xE7A8, false, L"Select / move / resize   S"},
    {T_PEN, -1, A_NONE, 0xE70F, false, L"Pen   P"},
    {T_HIGHLIGHT, -1, A_NONE, 0xE7E6, true, L"Highlighter   H"},
    {-1, 0, A_NONE, 0, false, L"Red   1"},
    {-1, 1, A_NONE, 0, false, L"Yellow   2"},
    {-1, 2, A_NONE, 0, false, L"Green   3"},
    {-1, 3, A_NONE, 0, false, L"Blue   4"},
    {-1, 4, A_NONE, 0, false, L"White   5"},
    {-1, 5, A_NONE, 0, true, L"Black   6"},
    {-1, -1, A_UNDO, 0xE7A7, false, L"Undo   Ctrl+Z"},
    {-1, -1, A_REDO, 0xE7A6, true, L"Redo   Ctrl+Y"},
    {-1, -1, A_COPY, 0xE8C8, false, L"Copy & close   Ctrl+C / Enter"},
    {-1, -1, A_CLOSE, 0xE711, false, L"Close   Esc"},
};
inline constexpr int N_ITEMS = sizeof(kItems) / sizeof(kItems[0]);

struct Toolbar { RECT bar, items[N_ITEMS]; };
struct ToolbarState { int tool, color, hover; bool canUndo, canRedo; };

// Centered just below the selection; above it if there's no room; inside it if neither. Screen is w x h.
void toolbar_layout(Toolbar& t, RECT sel, int w, int h);
int toolbar_hit(const Toolbar& t, POINT p);                       // -2 outside, -1 background, >=0 item
RECT toolbar_tip_rect(const Toolbar& t, int i, RECT sel, int h);  // max area item i's tooltip can cover
bool toolbar_disabled(int i, const ToolbarState& st);
void toolbar_draw(gp::Graphics& g, HDC dc, const Toolbar& t, const ToolbarState& st);
