#include "toolbar.h"
#include "palette.h"

void toolbar_layout(Toolbar& t, RECT s, int sw, int sh) {
    int btn = S(36), gap = S(4), pad = S(6), sep = S(13), w = pad * 2;
    for (int i = 0; i < N_ITEMS; i++) w += btn + (i == N_ITEMS - 1 ? 0 : kItems[i].sepAfter ? sep : gap);
    int h = btn + pad * 2, m = S(12), e = S(8);
    int x = max(e, min(sw - w - e, (s.left + s.right) / 2 - w / 2));
    int y = s.bottom + m;
    if (y + h > sh - e) y = s.top - m - h;
    if (y < e) y = max(e, min(sh - h - e, (int)s.bottom - m - h));
    t.bar = {x, y, x + w, y + h};
    x += pad;
    for (int i = 0; i < N_ITEMS; i++) {
        t.items[i] = {x, y + pad, x + btn, y + pad + btn};
        x += btn + (kItems[i].sepAfter ? sep : gap);
    }
}

int toolbar_hit(const Toolbar& t, POINT p) {
    if (!PtInRect(&t.bar, p)) return -2;
    for (int i = 0; i < N_ITEMS; i++)
        if (PtInRect(&t.items[i], p)) return i;
    return -1;
}

RECT toolbar_tip_rect(const Toolbar& t, int i, RECT sel, int sh) {
    int cx = (t.items[i].left + t.items[i].right) / 2, w = S(260), h = S(30);
    cx = max(t.bar.left + w / 2, min(t.bar.right - w / 2, cx));
    // On the side of the bar away from the selection, so it never covers the edge or its handles.
    bool below = t.bar.top >= sel.bottom;
    int y = below ? t.bar.bottom + S(8) : t.bar.top - S(8) - h;
    if (y < 0 || y + h > sh) y = below ? t.bar.top - S(8) - h : t.bar.bottom + S(8);
    return {cx - w / 2, y, cx + w / 2, y + h};
}

bool toolbar_disabled(int i, const ToolbarState& st) {
    return (kItems[i].action == A_UNDO && !st.canUndo) || (kItems[i].action == A_REDO && !st.canRedo);
}

void toolbar_draw(gp::Graphics& g, HDC dc, const Toolbar& t, const ToolbarState& st) {
    gp::Pen border(gp::Color(255, 64, 64, 72), 1.f);
    fill_round(g, t.bar, (t.bar.bottom - t.bar.top) / 2.f, gp::Color(245, 30, 30, 34), &border);
    const gp::Color hoverBg(40, 255, 255, 255), accent(255, 0, 103, 192);
    const int radius = S(8), separator = S(13) / 2;
    const float d = (float)S(18), D = (float)S(28);
    for (int i = 0; i < N_ITEMS; i++) {
        const Item& it = kItems[i];
        RECT r = t.items[i];
        bool active = it.color >= 0 ? it.color == st.color : it.action == A_NONE && it.tool == st.tool;
        bool hover = i == st.hover, disabled = toolbar_disabled(i, st);
        if (it.color >= 0) {
            if (hover && !active) fill_round(g, r, (float)radius, hoverBg);
            float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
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
            if (active) fill_round(g, r, (float)radius, accent);
            else if (hover && !disabled) fill_round(g, r, (float)radius, hoverBg);
        }
        if (it.sepAfter) {
            float x = (float)(r.right + separator);
            gp::Pen sp(gp::Color(50, 255, 255, 255), 1.f);
            g.DrawLine(&sp, x, (float)(r.top + radius), x, (float)(r.bottom - radius));
        }
    }
    g.Flush(gp::FlushIntentionSync);
    for (int i = 0; i < N_ITEMS; i++) {  // icon glyphs on top, with GDI ClearType
        if (!kItems[i].glyph) continue;
        COLORREF fg = toolbar_disabled(i, st) ? RGB(90, 90, 96) : RGB(240, 240, 245);  // UI icons stay neutral
        draw_text(dc, &kItems[i].glyph, 1, ui_icon_font(), t.items[i], fg);
    }
}
