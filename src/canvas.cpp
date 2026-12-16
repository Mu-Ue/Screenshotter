#include "canvas.h"
#include <utility>
#include <vector>
#include "geometry.h"
#include "palette.h"

struct Stroke { COLORREF color; int blend, width; std::vector<POINT> pts; };

static int g_w, g_h;
static HDC g_cap;
static HBITMAP g_bmp;
static HGDIOBJ g_oldBmp;
static BYTE* g_capBits;  // g_bmp's pixels, for highlighter blending and dimming
static HPEN g_pen;       // one GDI pen per stroke, including the highlighter mask
static HDC g_penDC;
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

// ---------- pen: GDI lines straight into the image (and into the highlight-free base, if any) ----------
// Live drawing and undo/redo replay share these, so a redone stroke is pixel-identical.
static void pen_line(int x, int y) {
    LineTo(g_cap, x, y);
    if (g_base) LineTo(g_base, x, y);
}
static bool pen_begin(const Stroke& s) {
    g_pen = CreatePen(PS_SOLID, s.width, s.blend == B_COPY ? s.color : RGB(255, 255, 255));
    if (!g_pen) return false;
    g_penDC = s.blend == B_COPY ? g_cap : g_mask;
    g_oldPen = SelectObject(g_penDC, g_pen);
    if (!g_oldPen || (g_penDC == g_cap && g_base && !(g_baseOldPen = SelectObject(g_base, g_pen)))) {
        if (g_oldPen) SelectObject(g_penDC, g_oldPen);
        DeleteObject(g_pen);
        g_pen = nullptr;
        return false;
    }
    if (g_penDC == g_mask) return true;
    MoveToEx(g_cap, s.pts[0].x, s.pts[0].y, nullptr);
    if (g_base) {
        MoveToEx(g_base, s.pts[0].x, s.pts[0].y, nullptr);
    }
    pen_line(s.pts[0].x + 1, s.pts[0].y);  // a click leaves a dot
    return true;
}
static void pen_end() {
    SelectObject(g_penDC, g_oldPen);
    if (g_penDC == g_cap && g_base) SelectObject(g_base, g_baseOldPen);
    DeleteObject(g_pen);
    g_pen = nullptr;
}

// ---------- highlighter: GDI draws the shape into a 1bpp mask; covered pixels become mark(base) ----------
static bool hl_create() {  // false: out of memory, nothing allocated
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), g_w, -g_h, 1, 32, BI_RGB};
    g_baseBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&g_baseBits, nullptr, 0);
    struct { BITMAPINFOHEADER h; RGBQUAD pal[2]; } mi{};
    mi.h = {sizeof(BITMAPINFOHEADER), g_w, -g_h, 1, 1, BI_RGB};
    mi.pal[1] = {255, 255, 255, 0};
    g_maskStride = ((g_w + 31) / 32) * 4;
    g_maskBmp = CreateDIBSection(nullptr, (BITMAPINFO*)&mi, DIB_RGB_COLORS, (void**)&g_maskBits, nullptr, 0);  // zeroed = empty
    g_base = g_baseBmp ? CreateCompatibleDC(nullptr) : nullptr;
    g_mask = g_maskBmp ? CreateCompatibleDC(nullptr) : nullptr;
    g_baseOld = g_base ? SelectObject(g_base, g_baseBmp) : nullptr;
    g_maskOld = g_mask ? SelectObject(g_mask, g_maskBmp) : nullptr;
    if (!g_baseOld || !g_maskOld || !BitBlt(g_base, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY)) {
        if (g_base) DeleteDC(g_base);
        if (g_mask) DeleteDC(g_mask);
        g_base = g_mask = nullptr;
        if (g_baseBmp) DeleteObject(g_baseBmp);
        if (g_maskBmp) DeleteObject(g_maskBmp);
        g_baseBmp = g_maskBmp = nullptr, g_baseBits = g_maskBits = nullptr;
        return false;
    }
    return true;
}
static void mask_line(const Stroke& s, size_t from, size_t to) {  // segments from..to into the mask (from==to: dot)
    MoveToEx(g_mask, s.pts[from].x, s.pts[from].y, nullptr);
    if (from == to) LineTo(g_mask, s.pts[from].x + 1, s.pts[from].y);
    for (size_t i = from + 1; i <= to; i++) LineTo(g_mask, s.pts[i].x, s.pts[i].y);
}
static void mask_apply(const Stroke& s, RECT r) {  // masked pixels in r := mark(base, color); then clear the mask
    GdiFlush();  // GDI drawing must land in memory before we touch bits directly
    r.left = max(0L, r.left), r.top = max(0L, r.top), r.right = min((LONG)g_w, r.right), r.bottom = min((LONG)g_h, r.bottom);
    for (int y = r.top; y < r.bottom; y++) {
        BYTE* m = g_maskBits + (size_t)y * g_maskStride;
        const DWORD* base = (const DWORD*)(g_baseBits + (size_t)y * g_w * 4);
        DWORD* px = (DWORD*)(g_capBits + (size_t)y * g_w * 4);
        // Only this segment owns the mask. Skip empty bytes and clear covered ones as we go.
        for (int start = r.left & ~7; start < r.right; start += 8) {
            BYTE bits = m[start >> 3];
            if (!bits) continue;
            m[start >> 3] = 0;
            for (int x = start; x < min(start + 8, g_w); x++) {
                if (!(bits & (0x80 >> (x & 7)))) continue;
                px[x] = base[x];
                mark_pixel((BYTE*)&px[x], s.color);
            }
        }
    }
}
static void hl_begin(const Stroke& s) {  // g_base exists: canvas_stroke_begin made it
    mask_line(s, 0, 0);
    mask_apply(s, seg_box(s.pts[0], s.pts[0], s.width));
}
static void hl_add_last(const Stroke& s) {  // the newest segment of a live stroke
    size_t n = s.pts.size();
    mask_line(s, n - 2, n - 1);
    mask_apply(s, seg_box(s.pts[n - 2], s.pts[n - 1], s.width));
}

static bool draw_stroke(const Stroke& s) {  // replay a finished stroke (undo/redo)
    if (!pen_begin(s)) return false;
    if (s.blend != B_COPY) {
        mask_line(s, 0, 0);
        if (s.pts.size() > 1) mask_line(s, 0, s.pts.size() - 1);
        RECT box = seg_box(s.pts[0], s.pts[0], s.width);
        for (const POINT& p : s.pts) {
            RECT q = seg_box(p, p, s.width);
            UnionRect(&box, &box, &q);
        }
        mask_apply(s, box);
    } else {
        for (size_t i = 1; i < s.pts.size(); i++) pen_line(s.pts[i].x, s.pts[i].y);
    }
    pen_end();
    return true;
}

// ---------- public API ----------
bool canvas_open(HBITMAP bmp, int w, int h) {
    DIBSECTION ds{};
    if (g_cap || w <= 0 || h <= 0 || GetObjectW(bmp, sizeof(ds), &ds) != sizeof(ds) ||
        ds.dsBmih.biWidth != w || ds.dsBm.bmHeight != h || ds.dsBm.bmBitsPixel != 32 ||
        ds.dsBm.bmWidthBytes != 4LL * w || !ds.dsBm.bmBits) {
        if (bmp) DeleteObject(bmp);
        return false;
    }
    g_cap = CreateCompatibleDC(nullptr);
    g_oldBmp = g_cap ? SelectObject(g_cap, bmp) : nullptr;
    if (!g_oldBmp) {
        if (g_cap) DeleteDC(g_cap);
        g_cap = nullptr;
        DeleteObject(bmp);
        return false;
    }
    g_w = w, g_h = h, g_bmp = bmp;
    g_capBits = (BYTE*)ds.dsBm.bmBits;
    return true;
}

void canvas_close() {
    canvas_stroke_end();
    SelectObject(g_cap, g_oldBmp);
    DeleteObject(g_bmp);
    DeleteDC(g_cap);
    g_cap = nullptr, g_bmp = nullptr, g_capBits = nullptr;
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

// Each byte * 135/256 (~47% black overlay). Simple loop, auto-vectorized.
static void dim_rect(BYTE* dst, RECT r, int y0) {
    if (IsRectEmpty(&r)) return;
    for (int y = r.top; y < r.bottom; y++) {
        const BYTE* s = g_capBits + ((size_t)y * g_w + r.left) * 4;
        BYTE* d = dst + ((size_t)(y - y0) * g_w + r.left) * 4;
        for (int i = 0, n = (r.right - r.left) * 4; i < n; i++) d[i] = (BYTE)((s[i] * 135) >> 8);
    }
}

void canvas_dim_to(BYTE* dst, RECT r, int y0, RECT selection) {
    if (!dst || !g_capBits || y0 < 0) return;
    RECT bounds{0, y0, g_w, g_h}, cut;
    if (!IntersectRect(&r, &r, &bounds)) return;
    // The selection will be copied directly from the capture.
    bool overlaps = IntersectRect(&cut, &r, &selection) != FALSE;
    if (overlaps && EqualRect(&cut, &r)) return;
    GdiFlush();  // finish GDI writes before accessing either DIB
    if (!overlaps) return dim_rect(dst, r, y0);
    dim_rect(dst, {r.left, r.top, r.right, cut.top}, y0);
    dim_rect(dst, {r.left, cut.top, cut.left, cut.bottom}, y0);
    dim_rect(dst, {cut.right, cut.top, r.right, cut.bottom}, y0);
    dim_rect(dst, {r.left, cut.bottom, r.right, r.bottom}, y0);
}

RECT canvas_stroke_begin(COLORREF color, int blend, int width, POINT p) {
    if (!g_cap || g_pen || width <= 0) return {};
    // Out of memory (full-size buffers on big monitors): refuse the stroke. Without the undo copy, undo would
    // blit a 1x1 default bitmap over the image; without the base, the highlighter would read null.
    if (!g_orig) {  // first stroke: keep the untouched image for undo
        g_origBmp = CreateCompatibleBitmap(g_cap, g_w, g_h);
        if (!g_origBmp) return {};
        g_orig = CreateCompatibleDC(g_cap);
        g_origOld = g_orig ? SelectObject(g_orig, g_origBmp) : nullptr;
        if (!g_origOld || !BitBlt(g_orig, 0, 0, g_w, g_h, g_cap, 0, 0, SRCCOPY)) {
            if (g_orig) DeleteDC(g_orig);
            DeleteObject(g_origBmp);
            g_orig = nullptr;
            return {};
        }
    }
    if (blend != B_COPY && !g_base && !hl_create()) return {};
    Stroke stroke{color, blend, width, {p}};
    if (!pen_begin(stroke)) return {};
    g_strokes.resize(g_done);  // a new stroke drops the redo history
    g_strokes.push_back(std::move(stroke));
    g_done++;
    if (blend != B_COPY) hl_begin(g_strokes.back());
    g_last = p;
    return seg_box(p, p, width);
}

RECT canvas_stroke_add(POINT p) {
    if (!g_pen || (p.x == g_last.x && p.y == g_last.y)) return {};
    Stroke& s = g_strokes.back();
    s.pts.push_back(p);
    if (s.blend == B_COPY) pen_line(p.x, p.y);
    else hl_add_last(s);
    RECT r = seg_box(g_last, p, s.width);
    g_last = p;
    return r;
}

void canvas_stroke_end() {
    if (g_pen) pen_end();
}

bool canvas_can_undo() { return g_done > 0; }
bool canvas_can_redo() { return g_done < g_strokes.size(); }

bool canvas_undo() {
    if (g_pen || !g_done || !g_orig) return false;
    g_done--;
    BitBlt(g_cap, 0, 0, g_w, g_h, g_orig, 0, 0, SRCCOPY);
    if (g_base) BitBlt(g_base, 0, 0, g_w, g_h, g_orig, 0, 0, SRCCOPY);  // replay rebuilds both
    for (size_t i = 0; i < g_done; i++) {
        if (!draw_stroke(g_strokes[i])) {
            g_done = i;  // leave failed and subsequent strokes available for redo
            break;
        }
    }
    return true;
}

bool canvas_redo() {
    if (g_pen || g_done == g_strokes.size() || !draw_stroke(g_strokes[g_done])) return false;
    g_done++;
    return true;
}
