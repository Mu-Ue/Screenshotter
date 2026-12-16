// Self-test for the pure logic: rect math, edge grabbing, resizing, toolbar layout and hit-testing.
// Run with: build.bat test
#ifdef NDEBUG
#error Self-tests require assertions
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "canvas.h"
#include "capture.h"
#include "geometry.h"
#include "palette.h"
#include "save.h"
#include "toolbar.h"

static void test_save() {
    wchar_t path[MAX_PATH], dir[MAX_PATH];
    DWORD len = GetTempPathW(MAX_PATH, dir);
    assert(len && len < MAX_PATH - 14 && GetTempFileNameW(dir, L"sct", 0, path));
    ULONG_PTR token;
    gp::GdiplusStartupInput input;
    assert(gp::GdiplusStartup(&token, &input, nullptr) == gp::Ok);
    DWORD pixels[4]{};
    HBITMAP bmp = CreateBitmap(2, 2, 1, 32, pixels);
    assert(bmp && !save_png(bmp, L"relative.png", false));
    assert(!save_png(bmp, L"\\\\.\\NUL", false));
    assert(!save_png(bmp, L"C:\\image.png:stream", false));
    assert(!save_png(bmp, path, false));
    assert(save_png(bmp, path, true));
    {
        gp::Bitmap decoded(path);
        assert(decoded.GetLastStatus() == gp::Ok && decoded.GetWidth() == 2 && decoded.GetHeight() == 2);
    }
    assert(DeleteFileW(path));
    assert(!save_png(bmp, path, true));
    assert(save_png(bmp, path, false));
    assert(DeleteFileW(path));
    DeleteObject(bmp);
    gp::GdiplusShutdown(token);
}

void test_clipboard();

int main() {
    test_clipboard();
    test_save();
    assert(!capture({0, 0, 0, 1}));
    assert(!capture({8, 8, 1, 1}));
    assert(!capture({LONG_MIN, 0, LONG_MAX, 1}));
    assert(!capture({0, LONG_MIN, 1, LONG_MAX}));
    assert(!capture({0, 0, 32768, 32768}));  // 4 GiB at 32 bits per pixel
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

    Resize z = begin_resize(s, E_L | E_T);  // drag top-left corner past bottom-right: rect flips, stays valid
    r = norm_rect(z.anchor, {400, 250});
    assert(r.left == 300 && r.top == 200 && r.right == 400 && r.bottom == 250);
    z = begin_resize(s, E_R);  // side handle: only x follows the mouse
    assert(z.moveX && !z.moveY);
    r = norm_rect(z.anchor, {500, z.moving.y});
    assert(r.left == 100 && r.right == 500 && r.top == 100 && r.bottom == 200);

    assert(seg_box({10, 10}, {20, 30}, 4).left == 6);

    // Highlighter: visible on white AND on black, dark text under it stays dark (readable).
    BYTE white[4] = {255, 255, 255, 255}, black[4] = {0, 0, 0, 255}, text[4] = {20, 20, 20, 255};
    mark_pixel(white, kHl[1]);  // yellow on white: real marker yellow
    assert(white[2] == 255 && white[1] == 225 && white[0] == 0);
    mark_pixel(black, kHl[1]);  // yellow on black: clearly visible wash, not still black
    assert(black[2] >= 120 && black[1] >= 100 && black[0] < 10);
    mark_pixel(text, kHl[3]);  // blue over dark text: still dark enough to read on the light marker
    assert((text[2] * 77 + text[1] * 150 + text[0] * 29) >> 8 < 110);
    BYTE red[4] = {0, 0, 0, 255};
    mark_pixel(red, kHl[0]);  // red on black: reads as red
    assert(red[2] > 120 && red[1] < 40);

    // Save name suffix: next after a contiguous run, no cap, few lookups.
    int probes = 0;
    assert(free_suffix([&](unsigned long long n) { return probes++, n <= 100000; }) == 100001 && probes < 40);
    assert(free_suffix([](unsigned long long) { return false; }) == 2);
    assert(free_suffix([](unsigned long long n) { return n <= 2; }) == 3);
    unsigned long long g = free_suffix([](unsigned long long n) { return n <= 10 || (n >= 50 && n <= 60); });
    assert(g == 11 || g == 61);  // with gaps: any free number
    assert(free_suffix([](unsigned long long) { return true; }) == 1ull << 63);  // everything taken: terminates

    Toolbar tb;
    const double scales[] = {1.0, 1.5, 2.0};
    for (double sc : scales) {
        ui_set_scale(sc);
        toolbar_layout(tb, {800, 300, 1600, 800}, 2560, 1440);  // room below: under the selection, centered
        assert(tb.bar.top > 800 && abs((tb.bar.left + tb.bar.right) / 2 - 1200) <= 1);
        for (int i = 0; i < N_ITEMS; i++) {
            RECT x, it = tb.items[i];
            assert(IntersectRect(&x, &it, &tb.bar) && EqualRect(&x, &it));
            if (i) assert(it.left >= tb.items[i - 1].right);
            assert(toolbar_hit(tb, {(it.left + it.right) / 2, (it.top + it.bottom) / 2}) == i);
        }
        assert(toolbar_hit(tb, {tb.bar.left - 1, tb.bar.top}) == -2);
        RECT tip = toolbar_tip_rect(tb, 0, {800, 300, 1600, 800}, 1440);
        assert(tip.top >= tb.bar.bottom);  // tooltip on the side away from the selection
        toolbar_layout(tb, {800, 600, 1600, 1440}, 2560, 1440);  // touches bottom: bar above
        assert(tb.bar.bottom < 600);
        toolbar_layout(tb, {0, 0, 2560, 1440}, 2560, 1440);  // full screen: bar inside, on screen
        assert(tb.bar.top >= 0 && tb.bar.bottom <= 1440);
        toolbar_layout(tb, {0, 300, 50, 400}, 2560, 1440);  // at the left edge: clamped on screen
        assert(tb.bar.left >= 0);
        assert(toolbar_tip_rect(tb, 0, {0, 300, 50, 400}, 1440).left >= 0);
        toolbar_layout(tb, {2510, 300, 2560, 400}, 2560, 1440);
        assert(toolbar_tip_rect(tb, N_ITEMS - 1, {2510, 300, 2560, 400}, 1440).right <= 2560);
    }
    ToolbarState st{T_PEN, 0, -1, false, true};
    for (int i = 0; i < N_ITEMS; i++) {
        if (kItems[i].action == A_UNDO) assert(toolbar_disabled(i, st));
        if (kItems[i].action == A_REDO) assert(!toolbar_disabled(i, st));
    }
    // Canvas: undo restores the capture exactly, redo replays pixel-identically, highlights never stack.
    {
        const int W = 65, H = 48;  // 1bpp mask needs partial bytes and stride padding
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB};
        void* bits;
        HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        assert(b);
        DWORD* px = (DWORD*)bits;
        for (int i = 0; i < W * H; i++) px[i] = 0x00F0F0F0 ^ ((i * 2654435761u) & 0x3F3F3F);  // light, varied
        const std::vector<DWORD> orig(px, px + W * H);
        auto snap = [&] {
            GdiFlush();
            return std::vector<DWORD>(px, px + W * H);
        };
        assert(canvas_open(b, W, H));  // owns b; px stays valid until canvas_close
        void* otherBits;
        HBITMAP other = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &otherBits, nullptr, 0);
        assert(other && !canvas_open(other, W, H));
        RECT ignored = canvas_stroke_add({10, 10});
        assert(IsRectEmpty(&ignored) && !canvas_can_undo());
        RECT d = canvas_stroke_begin(kPen[0], B_COPY, 4, {5, 5});
        assert(!IsRectEmpty(&d));
        ignored = canvas_stroke_begin(kHl[0], B_MARK, 6, {6, 6});
        assert(IsRectEmpty(&ignored) && !canvas_undo());
        canvas_stroke_add({40, 30});
        RECT duplicate = canvas_stroke_add({40, 30});
        assert(IsRectEmpty(&duplicate));
        canvas_stroke_end();
        const auto penOnly = snap();
        assert(penOnly != orig);
        canvas_stroke_begin(kHl[1], B_MARK, 10, {5, 30});
        canvas_stroke_add({50, 10});
        canvas_stroke_end();
        const std::vector<DWORD> drawn = snap();
        assert(drawn != penOnly);
        assert(drawn[30 * W + 5] != penOnly[30 * W + 5]);
        assert(drawn[0] == orig[0]);
        canvas_stroke_begin(kHl[1], B_MARK, 10, {5, 30});  // the same highlight again: no darker overlap
        canvas_stroke_add({50, 10});
        canvas_stroke_end();
        assert(snap() == drawn);
        assert(canvas_undo() && snap() == drawn);
        assert(canvas_undo() && snap() == penOnly);
        assert(canvas_undo() && snap() == orig && !canvas_can_undo() && !canvas_undo());
        assert(canvas_redo() && canvas_redo() && snap() == drawn && canvas_can_redo());
        ignored = canvas_stroke_add({22, 22});
        assert(IsRectEmpty(&ignored) && snap() == drawn);
        canvas_stroke_begin(kHl[3], B_MARK, 6, {W - 1, H - 1});
        canvas_stroke_add({0, 0});
        canvas_stroke_add({W - 1, 0});
        canvas_stroke_end();
        const auto edges = snap();
        assert(edges.back() != drawn.back() && edges.front() != drawn.front());
        assert(!canvas_can_redo() && canvas_undo() && snap() == drawn);
        assert(canvas_redo() && snap() == edges);
        static BYTE dim[W * H * 4];  // dimming: every byte * 135 / 256
        canvas_dim_to(dim, {0, -1, W, H}, -1, {});
        assert(dim[0] == 0);
        canvas_dim_to(dim, {0, 0, W, H}, 0, {});
        const BYTE* src = (const BYTE*)px;
        for (int i = 0; i < W * H * 4; i++) assert(dim[i] == (BYTE)((src[i] * 135) >> 8));
        // Band-relative coordinates, clipped edges and selection pixels that must stay untouched.
        for (RECT cut : {RECT{4, 10, 22, 18}, RECT{0, 0, W, H}, RECT{-5, 12, 8, H}}) {
            memset(dim, 0xFE, sizeof(dim));
            canvas_dim_to(dim, {-2, 8, W - 1, 21}, 8, cut);
            for (int i = 0; i < W * H * 4; i++) {
                POINT pt{(i / 4) % W, 8 + i / (4 * W)};
                bool changed = pt.x < W - 1 && pt.y < 21 && !PtInRect(&cut, pt);
                assert(dim[i] == (changed ? (src[8 * W * 4 + i] * 135) >> 8 : 0xFE));
            }
        }
        canvas_close();
        assert(!canvas_open(nullptr, W, H));
        b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        assert(b && !canvas_open(b, W + 1, H));
    }
    puts("selftest ok");
    return 0;
}
