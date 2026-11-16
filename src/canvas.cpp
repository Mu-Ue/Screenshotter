#include "canvas.h"
#include <vector>
#include "geometry.h"
#include "palette.h"

struct Stroke { COLORREF color; int blend, width; std::vector<POINT> pts; };

static int g_w, g_h;
static HDC g_cap;
static HBITMAP g_bmp;
static HGDIOBJ g_oldBmp;
static BYTE* g_capBits;  // g_bmp's pixels, for highlighter blending
// Pre-dimmed copy: painting the dim becomes a plain BitBlt instead of a per-frame full-screen AlphaBlend.
static HDC g_dim;
static HBITMAP g_dimBmp;
static HGDIOBJ g_dimOld;
static BYTE* g_dimBits;
static HPEN g_pen;       // non-null while a pen (not highlighter) stroke is in progress
static HGDIOBJ g_oldPen;
static POINT g_last;

// Undo/redo: strokes [0, g_done) are applied to g_cap; the rest can be redone.
// g_orig is the untouched capture, made on the first stroke so selection-only use costs no extra RAM.
static std::vector<Stroke> g_strokes;
static size_t g_done;
static HDC g_orig;
static HBITMAP g_origBmp;
static HGDIOBJ g_origOld;

// Highlighter (both made on the first highlighter stroke):
// g_base = the image WITHOUT highlights (pen strokes go into it too). A highlighted pixel is always
// mark(base, color), so highlights never stack: overlaps look like one highlight, the later color wins.
// g_mask = 1bpp scratch: GDI draws the newest highlighter segment's shape into it.
static HDC g_base;
static HBITMAP g_baseBmp;
static HGDIOBJ g_baseOld, g_baseOldPen;
static BYTE* g_baseBits;
static HDC g_mask;
static HBITMAP g_maskBmp;
static HGDIOBJ g_maskOld;
static BYTE* g_maskBits;
static int g_maskStride;

// Recompute the dimmed copy for r: each byte * 135/256 (~47% black overlay). Simple loop, auto-vectorized.
static void dim_rect(RECT r) {
    GdiFlush();  // pending GDI drawing (pen strokes) must be in memory first
    r.left = max(0L, r.left), r.top = max(0L, r.top), r.right = min((LONG)g_w, r.right), r.bottom = min((LONG)g_h, r.bottom);
    if (r.right <= r.left) return;
    for (int y = r.top; y < r.bottom; y++) {
        const BYTE* s = g_capBits + ((size_t)y * g_w + r.left) * 4;
        BYTE* d = g_dimBits + ((size_t)y * g_w + r.left) * 4;
        for (int i = 0, n = (r.right - r.left) * 4; i < n; i++) d[i] = (BYTE)((s[i] * 135) >> 8);
    }
}

// ---------- pen: GDI lines straight into the image (and into the highlight-free base, if any) ----------
// Live drawing and undo/redo replay share these, so a redone stroke is pixel-identical.
static void pen_line(int x, int y) {
    LineTo(g_cap, x, y);
    if (g_base) LineTo(g_base, x, y);
}
static void pen_begin(const Stroke& s) {
    g_pen = CreatePen(PS_SOLID, s.width, s.color);  // a pen may be selected into several DCs at once
    g_oldPen = SelectObject(g_cap, g_pen);
    MoveToEx(g_cap, s.pts[0].x, s.pts[0].y, nullptr);
    if (g_base) {
        g_baseOldPen = SelectObject(g_base, g_pen);
        MoveToEx(g_base, s.pts[0].x, s.pts[0].y, nullptr);
    }
    pen_line(s.pts[0].x + 1, s.pts[0].y);  // a click leaves a dot
}
static void pen_end() {
    SelectObject(g_cap, g_oldPen);
    if (g_base) SelectObject(g_base, g_baseOldPen);
    DeleteObject(g_pen);
    g_pen = nullptr;
}

// ---------- highlighter: GDI draws the shape into a 1bpp mask; covered pixels become mark(base) ----------
static void hl_create() {
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), g_w, -g_h, 1, 32, BI_RGB};
    g_baseBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&g_baseBits, nullptr, 0);
    g_base = CreateCompatibleDC(nullptr);
    g_baseOld = SelectObject(g_base, g_baseBmp);
    BitBlt(g_base, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY);  // no highlights exist yet: base = current image
    struct { BITMAPINFOHEADER h; RGBQUAD pal[2]; } mi{};
    mi.h = {sizeof(BITMAPINFOHEADER), g_w, -g_h, 1, 1, BI_RGB};
    mi.pal[1] = {255, 255, 255, 0};
    g_maskStride = ((g_w + 31) / 32) * 4;
    g_maskBmp = CreateDIBSection(nullptr, (BITMAPINFO*)&mi, DIB_RGB_COLORS, (void**)&g_maskBits, nullptr, 0);  // zeroed = empty
    g_mask = CreateCompatibleDC(nullptr);
    g_maskOld = SelectObject(g_mask, g_maskBmp);
}
static void mask_line(const Stroke& s, size_t from, size_t to) {  // segments from..to into the mask (from==to: dot)
    HPEN pen = CreatePen(PS_SOLID, s.width, RGB(255, 255, 255));
    HGDIOBJ o = SelectObject(g_mask, pen);
    MoveToEx(g_mask, s.pts[from].x, s.pts[from].y, nullptr);
    if (from == to) LineTo(g_mask, s.pts[from].x + 1, s.pts[from].y);
    for (size_t i = from + 1; i <= to; i++) LineTo(g_mask, s.pts[i].x, s.pts[i].y);
    SelectObject(g_mask, o);
    DeleteObject(pen);
}
static void mask_apply(const Stroke& s, RECT r) {  // masked pixels in r := mark(base, color); then clear the mask
    GdiFlush();  // GDI drawing must land in memory before we touch bits directly
    r.left = max(0L, r.left), r.top = max(0L, r.top), r.right = min((LONG)g_w, r.right), r.bottom = min((LONG)g_h, r.bottom);
    for (int y = r.top; y < r.bottom; y++) {
        const BYTE* m = g_maskBits + (size_t)y * g_maskStride;
        const DWORD* base = (const DWORD*)(g_baseBits + (size_t)y * g_w * 4);
        DWORD* px = (DWORD*)(g_capBits + (size_t)y * g_w * 4);
        for (int x = r.left; x < r.right; x++) {
            if (!(m[x >> 3] & (0x80 >> (x & 7)))) continue;
            px[x] = base[x];  // from the highlight-free image: idempotent, so nothing ever stacks
            mark_pixel((BYTE*)&px[x], s.color);
        }
    }
    PatBlt(g_mask, r.left, r.top, r.right - r.left, r.bottom - r.top, BLACKNESS);
}
static void hl_begin(const Stroke& s) {
    if (!g_base) hl_create();
    mask_line(s, 0, 0);
    mask_apply(s, seg_box(s.pts[0], s.pts[0], s.width));
}
static void hl_add_last(const Stroke& s) {  // the newest segment of a live stroke
    size_t n = s.pts.size();
    mask_line(s, n - 2, n - 1);
    mask_apply(s, seg_box(s.pts[n - 2], s.pts[n - 1], s.width));
}

static void draw_stroke(const Stroke& s) {  // replay a finished stroke (undo/redo)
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
    for (size_t i = 1; i < s.pts.size(); i++) pen_line(s.pts[i].x, s.pts[i].y);
    pen_end();
}

// ---------- public API ----------
void canvas_open(HBITMAP bmp, int w, int h) {
    g_w = w, g_h = h, g_bmp = bmp;
    g_cap = CreateCompatibleDC(nullptr);
    g_oldBmp = SelectObject(g_cap, g_bmp);
    DIBSECTION ds;
    GetObjectW(g_bmp, sizeof(ds), &ds);
    g_capBits = (BYTE*)ds.dsBm.bmBits;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    g_dimBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&g_dimBits, nullptr, 0);
    g_dim = CreateCompatibleDC(nullptr);
    g_dimOld = SelectObject(g_dim, g_dimBmp);
    if (g_dimBits) dim_rect({0, 0, w, h});
}

void canvas_close() {
    canvas_stroke_end();
    SelectObject(g_cap, g_oldBmp);
    DeleteObject(g_bmp);
    DeleteDC(g_cap);
    g_cap = nullptr, g_bmp = nullptr, g_capBits = nullptr;
    SelectObject(g_dim, g_dimOld);
    DeleteObject(g_dimBmp);
    DeleteDC(g_dim);
    g_dim = nullptr, g_dimBmp = nullptr, g_dimBits = nullptr;
    if (g_orig) {
        SelectObject(g_orig, g_origOld);
        DeleteObject(g_origBmp);
        DeleteDC(g_orig);
        g_orig = nullptr;
    }
    if (g_base) {
        SelectObject(g_base, g_baseOld);
        DeleteObject(g_baseBmp);
        DeleteDC(g_base);
        SelectObject(g_mask, g_maskOld);
        DeleteObject(g_maskBmp);
        DeleteDC(g_mask);
        g_base = nullptr, g_baseBits = nullptr, g_mask = nullptr, g_maskBits = nullptr;
    }
    std::vector<Stroke>().swap(g_strokes);  // actually release the memory, not just clear
    g_done = 0;
}

HDC canvas_dc() { return g_cap; }
HDC canvas_dim_dc() { return g_dim; }

RECT canvas_stroke_begin(COLORREF color, int blend, int width, POINT p) {
    if (!g_orig) {  // first stroke: keep the untouched image for undo
        g_orig = CreateCompatibleDC(g_cap);
        g_origBmp = CreateCompatibleBitmap(g_cap, g_w, g_h);
        g_origOld = SelectObject(g_orig, g_origBmp);
        BitBlt(g_orig, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY);
    }
    g_strokes.resize(g_done);  // a new stroke drops the redo history
    g_strokes.push_back({color, blend, width, {p}});
    g_done++;
    if (blend == B_COPY) pen_begin(g_strokes.back());
    else hl_begin(g_strokes.back());
    g_last = p;
    RECT r = seg_box(p, p, width);
    if (g_dimBits) dim_rect(r);
    return r;
}

RECT canvas_stroke_add(POINT p) {
    Stroke& s = g_strokes.back();
    s.pts.push_back(p);
    if (g_pen) pen_line(p.x, p.y);
    else hl_add_last(s);
    RECT r = seg_box(g_last, p, s.width);
    g_last = p;
    if (g_dimBits) dim_rect(r);
    return r;
}

void canvas_stroke_end() {
    if (g_pen) pen_end();  // highlighter strokes don't hold a pen
}

bool canvas_can_undo() { return g_done > 0; }
bool canvas_can_redo() { return g_done < g_strokes.size(); }

bool canvas_undo() {
    if (!g_done || !g_orig) return false;
    g_done--;
    BitBlt(g_cap, 0, 0, g_w, g_h, g_orig, 0, 0, SRCCOPY);
    if (g_base) BitBlt(g_base, 0, 0, g_w, g_h, g_orig, 0, 0, SRCCOPY);  // replay rebuilds both
    for (size_t i = 0; i < g_done; i++) draw_stroke(g_strokes[i]);
    if (g_dimBits) dim_rect({0, 0, g_w, g_h});
    return true;
}

bool canvas_redo() {
    if (g_done == g_strokes.size()) return false;
    draw_stroke(g_strokes[g_done++]);
    if (g_dimBits) dim_rect({0, 0, g_w, g_h});
    return true;
}
