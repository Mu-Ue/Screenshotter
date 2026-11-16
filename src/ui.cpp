#include "ui.h"

static double g_scale = 1;
static ULONG_PTR g_gdipToken;
static HFONT g_iconFont, g_textFont;  // GDI + ClearType: crisper than GDI+ grayscale text

int S(int v) { return (int)(v * g_scale + 0.5); }
void ui_set_scale(double s) { g_scale = s; }

void ui_open(HWND w) {
    if (!g_gdipToken) {  // GDI+ (delay-loaded) only once a screenshot is actually taken
        gp::GdiplusStartupInput in;
        gp::GdiplusStartup(&g_gdipToken, &in, nullptr);
    }
    g_scale = GetDpiForWindow(w) / 96.0;
    // GDI silently substitutes missing fonts, so ask GDI+ whether the Windows 11 icon font exists.
    gp::FontFamily icons(L"Segoe Fluent Icons");  // same code points as Segoe MDL2 Assets (Windows 10)
    const wchar_t* iconFace = icons.GetLastStatus() == gp::Ok ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    g_iconFont = CreateFontW(-S(16), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, iconFace);
    g_textFont = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

void ui_close() {
    if (g_iconFont) DeleteObject(g_iconFont);
    if (g_textFont) DeleteObject(g_textFont);
    g_iconFont = g_textFont = nullptr;
}

void ui_shutdown() {
    ui_close();
    if (g_gdipToken) gp::GdiplusShutdown(g_gdipToken);
    g_gdipToken = 0;
}

HFONT ui_icon_font() { return g_iconFont; }
HFONT ui_text_font() { return g_textFont; }

gp::RectF rf(RECT r) {
    return gp::RectF((float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
}
gp::Color gc(COLORREF c, BYTE a) { return gp::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

void fill_round(gp::Graphics& g, RECT r, float rad, gp::Color c, const gp::Pen* border) {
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

void draw_text(HDC dc, const wchar_t* s, int len, HFONT f, RECT r, COLORREF c) {
    HGDIOBJ o = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s, len, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, o);
}

void draw_badge(gp::Graphics& g, HDC dc, const wchar_t* s, int x, int y, int h, bool centerX) {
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
