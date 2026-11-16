#pragma once
// Pure rectangle math for selections and strokes (no state, no Win32 calls beyond RECT helpers).
#include <windows.h>

enum { E_L = 1, E_T = 2, E_R = 4, E_B = 8 };  // edge mask

// Drag from a to b in any direction -> normalized rect.
inline RECT norm_rect(POINT a, POINT b) {
    return {min(a.x, b.x), min(a.y, b.y), max(a.x, b.x), max(a.y, b.y)};
}

// Which edges of s grab p (E_* mask, 0 = none). The zone reaches `out` px outside the edge and `in` px inside.
inline int edge_hit(RECT s, POINT p, int in, int out) {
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

// Everything a pen segment from a to b of the given width can touch.
inline RECT seg_box(POINT a, POINT b, int width) {
    RECT r = norm_rect(a, b);
    InflateRect(&r, width / 2 + 2, width / 2 + 2);
    return r;
}

// Resizing s by the edges in mask e: anchor = opposite corner, moving = grabbed point; only the grabbed axes move.
struct Resize { POINT anchor, moving; bool moveX, moveY; };
inline Resize begin_resize(RECT s, int e) {
    Resize r;
    r.anchor = {(e & E_L) ? s.right : s.left, (e & E_T) ? s.bottom : s.top};
    r.moving = {(e & E_L) ? s.left : s.right, (e & E_T) ? s.top : s.bottom};
    r.moveX = (e & (E_L | E_R)) != 0;
    r.moveY = (e & (E_T | E_B)) != 0;
    return r;
}
