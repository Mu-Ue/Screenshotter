// Self-test for the pure logic: rect math, edge grabbing, resizing, toolbar layout and hit-testing.
// Run with: build.bat test
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "geometry.h"
#include "palette.h"
#include "save.h"
#include "toolbar.h"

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
    }
    ToolbarState st{T_PEN, 0, -1, false, true};
    for (int i = 0; i < N_ITEMS; i++) {
        if (kItems[i].action == A_UNDO) assert(toolbar_disabled(i, st));
        if (kItems[i].action == A_REDO) assert(!toolbar_disabled(i, st));
    }
    puts("selftest ok");
    return 0;
}
