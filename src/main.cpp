#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <imm.h>
#include <assert.h>
#include <stdio.h>
#include <vector>
#include "capture.h"
namespace gp = Gdiplus;

// ---------- tools & toolbar model ----------
enum { T_SELECT, T_PEN, T_HIGHLIGHT };
enum { A_NONE, A_UNDO, A_REDO, A_COPY, A_CLOSE };
static const COLORREF kPen[] = {RGB(255, 59, 48), RGB(255, 204, 0), RGB(52, 199, 89),
                                RGB(10, 132, 255), RGB(255, 255, 255), RGB(24, 24, 24)};
// Highlighter per color: multiply blend with a tint (like a real marker: text underneath stays readable).
// White can't tint by multiplying, so it uses a screen blend (lightens). Black multiplies dark (redacts).
enum { B_COPY, B_MUL, B_SCREEN };
static const COLORREF kHl[] = {RGB(255, 140, 130), RGB(255, 235, 40), RGB(140, 235, 140),
                               RGB(140, 195, 255), RGB(170, 170, 170), RGB(60, 60, 60)};
static const int kHlBlend[] = {B_MUL, B_MUL, B_MUL, B_MUL, B_SCREEN, B_MUL};
static const wchar_t* const kColorName[] = {L"Red   1", L"Yellow   2", L"Green   3", L"Blue   4", L"White   5", L"Black   6"};

struct Item { int tool, color, action; wchar_t glyph; bool sepAfter; const wchar_t* tip; };
static const Item kItems[] = {  // glyphs: Segoe Fluent Icons / Segoe MDL2 Assets
    {T_SELECT, -1, A_NONE, 0xE7A8, false, L"Select / move / resize   S"},
    {T_PEN, -1, A_NONE, 0xE70F, false, L"Pen   P"},
    {T_HIGHLIGHT, -1, A_NONE, 0xE7E6, true, L"Highlighter   H"},
    {-1, 0, A_NONE, 0, false, kColorName[0]},
    {-1, 1, A_NONE, 0, false, kColorName[1]},
    {-1, 2, A_NONE, 0, false, kColorName[2]},
    {-1, 3, A_NONE, 0, false, kColorName[3]},
    {-1, 4, A_NONE, 0, false, kColorName[4]},
    {-1, 5, A_NONE, 0, true, kColorName[5]},
    {-1, -1, A_UNDO, 0xE7A7, false, L"Undo   Ctrl+Z"},
    {-1, -1, A_REDO, 0xE7A6, true, L"Redo   Ctrl+Y"},
    {-1, -1, A_COPY, 0xE8C8, false, L"Copy & close   Ctrl+C / Enter"},
    {-1, -1, A_CLOSE, 0xE711, false, L"Close   Esc"},
};
static const int N_ITEMS = sizeof(kItems) / sizeof(kItems[0]);
enum { WM_TRAY = WM_APP + 1, HOTKEY_ID = 1, CMD_EXIT = 1, CMD_SHOT = 2 };
enum { M_NONE, M_SIZE, M_MOVE, M_PEN };  // drag modes; M_SIZE = new selection or resizing an edge/corner
enum { E_L = 1, E_T = 2, E_R = 4, E_B = 8 };

// ---------- state ----------
static HINSTANCE g_inst;
static HWND g_msg, g_ov, g_prevFg;
static HICON g_icon;
static UINT g_taskbarCreated;
static ULONG_PTR g_gdipToken;
static HFONT g_iconFont, g_textFont;  // GDI + ClearType: crisper than GDI+ grayscale text
static HDC g_cap, g_dimDC;
static HBITMAP g_bmp;
static HGDIOBJ g_oldBmp, g_oldPen;
static HPEN g_pen;  // non-null while a pen stroke is in progress
static int g_w, g_h, g_tool, g_color, g_hover = -1, g_mode;  // g_color: index into kPen/kHl, kept between captures
static double g_scale = 1;
static bool g_hasSel, g_hadSel, g_moveX, g_moveY;
static POINT g_a, g_b, g_last, g_off;  // selection = norm_rect(g_a anchor, g_b moving point)
static RECT g_prevSel, g_bar, g_items[N_ITEMS];

// Undo/redo: strokes [0, g_done) are applied to g_cap; the rest can be redone.
// g_orig is the untouched capture, made on the first stroke so selection-only use costs no extra RAM.
struct Stroke { COLORREF color; int blend, width; std::vector<POINT> pts; };
static std::vector<Stroke> g_strokes;
static size_t g_done;
static HDC g_orig;
static HBITMAP g_origBmp;
static HGDIOBJ g_origOld;
static BYTE* g_capBits;  // g_bmp's pixels (32bpp top-down DIB), for highlighter blending
static HDC g_back;       // off-screen back buffer for flicker-free painting (overlay lifetime only)
static HBITMAP g_backBmp;
static HGDIOBJ g_backOld;

// Highlighter masks (1bpp, full screen, made on the first highlighter stroke): [0] = scratch for the newest
// segment, [1] = pixels this stroke already blended, so overlapping segments don't darken twice.
static HDC g_mask[2];
static HBITMAP g_maskBmp[2];
static HGDIOBJ g_maskOld[2];
static BYTE* g_maskBits[2];
static int g_maskStride;

static int S(int v) { return (int)(v * g_scale + 0.5); }

// Drag from a to b in any direction -> normalized rect.
static RECT norm_rect(POINT a, POINT b) {
    return {min(a.x, b.x), min(a.y, b.y), max(a.x, b.x), max(a.y, b.y)};
}
static RECT sel_rect() { return norm_rect(g_a, g_b); }

// Which edges of s grab p (E_* mask, 0 = none). The zone reaches `out` px outside the edge but only
// `in` px inside, so edges are easy to catch without stealing the inside (move/draw).
static int edge_hit(RECT s, POINT p, int in, int out) {
    RECT o = s;
    InflateRect(&o, out, out);
    if (!PtInRect(&o, p)) return 0;
    int m = 0;
    if (p.x <= s.left + in) m |= E_L;
    else if (p.x >= s.right - in) m |= E_R;
    if (p.y <= s.top + in) m |= E_T;
    else if (p.y >= s.bottom - in) m |= E_B;
    return m;
}
static int grab_edge(RECT s, POINT p) { return edge_hit(s, p, S(24), S(24)); }  // same reach inside and outside
static LPCWSTR edge_cursor(int m) {
    if (m == (E_L | E_T) || m == (E_R | E_B)) return IDC_SIZENWSE;
    if (m == (E_R | E_T) || m == (E_L | E_B)) return IDC_SIZENESW;
    return (m & (E_L | E_R)) ? IDC_SIZEWE : IDC_SIZENS;
}

// ---------- layout ----------
// Toolbar sits centered just below the selection; above it if there's no room; inside it if neither.
static void layout() {
    int btn = S(36), gap = S(4), pad = S(6), sep = S(13), w = pad * 2;
    for (int i = 0; i < N_ITEMS; i++) w += btn + (i == N_ITEMS - 1 ? 0 : kItems[i].sepAfter ? sep : gap);
    int h = btn + pad * 2, m = S(12), e = S(8);
    RECT s = sel_rect();
    int x = max(e, min(g_w - w - e, (s.left + s.right) / 2 - w / 2));
    int y = s.bottom + m;
    if (y + h > g_h - e) y = s.top - m - h;
    if (y < e) y = max(e, min(g_h - h - e, (int)s.bottom - m - h));
    g_bar = {x, y, x + w, y + h};
    x += pad;
    for (int i = 0; i < N_ITEMS; i++) {
        g_items[i] = {x, y + pad, x + btn, y + pad + btn};
        x += btn + (kItems[i].sepAfter ? sep : gap);
    }
}
static bool bar_visible() { return g_hasSel && (g_mode == M_NONE || g_mode == M_PEN); }
// -2 = outside toolbar, -1 = toolbar background, >=0 = item.
static int hit(POINT p) {
    if (!bar_visible() || !PtInRect(&g_bar, p)) return -2;
    for (int i = 0; i < N_ITEMS; i++)
        if (PtInRect(&g_items[i], p)) return i;
    return -1;
}
static RECT tip_rect(int i) {  // max area a tooltip can cover (for invalidation)
    int cx = (g_items[i].left + g_items[i].right) / 2, w = S(260), h = S(30);
    // On the side of the bar away from the selection, so it never covers the edge or its handles.
    bool below = g_bar.top >= sel_rect().bottom;
    int y = below ? g_bar.bottom + S(8) : g_bar.top - S(8) - h;
    if (y < 0 || y + h > g_h) y = below ? g_bar.top - S(8) - h : g_bar.bottom + S(8);
    return {cx - w / 2, y, cx + w / 2, y + h};
}
static RECT label_rect(RECT s) {  // max area of the "W × H" badge
    int w = S(140), h = S(26), y = s.top - h - S(6);
    if (y < 0) y = s.top + S(6);
    return {s.left, y, s.left + w, y + h};
}
static RECT hint_rect() { return {g_w / 2 - S(220), S(24), g_w / 2 + S(220), S(24) + S(34)}; }

// ---------- invalidation (repaint only what changed) ----------
static void inval(RECT r) { InvalidateRect(g_ov, &r, FALSE); }
static void inval_all() { InvalidateRect(g_ov, nullptr, FALSE); }
static void inval_item(int i) {
    if (i < 0) return;
    inval(g_items[i]);
    inval(tip_rect(i));
}
static void inval_frame(RECT r) {  // outline + resize handles
    int t = S(5) + 3;
    InflateRect(&r, t, t);
    inval({r.left, r.top, r.right, r.top + 2 * t});
    inval({r.left, r.bottom - 2 * t, r.right, r.bottom});
    inval({r.left, r.top, r.left + 2 * t, r.bottom});
    inval({r.right - 2 * t, r.top, r.right, r.bottom});
}
// Selection o -> n: the dimming changes only in the XOR of the two rects, plus outlines and badges.
static void inval_sel(RECT o, RECT n) {
    HRGN a = CreateRectRgnIndirect(&o), b = CreateRectRgnIndirect(&n);
    CombineRgn(a, a, b, RGN_XOR);
    InvalidateRgn(g_ov, a, FALSE);
    DeleteObject(a);
    DeleteObject(b);
    inval_frame(o);
    inval_frame(n);
    inval(label_rect(o));
    inval(label_rect(n));
}
static RECT seg_box(POINT a, POINT b, int width) {  // everything a pen segment can touch
    RECT r = norm_rect(a, b);
    InflateRect(&r, width / 2 + 2, width / 2 + 2);
    return r;
}
static void inval_seg(POINT a, POINT b, int width) { inval(seg_box(a, b, width)); }
static void hide_bar() {  // call before a selection drag starts: the bar disappears until it ends
    inval(g_bar);
    inval_item(g_hover);
    g_hover = -1;
}

// ---------- painting ----------
static gp::RectF rf(RECT r) {
    return gp::RectF((float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
}
static gp::Color gc(COLORREF c, BYTE a = 255) { return gp::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

static void fill_round(gp::Graphics& g, RECT r, float rad, gp::Color c, const gp::Pen* border = nullptr) {
    gp::RectF f = rf(r);
    float d = rad * 2;
    gp::GraphicsPath p;
    p.AddArc(f.X, f.Y, d, d, 180, 90);
    p.AddArc(f.X + f.Width - d, f.Y, d, d, 270, 90);
    p.AddArc(f.X + f.Width - d, f.Y + f.Height - d, d, d, 0, 90);
    p.AddArc(f.X, f.Y + f.Height - d, d, d, 90, 90);
    p.CloseFigure();
    gp::SolidBrush b(c);
    g.FillPath(&b, &p);
    if (border) g.DrawPath(border, &p);
}

// GDI text: hinted ClearType, pixel-aligned. Call g.Flush() first so GDI+ shapes underneath are on the DC.
static void draw_text(HDC dc, const wchar_t* s, int len, HFONT f, RECT r, COLORREF c) {
    HGDIOBJ o = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s, len, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, o);
}

// Rounded dark badge with text; x is the left edge, or the center when centerX.
static void draw_badge(gp::Graphics& g, HDC dc, const wchar_t* s, int x, int y, int h, bool centerX) {
    HGDIOBJ o = SelectObject(dc, g_textFont);
    SIZE z;
    GetTextExtentPoint32W(dc, s, lstrlenW(s), &z);
    SelectObject(dc, o);
    int w = z.cx + S(20);
    if (centerX) x -= w / 2;
    RECT r{x, y, x + w, y + h};
    fill_round(g, r, (float)S(6), gp::Color(255, 30, 30, 34));  // opaque: ClearType needs a solid background
    g.Flush(gp::FlushIntentionSync);
    draw_text(dc, s, -1, g_textFont, r, RGB(240, 240, 245));
}

static bool item_disabled(int i) {
    return (kItems[i].action == A_UNDO && g_done == 0) || (kItems[i].action == A_REDO && g_done == g_strokes.size());
}

static void draw_toolbar(gp::Graphics& g, HDC dc) {
    gp::Pen border(gp::Color(255, 64, 64, 72), 1.f);
    fill_round(g, g_bar, (g_bar.bottom - g_bar.top) / 2.f, gp::Color(245, 30, 30, 34), &border);
    const gp::Color hoverBg(40, 255, 255, 255), accent(255, 0, 103, 192);
    for (int i = 0; i < N_ITEMS; i++) {
        const Item& it = kItems[i];
        RECT r = g_items[i];
        bool active = it.color >= 0 ? it.color == g_color : it.action == A_NONE && it.tool == g_tool;
        bool hover = i == g_hover, disabled = item_disabled(i);
        if (it.color >= 0) {
            if (hover && !active) fill_round(g, r, (float)S(8), hoverBg);
            float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f, d = (float)S(18), D = (float)S(28);
            if (active) {
                gp::Pen ring(gp::Color(255, 255, 255, 255), (float)S(2));
                g.DrawEllipse(&ring, cx - D / 2, cy - D / 2, D, D);
            }
            COLORREF c = kPen[it.color];
            gp::SolidBrush b(gc(c));
            g.FillEllipse(&b, cx - d / 2, cy - d / 2, d, d);
            if (c == kPen[5]) {  // keep the black dot visible on the dark bar
                gp::Pen e(gp::Color(140, 255, 255, 255), 1.f);
                g.DrawEllipse(&e, cx - d / 2, cy - d / 2, d, d);
            }
        } else {
            if (active) fill_round(g, r, (float)S(8), accent);
            else if (hover && !disabled) fill_round(g, r, (float)S(8), hoverBg);
        }
        if (it.sepAfter) {
            float x = (float)(r.right + S(13) / 2);
            gp::Pen sp(gp::Color(50, 255, 255, 255), 1.f);
            g.DrawLine(&sp, x, (float)(r.top + S(8)), x, (float)(r.bottom - S(8)));
        }
    }
    g.Flush(gp::FlushIntentionSync);
    for (int i = 0; i < N_ITEMS; i++) {  // icon glyphs on top, with GDI ClearType
        const Item& it = kItems[i];
        if (!it.glyph) continue;
        COLORREF fg = item_disabled(i) ? RGB(90, 90, 96) : RGB(240, 240, 245);  // UI icons stay neutral
        draw_text(dc, &it.glyph, 1, g_iconFont, g_items[i], fg);
    }
}

static void paint(HDC dc) {
    BitBlt(dc, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY);  // clipped to the update region by BeginPaint
    RECT s = sel_rect();
    // Dim everything that will NOT be copied (the whole screen until an area is selected).
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 120, 0};
    RECT d[4] = {{0, 0, g_w, s.top}, {0, s.bottom, g_w, g_h}, {0, s.top, s.left, s.bottom}, {s.right, s.top, g_w, s.bottom}};
    if (!g_hasSel) d[0] = {0, 0, g_w, g_h}, d[1] = d[2] = d[3] = {};
    for (RECT& r : d)
        if (r.right > r.left && r.bottom > r.top)
            GdiAlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, g_dimDC, 0, 0, 1, 1, bf);
    if (g_hasSel) {
        SelectObject(dc, GetStockObject(DC_PEN));
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetDCPenColor(dc, RGB(255, 255, 255));
        Rectangle(dc, s.left - 1, s.top - 1, s.right + 1, s.bottom + 1);
        // Resize handles: corners and side midpoints.
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCPenColor(dc, RGB(0, 103, 192));
        SetDCBrushColor(dc, RGB(255, 255, 255));
        int k = S(5), mx = (s.left + s.right) / 2, my = (s.top + s.bottom) / 2;
        POINT hp[8] = {{s.left, s.top}, {mx, s.top}, {s.right, s.top}, {s.right, my},
                       {s.right, s.bottom}, {mx, s.bottom}, {s.left, s.bottom}, {s.left, my}};
        for (POINT& q : hp) Rectangle(dc, q.x - k, q.y - k, q.x + k + 1, q.y + k + 1);
    }
    RECT lr = label_rect(s), hr = hint_rect(), tr = g_hover >= 0 ? tip_rect(g_hover) : RECT{};
    bool label = g_hasSel && RectVisible(dc, &lr), hint = !g_hasSel && RectVisible(dc, &hr);
    bool bar = bar_visible() && RectVisible(dc, &g_bar), tip = bar_visible() && g_hover >= 0 && RectVisible(dc, &tr);
    if (!label && !hint && !bar && !tip) return;  // e.g. pen strokes: skip GDI+ entirely
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    if (label) {
        wchar_t t[32];
        swprintf_s(t, L"%d \x00D7 %d", s.right - s.left, s.bottom - s.top);
        draw_badge(g, dc, t, lr.left, lr.top, lr.bottom - lr.top, false);
    }
    if (hint) draw_badge(g, dc, L"Drag to select an area   \x00B7   Esc to cancel", g_w / 2, hr.top, hr.bottom - hr.top, true);
    if (bar) draw_toolbar(g, dc);
    if (tip) draw_badge(g, dc, kItems[g_hover].tip, (tr.left + tr.right) / 2, tr.top, tr.bottom - tr.top, true);
}

// ---------- pen strokes ----------
static int stroke_width(const Stroke& s) { return s.width; }

// Live drawing and undo/redo replay share these, so a redone stroke is pixel-identical.
static void pen_begin(const Stroke& s) {
    g_pen = CreatePen(PS_SOLID, s.width, s.color);
    g_oldPen = SelectObject(g_cap, g_pen);
    MoveToEx(g_cap, s.pts[0].x, s.pts[0].y, nullptr);
    LineTo(g_cap, s.pts[0].x + 1, s.pts[0].y);  // a click leaves a dot
}
static void pen_end() {
    SelectObject(g_cap, g_oldPen);
    DeleteObject(g_pen);
    g_pen = nullptr;
}

// ----- highlighter: draw the shape into a 1bpp mask with GDI, then blend each newly covered pixel once -----
static void masks_create() {
    struct { BITMAPINFOHEADER h; RGBQUAD pal[2]; } bi{};
    bi.h = {sizeof(BITMAPINFOHEADER), g_w, -g_h, 1, 1, BI_RGB};
    bi.pal[1] = {255, 255, 255, 0};
    g_maskStride = ((g_w + 31) / 32) * 4;
    for (int k = 0; k < 2; k++) {  // DIB sections start zeroed = empty mask
        g_maskBmp[k] = CreateDIBSection(nullptr, (BITMAPINFO*)&bi, DIB_RGB_COLORS, (void**)&g_maskBits[k], nullptr, 0);
        g_mask[k] = CreateCompatibleDC(nullptr);
        g_maskOld[k] = SelectObject(g_mask[k], g_maskBmp[k]);
    }
}
static void mask_line(const Stroke& s, size_t from, size_t to) {  // segments from..to into mask 0 (from==to: dot)
    HPEN pen = CreatePen(PS_SOLID, s.width, RGB(255, 255, 255));
    HGDIOBJ o = SelectObject(g_mask[0], pen);
    MoveToEx(g_mask[0], s.pts[from].x, s.pts[from].y, nullptr);
    if (from == to) LineTo(g_mask[0], s.pts[from].x + 1, s.pts[from].y);
    for (size_t i = from + 1; i <= to; i++) LineTo(g_mask[0], s.pts[i].x, s.pts[i].y);
    SelectObject(g_mask[0], o);
    DeleteObject(pen);
}
static void mask_apply(const Stroke& s, RECT r) {  // blend pixels in mask 0 not yet in mask 1; clear mask 0
    GdiFlush();  // GDI drawing must land in memory before we touch bits directly
    r.left = max(0L, r.left), r.top = max(0L, r.top), r.right = min((LONG)g_w, r.right), r.bottom = min((LONG)g_h, r.bottom);
    int tb = GetBValue(s.color), tg = GetGValue(s.color), tr = GetRValue(s.color);
    for (int y = r.top; y < r.bottom; y++) {
        BYTE *m = g_maskBits[0] + (size_t)y * g_maskStride, *cov = g_maskBits[1] + (size_t)y * g_maskStride;
        BYTE* px = g_capBits + (size_t)y * g_w * 4;
        for (int x = r.left; x < r.right; x++) {
            BYTE bit = (BYTE)(0x80 >> (x & 7));
            if (!(m[x >> 3] & bit) || (cov[x >> 3] & bit)) continue;
            cov[x >> 3] |= bit;
            BYTE* p = px + x * 4;  // BGRA
            if (s.blend == B_MUL) {
                p[0] = (BYTE)((p[0] * tb + 127) / 255), p[1] = (BYTE)((p[1] * tg + 127) / 255), p[2] = (BYTE)((p[2] * tr + 127) / 255);
            } else {
                p[0] = (BYTE)(255 - ((255 - p[0]) * (255 - tb) + 127) / 255);
                p[1] = (BYTE)(255 - ((255 - p[1]) * (255 - tg) + 127) / 255);
                p[2] = (BYTE)(255 - ((255 - p[2]) * (255 - tr) + 127) / 255);
            }
        }
    }
    PatBlt(g_mask[0], r.left, r.top, r.right - r.left, r.bottom - r.top, BLACKNESS);
}
static void hl_begin(const Stroke& s) {
    if (!g_mask[0]) masks_create();
    PatBlt(g_mask[1], 0, 0, g_w, g_h, BLACKNESS);  // new stroke: nothing covered yet
    mask_line(s, 0, 0);
    mask_apply(s, seg_box(s.pts[0], s.pts[0], s.width));
}
static void hl_add_last(const Stroke& s) {  // the newest segment of a live stroke
    size_t n = s.pts.size();
    mask_line(s, n - 2, n - 1);
    mask_apply(s, seg_box(s.pts[n - 2], s.pts[n - 1], s.width));
}

static void draw_stroke(const Stroke& s) {
    if (s.blend != B_COPY) {
        hl_begin(s);
        if (s.pts.size() < 2) return;
        mask_line(s, 0, s.pts.size() - 1);
        RECT box = seg_box(s.pts[0], s.pts[0], s.width);
        for (const POINT& p : s.pts) {
            RECT q = seg_box(p, p, s.width);
            UnionRect(&box, &box, &q);
        }
        mask_apply(s, box);
        return;
    }
    pen_begin(s);
    for (size_t i = 1; i < s.pts.size(); i++) LineTo(g_cap, s.pts[i].x, s.pts[i].y);
    pen_end();
}

static void end_drag() {
    int m = g_mode;
    if (m == M_NONE) return;
    g_mode = M_NONE;
    if (m == M_PEN) {
        if (g_pen) pen_end();  // highlighter strokes don't hold a pen
        return;
    }
    RECT r = sel_rect();
    if (m == M_SIZE && (r.right - r.left < 2 || r.bottom - r.top < 2)) {
        // A click or a collapsed rect: keep the previous selection instead of losing it.
        g_hasSel = g_hadSel;
        g_a = {g_prevSel.left, g_prevSel.top};
        g_b = {g_prevSel.right, g_prevSel.bottom};
        inval_all();
    }
    layout();
    inval(g_bar);
}

static void undo() {
    end_drag();
    if (!g_done || !g_orig) return;
    g_done--;
    BitBlt(g_cap, 0, 0, g_w, g_h, g_orig, 0, 0, SRCCOPY);
    for (size_t i = 0; i < g_done; i++) draw_stroke(g_strokes[i]);
    inval_all();
}
static void redo() {
    end_drag();
    if (g_done == g_strokes.size()) return;
    draw_stroke(g_strokes[g_done++]);
    inval_all();
}

// ---------- clipboard ----------
static void copy_to_clipboard() {
    RECT r = sel_rect();
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC sdc = GetDC(nullptr);
    HBITMAP b = CreateCompatibleBitmap(sdc, w, h);
    if (b) {
        HDC m = CreateCompatibleDC(sdc);
        HGDIOBJ o = SelectObject(m, b);
        BitBlt(m, 0, 0, w, h, g_cap, r.left, r.top, SRCCOPY);
        SelectObject(m, o);
        DeleteDC(m);
        // CF_BITMAP: Windows synthesizes CF_DIB for apps that want it. Clipboard owns b on success.
        if (OpenClipboard(g_ov)) {
            EmptyClipboard();
            if (SetClipboardData(CF_BITMAP, b)) b = nullptr;
            CloseClipboard();
        }
        if (b) DeleteObject(b);
    }
    ReleaseDC(nullptr, sdc);
}

// ---------- overlay lifecycle ----------
static void free_capture() {
    SelectObject(g_cap, g_oldBmp);
    DeleteObject(g_bmp);
    DeleteDC(g_cap);
    g_cap = nullptr;
    g_bmp = nullptr;
    if (g_orig) {
        SelectObject(g_orig, g_origOld);
        DeleteObject(g_origBmp);
        DeleteDC(g_orig);
        g_orig = nullptr;
    }
    for (int k = 0; k < 2; k++) {
        if (!g_mask[k]) continue;
        SelectObject(g_mask[k], g_maskOld[k]);
        DeleteObject(g_maskBmp[k]);
        DeleteDC(g_mask[k]);
        g_mask[k] = nullptr;
    }
    g_capBits = nullptr;
    if (g_back) {
        SelectObject(g_back, g_backOld);
        DeleteObject(g_backBmp);
        DeleteDC(g_back);
        g_back = nullptr;
    }
    std::vector<Stroke>().swap(g_strokes);  // actually release the memory, not just clear
    g_done = 0;
    if (g_iconFont) DeleteObject(g_iconFont);
    if (g_textFont) DeleteObject(g_textFont);
    g_iconFont = g_textFont = nullptr;
}

static void close_overlay() {
    if (!g_ov) return;
    end_drag();
    DestroyWindow(g_ov);
    g_ov = nullptr;
    free_capture();
    if (g_prevFg && IsWindow(g_prevFg)) SetForegroundWindow(g_prevFg);  // give the game/app its focus back
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);  // drop back to idle RAM
}

static void open_overlay() {
    if (g_ov) return;
    g_prevFg = GetForegroundWindow();
    POINT p;
    GetCursorPos(&p);
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    RECT m = mi.rcMonitor;
    g_w = m.right - m.left;
    g_h = m.bottom - m.top;

    // Capture before our window exists, so the frame is exactly what was on screen (e.g. the game).
    g_bmp = capture(mon, m);
    if (!g_bmp) return;
    g_cap = CreateCompatibleDC(nullptr);
    g_oldBmp = SelectObject(g_cap, g_bmp);
    DIBSECTION ds;
    GetObjectW(g_bmp, sizeof(ds), &ds);  // capture() always returns a 32bpp top-down DIB section
    g_capBits = (BYTE*)ds.dsBm.bmBits;
    g_hasSel = false;
    g_mode = M_NONE;
    g_tool = T_SELECT;
    g_hover = -1;

    if (!g_gdipToken) {  // GDI+ (delay-loaded) only once a screenshot is actually taken
        gp::GdiplusStartupInput in;
        gp::GdiplusStartup(&g_gdipToken, &in, nullptr);
    }
    if (!g_dimDC) {  // 1x1 black pixel, stretched with alpha to dim
        void* bits;
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 1, 1, 1, 32, BI_RGB};
        g_dimDC = CreateCompatibleDC(nullptr);
        SelectObject(g_dimDC, CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0));
    }

    g_ov = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"ScreenshotterOverlay", L"Screenshotter", WS_POPUP,
                           m.left, m.top, g_w, g_h, nullptr, nullptr, g_inst, nullptr);
    if (!g_ov) { free_capture(); return; }
    g_scale = GetDpiForWindow(g_ov) / 96.0;
    ImmAssociateContextEx(g_ov, nullptr, 0);  // no IME composition window on the overlay
    {
        // GDI silently substitutes missing fonts, so ask GDI+ whether the Windows 11 icon font exists.
        gp::FontFamily icons(L"Segoe Fluent Icons");  // same code points as Segoe MDL2 Assets (Windows 10)
        const wchar_t* iconFace = icons.GetLastStatus() == gp::Ok ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        g_iconFont = CreateFontW(-S(16), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, iconFace);
        g_textFont = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
    ShowWindow(g_ov, SW_SHOW);
    UpdateWindow(g_ov);         // paint before the first composition: no blank frame
    SetForegroundWindow(g_ov);  // allowed: we are handling our own hotkey / tray click
}

static void copy_and_close() {
    if (!g_hasSel) return;  // nothing selected yet: nothing to copy
    copy_to_clipboard();
    close_overlay();
}

static void set_tool(int t) {
    g_tool = t;
    inval(g_bar);
}
static void set_color(int c) {  // picking a color while selecting means "I want to draw": switch to pen
    g_color = c;
    if (g_tool == T_SELECT) g_tool = T_PEN;
    inval(g_bar);
}

static void activate(int i) {
    switch (kItems[i].action) {
    case A_UNDO: undo(); break;
    case A_REDO: redo(); break;
    case A_COPY: copy_and_close(); break;
    case A_CLOSE: close_overlay(); break;
    default: kItems[i].color >= 0 ? set_color(kItems[i].color) : set_tool(kItems[i].tool);
    }
}

// Start resizing selection s by the edges in mask e: anchor = opposite corner, moving point = grabbed one.
static void begin_size(RECT s, int e) {
    g_a.x = (e & E_L) ? s.right : s.left;
    g_b.x = (e & E_L) ? s.left : s.right;
    g_a.y = (e & E_T) ? s.bottom : s.top;
    g_b.y = (e & E_T) ? s.top : s.bottom;
    g_moveX = (e & (E_L | E_R)) != 0;
    g_moveY = (e & (E_T | E_B)) != 0;
}

static void on_lbutton_down(POINT p) {
    int i = hit(p);
    if (i > -2) {
        if (i >= 0 && !item_disabled(i)) activate(i);
        return;
    }
    SetCapture(g_ov);
    RECT s = sel_rect();
    int e = g_hasSel ? grab_edge(s, p) : 0;
    if (e) {  // resize from an edge or corner (any tool)
        g_hadSel = true;
        g_prevSel = s;
        begin_size(s, e);
        g_off = {p.x - g_b.x, p.y - g_b.y};
        g_mode = M_SIZE;
        hide_bar();
    } else if (g_hasSel && PtInRect(&s, p) && g_tool == T_SELECT) {  // move
        g_mode = M_MOVE;
        g_off = {p.x - s.left, p.y - s.top};
        hide_bar();
    } else if (g_hasSel && PtInRect(&s, p)) {  // draw
        if (!g_orig) {  // first stroke: keep the untouched image for undo
            g_orig = CreateCompatibleDC(g_cap);
            g_origBmp = CreateCompatibleBitmap(g_cap, g_w, g_h);
            g_origOld = SelectObject(g_orig, g_origBmp);
            BitBlt(g_orig, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY);
        }
        bool hl = g_tool == T_HIGHLIGHT;
        g_strokes.resize(g_done);  // a new stroke drops the redo history
        g_strokes.push_back({hl ? kHl[g_color] : kPen[g_color], hl ? kHlBlend[g_color] : B_COPY, hl ? S(22) : S(4), {p}});
        g_done++;
        g_mode = M_PEN;
        if (hl) hl_begin(g_strokes.back());
        else pen_begin(g_strokes.back());
        g_last = p;
        inval_seg(p, p, stroke_width(g_strokes.back()));
        inval(g_bar);  // undo button becomes enabled
    } else {  // new selection (outside the current one, or none yet)
        g_hadSel = g_hasSel;
        g_prevSel = s;
        g_a = g_b = p;
        g_off = {0, 0};
        g_moveX = g_moveY = true;
        g_hasSel = true;
        g_mode = M_SIZE;
        hide_bar();
        inval_all();
    }
}

static void on_mouse_move(POINT p) {
    RECT o = sel_rect();
    switch (g_mode) {
    case M_NONE: {  // hover feedback on the toolbar
        int i = hit(p), nh = i >= 0 ? i : -1;
        if (nh != g_hover) {
            inval_item(g_hover);
            g_hover = nh;
            inval_item(nh);
        }
        return;
    }
    case M_PEN:
        g_strokes.back().pts.push_back(p);
        if (g_pen) LineTo(g_cap, p.x, p.y);  // strokes go straight into the captured image
        else hl_add_last(g_strokes.back());
        inval_seg(g_last, p, stroke_width(g_strokes.back()));
        g_last = p;
        return;
    case M_SIZE:  // g_off = where inside the grab zone the edge was taken, so it doesn't jump to the cursor
        if (g_moveX) g_b.x = max(0, min(g_w, (int)(p.x - g_off.x)));
        if (g_moveY) g_b.y = max(0, min(g_h, (int)(p.y - g_off.y)));
        break;
    case M_MOVE: {
        int w = o.right - o.left, h = o.bottom - o.top;
        int x = max(0, min(g_w - w, (int)(p.x - g_off.x))), y = max(0, min(g_h - h, (int)(p.y - g_off.y)));
        g_a = {x, y};
        g_b = {x + w, y + h};
        break;
    }
    }
    inval_sel(o, sel_rect());
}

static LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        // Compose the changed region off-screen, then present it in one blit: no half-drawn frame
        // (image, then dim, then badge) is ever visible, which is what made the size badge flash.
        HRGN rgn = CreateRectRgn(0, 0, 0, 0);
        GetUpdateRgn(h, rgn, FALSE);
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (!g_back) {
            g_back = CreateCompatibleDC(dc);
            g_backBmp = CreateCompatibleBitmap(dc, g_w, g_h);
            g_backOld = SelectObject(g_back, g_backBmp);
        }
        SelectClipRgn(g_back, rgn);  // only redraw what changed
        paint(g_back);
        SelectClipRgn(g_back, nullptr);
        RECT r = ps.rcPaint;
        BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, g_back, r.left, r.top, SRCCOPY);
        EndPaint(h, &ps);
        DeleteObject(rgn);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            LPCWSTR c = IDC_CROSS;
            RECT s = sel_rect();
            int e = g_hasSel ? grab_edge(s, p) : 0;
            if (hit(p) > -2) c = IDC_HAND;
            else if (e) c = edge_cursor(e);
            else if (g_hasSel && g_tool == T_SELECT && PtInRect(&s, p)) c = IDC_SIZEALL;
            SetCursor(LoadCursorW(nullptr, c));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
        on_lbutton_down({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_MOUSEMOVE:
        on_mouse_move({max(0, min(g_w, GET_X_LPARAM(lp))), max(0, min(g_h, GET_Y_LPARAM(lp)))});
        return 0;
    case WM_LBUTTONUP:
        end_drag();
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        end_drag();
        return 0;
    case WM_RBUTTONDOWN:  // right-click: clear the selection, or close if there is none
        if (g_mode != M_NONE) return 0;
        if (g_hasSel) {
            hide_bar();
            g_hasSel = false;
            inval_all();
        } else {
            close_overlay();
        }
        return 0;
    case WM_KEYDOWN: {  // only the documented shortcuts, with exactly the documented modifiers
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        bool win = GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;  // Alt arrives as WM_SYSKEYDOWN
        if (shift || win) return 0;
        if (ctrl) {
            if (wp == 'C') copy_and_close();
            else if (wp == 'Z') undo();
            else if (wp == 'Y') redo();
        } else if (wp == VK_ESCAPE) close_overlay();
        else if (wp == VK_RETURN) copy_and_close();
        else if (wp == 'S') set_tool(T_SELECT);
        else if (wp == 'P') set_tool(T_PEN);
        else if (wp == 'H') set_tool(T_HIGHLIGHT);
        else if (wp >= '1' && wp <= '6') set_color((int)(wp - '1'));
        return 0;
    }
    // Hardening: no Alt combos, F10/Alt+Space system menu, character input or system commands.
    // Without this, Alt+F4 destroyed the overlay behind our back and PrtSc stopped working.
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR: case WM_SYSDEADCHAR:
    case WM_CHAR: case WM_DEADCHAR: case WM_SYSCOMMAND:
        return 0;
    case WM_CLOSE:  // any close request goes through our cleanup
        close_overlay();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---------- tray ----------
// App icon drawn at runtime (no resource file): blue rounded square with white crop corners.
static HICON make_icon() {
    int s = GetSystemMetrics(SM_CXICON), m = s / 4, l = s * 3 / 10, t = max(2, s / 10);
    void* bits;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB};
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color) return LoadIconW(nullptr, IDI_APPLICATION);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ o = SelectObject(dc, color);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, RGB(0, 103, 192));
    RoundRect(dc, 0, 0, s + 1, s + 1, s / 3, s / 3);
    RECT w[4] = {{m, m, m + l, m + t}, {m, m, m + t, m + l}, {s - m - l, s - m - t, s - m, s - m}, {s - m - t, s - m - l, s - m, s - m}};
    for (RECT& r : w) FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SelectObject(dc, o);
    DeleteDC(dc);
    DWORD* px = (DWORD*)bits;  // GDI leaves alpha at 0: make every painted pixel opaque
    for (int i = 0; i < s * s; i++)
        if (px[i]) px[i] |= 0xFF000000;
    HBITMAP mask = CreateBitmap(s, s, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return ic ? ic : LoadIconW(nullptr, IDI_APPLICATION);
}

static void tray(DWORD op, const wchar_t* balloon = nullptr) {
    NOTIFYICONDATAW n{sizeof(n)};
    n.hWnd = g_msg;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = g_icon;
    lstrcpynW(n.szTip, L"Screenshotter \x2014 press Print Screen", ARRAYSIZE(n.szTip));
    if (balloon) {
        n.uFlags |= NIF_INFO;
        n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
        lstrcpynW(n.szInfoTitle, L"Screenshotter is running", ARRAYSIZE(n.szInfoTitle));
        lstrcpynW(n.szInfo, balloon, ARRAYSIZE(n.szInfo));
    }
    Shell_NotifyIconW(op, &n);
}

static LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated) {  // Explorer restarted: re-add the icon or there's no way to exit
        tray(NIM_ADD);
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        if (wp == HOTKEY_ID) open_overlay();  // only our own PrtSc registration
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) {
            open_overlay();
        } else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
            POINT p;
            GetCursorPos(&p);
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, CMD_SHOT, L"Take screenshot\tPrtSc");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, CMD_EXIT, L"Exit");
            SetForegroundWindow(h);  // required so the menu closes when clicking elsewhere
            int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
            DestroyMenu(m);
            if (cmd == CMD_SHOT) open_overlay();
            if (cmd == CMD_EXIT) DestroyWindow(h);
        }
        return 0;
    case WM_DESTROY:
        close_overlay();
        tray(NIM_DELETE);
        if (g_gdipToken) gp::GdiplusShutdown(g_gdipToken);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

#ifdef SELFTEST
static void set_sel(RECT r) {
    g_a = {r.left, r.top};
    g_b = {r.right, r.bottom};
    g_hasSel = true;
    g_mode = M_NONE;
}
int main() {
    RECT r = norm_rect({50, 80}, {10, 20});
    assert(r.left == 10 && r.top == 20 && r.right == 50 && r.bottom == 80);
    r = norm_rect({-3, 7}, {4, -1});
    assert(r.left == -3 && r.top == -1 && r.right == 4 && r.bottom == 7);

    RECT s{100, 100, 300, 200};  // edge/corner hit-testing
    assert(edge_hit(s, {100, 100}, 6, 6) == (E_L | E_T));
    assert(edge_hit(s, {303, 197}, 6, 6) == (E_R | E_B));
    assert(edge_hit(s, {200, 95}, 6, 6) == E_T);
    assert(edge_hit(s, {200, 150}, 6, 6) == 0);
    assert(edge_hit(s, {50, 150}, 6, 6) == 0);
    assert(edge_hit(s, {78, 80}, 10, 24) == (E_L | E_T));  // far outside the corner still grabs it
    assert(edge_hit(s, {200, 77}, 10, 24) == E_T);
    assert(edge_hit(s, {200, 115}, 10, 24) == 0);         // 15px inside: free for move/draw
    assert(edge_hit(s, {200, 108}, 10, 24) == E_T);
    assert(edge_hit(s, {200, 70}, 10, 24) == 0);          // beyond the outer zone

    begin_size(s, E_L | E_T);  // drag top-left corner past bottom-right: rect flips, stays valid
    g_b = {400, 250};
    r = sel_rect();
    assert(r.left == 300 && r.top == 200 && r.right == 400 && r.bottom == 250);
    begin_size(s, E_R);  // side handle: only x follows the mouse
    if (g_moveX) g_b.x = 500;
    if (g_moveY) g_b.y = 999;
    r = sel_rect();
    assert(r.left == 100 && r.right == 500 && r.top == 100 && r.bottom == 200);

    for (double sc : {1.0, 1.5, 2.0}) {
        g_w = 2560, g_h = 1440, g_scale = sc;
        set_sel({800, 300, 1600, 800});  // room below: bar under the selection, centered on it
        layout();
        assert(g_bar.top > 800 && abs((g_bar.left + g_bar.right) / 2 - 1200) <= 1);
        for (int i = 0; i < N_ITEMS; i++) {
            RECT x, it = g_items[i];
            assert(IntersectRect(&x, &it, &g_bar) && EqualRect(&x, &it));
            if (i) assert(it.left >= g_items[i - 1].right);
            assert(hit({(it.left + it.right) / 2, (it.top + it.bottom) / 2}) == i);
        }
        set_sel({800, 600, 1600, 1440});  // touches bottom: bar above
        layout();
        assert(g_bar.bottom < 600);
        set_sel({0, 0, 2560, 1440});  // full screen: bar inside, on screen
        layout();
        assert(g_bar.top >= 0 && g_bar.bottom <= 1440);
        set_sel({0, 300, 50, 400});  // at the left edge: bar clamped on screen
        layout();
        assert(g_bar.left >= 0);
        g_mode = M_SIZE;  // hidden while dragging the selection
        assert(hit({(g_items[0].left + g_items[0].right) / 2, (g_items[0].top + g_items[0].bottom) / 2}) == -2);
    }
    puts("selftest ok");
    return 0;
}
#else
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // Security: never load DLLs (incl. delay-loaded d3d11/dxgi/gdiplus) from the exe folder or CWD.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    g_inst = inst;
    CreateMutexW(nullptr, FALSE, L"Local\\Screenshotter.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    // Physical pixels everywhere; otherwise captures are scaled/blurry and DXGI duplication can fail.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Zero CPU while idle, but a busy game can't delay our reaction to PrtSc.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

    // Start with Windows (rewritten each launch so a moved exe stays registered).
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    bool firstRun = RegGetValueW(HKEY_CURRENT_USER, runKey, L"Screenshotter", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS;
    wchar_t path[MAX_PATH + 2] = L"\"";
    DWORD n = GetModuleFileNameW(nullptr, path + 1, MAX_PATH);
    if (n && n < MAX_PATH) {
        lstrcatW(path, L"\"");
        RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"Screenshotter", REG_SZ, path, (lstrlenW(path) + 1) * sizeof(wchar_t));
    }
    // Windows 11 otherwise swallows PrtSc for "open screen capture" (even with Snipping Tool uninstalled),
    // and our hotkey registers fine but never fires. Takes effect immediately.
    DWORD off = 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard", L"PrintScreenKeyForSnippingEnabled", REG_DWORD,
                    &off, sizeof(off));

    g_icon = make_icon();
    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.hIcon = g_icon;
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"ScreenshotterMain";
    RegisterClassW(&wc);
    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = L"ScreenshotterOverlay";
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    RegisterClassW(&wc);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_msg = CreateWindowExW(0, L"ScreenshotterMain", L"Screenshotter", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);

    if (!RegisterHotKey(g_msg, HOTKEY_ID, MOD_NOREPEAT, VK_SNAPSHOT)) {
        MessageBoxW(nullptr,
                    L"Could not take over the Print Screen key - another program is using it.\n\n"
                    L"Close other screenshot tools (ShareX, Lightshot, Greenshot, OneDrive screenshots) and start Screenshotter again.",
                    L"Screenshotter", MB_ICONERROR);
        return 1;
    }
    tray(NIM_ADD, firstRun ? L"Press Print Screen to capture. Right-click this icon to exit." : nullptr);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);  // startup pages aren't needed while idle

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
#endif
