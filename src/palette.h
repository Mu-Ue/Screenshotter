#pragma once
// The 6 annotation colors, shared by pen and highlighter, and the highlighter's blend.
#include <windows.h>

enum { N_COLORS = 6 };
enum { B_COPY, B_MARK };  // stroke blend: opaque pen, highlighter

inline const COLORREF kPen[N_COLORS] = {RGB(255, 59, 48), RGB(255, 204, 0), RGB(52, 199, 89),
                                        RGB(10, 132, 255), RGB(255, 255, 255), RGB(24, 24, 24)};
// Highlighter marker colors: saturated, like real markers (light tints were too faint).
inline const COLORREF kHl[N_COLORS] = {RGB(255, 70, 70), RGB(255, 225, 0), RGB(60, 225, 90),
                                       RGB(50, 150, 255), RGB(255, 255, 255), RGB(40, 40, 40)};

// Highlighter blend of one BGRA pixel with marker color c. Light pixels get a real-marker multiply (dark text
// stays crisp and readable); dark pixels, where multiplying does nothing, get a 50% color wash instead.
// Mid-tones mix the two by brightness, so there's no visible seam.
inline void mark_pixel(BYTE* p, COLORREF c) {
    int t[3] = {GetBValue(c), GetGValue(c), GetRValue(c)};
    int w = (p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8;  // luminance 0..255: 255 = pure multiply
    for (int i = 0; i < 3; i++) {
        int mul = p[i] * t[i] / 255;
        int wash = (p[i] + t[i] + 1) / 2;
        p[i] = (BYTE)((mul * w + wash * (255 - w) + 127) / 255);
    }
}
