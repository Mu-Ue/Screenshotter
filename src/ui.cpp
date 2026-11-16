#include "ui.h"

static double g_scale = 1;
static ULONG_PTR g_gdipToken;
static HFONT g_iconFont, g_textFont;  // GDI + ClearType: crisper than GDI+ grayscale text

int S(int v) { return (int)(v * g_scale + 0.5); }
void ui_set_scale(double s) { g_scale = s; }

static int CALLBACK font_found(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *(bool*)found = true;
    return 0;
}

static void make_fonts(double scale) {
    if (g_iconFont && scale == g_scale) return;  // fonts are kept between captures on the same DPI
    ui_close();
    g_scale = scale;
    // GDI silently substitutes missing fonts, so check whether the Windows 11 icon font is installed.
    // Not via gp::FontFamily: that makes GDI+ build its own font collection (measured: ~9 ms of prewarm).
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpyW(lf.lfFaceName, L"Segoe Fluent Icons");  // same code points as Segoe MDL2 Assets (Windows 10)
    bool fluent = false;
    HDC sdc = GetDC(nullptr);
    EnumFontFamiliesExW(sdc, &lf, font_found, (LPARAM)&fluent, 0);
    ReleaseDC(nullptr, sdc);
    const wchar_t* iconFace = fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    g_iconFont = CreateFontW(-S(16), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, iconFace);
    g_textFont = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static void gdip_start() {
    if (g_gdipToken) return;
    gp::GdiplusStartupInput in;
    gp::GdiplusStartup(&g_gdipToken, &in, nullptr);
}

void ui_prewarm() {  // GDI+ and fonts for the primary monitor's DPI, so the first PrtSc pays for neither
    gdip_start();
    make_fonts(GetDpiForSystem() / 96.0);
    // GDI+'s first real drawing costs ~5 ms (lazy init inside gdiplus.dll): do it once, off-screen.
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 64, -32, 1, 32, BI_RGB};
    void* bits;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ o = SelectObject(dc, b);
    {
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        draw_badge(g, dc, L"0", 0, 0, 30, false);
    }
    SelectObject(dc, o);
    DeleteDC(dc);
    DeleteObject(b);
}

void ui_open(HWND w) {
    gdip_start();
    make_fonts(GetDpiForWindow(w) / 96.0);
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
