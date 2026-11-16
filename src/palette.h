#pragma once
// The 6 annotation colors, shared by pen and highlighter.
#include <windows.h>

enum { N_COLORS = 6 };
enum { B_COPY, B_MUL, B_SCREEN };  // stroke blend: opaque pen, multiply, screen

inline const COLORREF kPen[N_COLORS] = {RGB(255, 59, 48), RGB(255, 204, 0), RGB(52, 199, 89),
                                        RGB(10, 132, 255), RGB(255, 255, 255), RGB(24, 24, 24)};
// Highlighter per color: multiply with a tint (like a real marker: text underneath stays readable).
// White can't tint by multiplying, so it uses a screen blend (lightens). Black multiplies dark (redacts).
inline const COLORREF kHl[N_COLORS] = {RGB(255, 140, 130), RGB(255, 235, 40), RGB(140, 235, 140),
                                       RGB(140, 195, 255), RGB(170, 170, 170), RGB(60, 60, 60)};
inline const int kHlBlend[N_COLORS] = {B_MUL, B_MUL, B_MUL, B_MUL, B_SCREEN, B_MUL};
