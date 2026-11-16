#include "overlay.h"
#include <windowsx.h>
#include <imm.h>
#include <dwmapi.h>
#include <stdio.h>
#include "canvas.h"
#include "capture.h"
#include "geometry.h"
#include "palette.h"
#include "save.h"
#include "toolbar.h"

enum { M_NONE, M_SIZE, M_MOVE, M_PEN };  // drag modes; M_SIZE = new selection or resizing an edge/corner
enum { WM_APP_SHOWN = WM_APP + 10 };     // posted after the first frame: do the deferred, non-urgent work
enum { ESC_HOTKEY = 2 };                 // system-wide Esc, only while the overlay is open

static HINSTANCE g_inst;
static HWND g_ov, g_prevFg;  // g_ov is created once (overlay_prewarm) and reused, hidden between captures
static bool g_open;
static HDC g_back;    // off-screen back buffer for flicker-free painting (overlay lifetime only)
static HBITMAP g_backBmp;
static HGDIOBJ g_backOld;
static int g_w, g_h, g_tool, g_color, g_hover = -1, g_mode;  // g_color: index into kPen/kHl
static bool g_hasSel, g_hadSel, g_moveX, g_moveY;
static POINT g_a, g_b, g_off;  // selection = norm_rect(g_a anchor, g_b moving point)
static RECT g_prevSel;
static Toolbar g_tb;

static RECT sel_rect() { return norm_rect(g_a, g_b); }
static int grab_edge(RECT s, POINT p) { return edge_hit(s, p, S(24), S(24)); }  // same reach inside and outside
static LPCWSTR edge_cursor(int m) {
    if (m == (E_L | E_T) || m == (E_R | E_B)) return IDC_SIZENWSE;
    if (m == (E_R | E_T) || m == (E_L | E_B)) return IDC_SIZENESW;
    return (m & (E_L | E_R)) ? IDC_SIZEWE : IDC_SIZENS;
}

static ToolbarState tb_state() { return {g_tool, g_color, g_hover, canvas_can_undo(), canvas_can_redo()}; }
static bool bar_visible() { return g_hasSel && (g_mode == M_NONE || g_mode == M_PEN); }
static int hit(POINT p) { return bar_visible() ? toolbar_hit(g_tb, p) : -2; }
static RECT tip_rect(int i) { return toolbar_tip_rect(g_tb, i, sel_rect(), g_h); }
static RECT label_rect(RECT s) {  // max area of the "W × H" badge
    int w = S(140), h = S(26), y = s.top - h - S(6);
    if (y < 0) y = s.top + S(6);
    return {s.left, y, s.left + w, y + h};
}
static RECT hint_rect() { return {g_w / 2 - S(220), S(24), g_w / 2 + S(220), S(24) + S(34)}; }

// ---------- invalidation (repaint only what changed) ----------
static void inval(RECT r) { InvalidateRect(g_ov, &r, FALSE); }
static void inval_all() { InvalidateRect(g_ov, nullptr, FALSE); }
static void inval_item(int i) {
    if (i < 0) return;
    inval(g_tb.items[i]);
    inval(tip_rect(i));
}
static void inval_frame(RECT r) {  // outline + resize handles
    int t = S(5) + 3;
    InflateRect(&r, t, t);
    inval({r.left, r.top, r.right, r.top + 2 * t});
    inval({r.left, r.bottom - 2 * t, r.right, r.bottom});
    inval({r.left, r.top, r.left + 2 * t, r.bottom});
    inval({r.right - 2 * t, r.top, r.right, r.bottom});
}
// Selection o -> n: the dimming changes only in the XOR of the two rects, plus outlines and badges.
static void inval_sel(RECT o, RECT n) {
    HRGN a = CreateRectRgnIndirect(&o), b = CreateRectRgnIndirect(&n);
    CombineRgn(a, a, b, RGN_XOR);
    InvalidateRgn(g_ov, a, FALSE);
    DeleteObject(a);
    DeleteObject(b);
    inval_frame(o);
    inval_frame(n);
    inval(label_rect(o));
    inval(label_rect(n));
}
static void hide_bar() {  // call before a selection drag starts: the bar disappears until it ends
    inval(g_tb.bar);
    inval_item(g_hover);
    g_hover = -1;
}

// ---------- painting ----------
static void paint(HDC dc) {
    // Dimmed image everywhere (what will NOT be copied), the bright image inside the selection.
    // Both are plain BitBlts clipped to the update region: cheap enough for every mouse move.
    RECT s = sel_rect();
    BitBlt(dc, 0, 0, g_w, g_h, canvas_dim_dc(), 0, 0, SRCCOPY);
    if (g_hasSel) {
        BitBlt(dc, s.left, s.top, s.right - s.left, s.bottom - s.top, canvas_dc(), s.left, s.top, SRCCOPY);
        SelectObject(dc, GetStockObject(DC_PEN));
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetDCPenColor(dc, RGB(255, 255, 255));
        Rectangle(dc, s.left - 1, s.top - 1, s.right + 1, s.bottom + 1);
        // Resize handles: corners and side midpoints.
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCPenColor(dc, RGB(0, 103, 192));
        SetDCBrushColor(dc, RGB(255, 255, 255));
        int k = S(5), mx = (s.left + s.right) / 2, my = (s.top + s.bottom) / 2;
        POINT hp[8] = {{s.left, s.top}, {mx, s.top}, {s.right, s.top}, {s.right, my},
                       {s.right, s.bottom}, {mx, s.bottom}, {s.left, s.bottom}, {s.left, my}};
        for (POINT& q : hp) Rectangle(dc, q.x - k, q.y - k, q.x + k + 1, q.y + k + 1);
    }
    RECT lr = label_rect(s), hr = hint_rect(), tr = g_hover >= 0 ? tip_rect(g_hover) : RECT{};
    bool label = g_hasSel && RectVisible(dc, &lr), hint = !g_hasSel && RectVisible(dc, &hr);
    bool bar = bar_visible() && RectVisible(dc, &g_tb.bar), tip = bar_visible() && g_hover >= 0 && RectVisible(dc, &tr);
    if (!label && !hint && !bar && !tip) return;  // e.g. pen strokes: skip GDI+ entirely
    gp::Graphics g(dc);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    if (label) {
        wchar_t t[32];
        swprintf_s(t, L"%d \x00D7 %d", s.right - s.left, s.bottom - s.top);
        draw_badge(g, dc, t, lr.left, lr.top, lr.bottom - lr.top, false);
    }
    if (hint) draw_badge(g, dc, L"Drag to select an area   \x00B7   Esc to cancel", g_w / 2, hr.top, hr.bottom - hr.top, true);
    if (bar) toolbar_draw(g, dc, g_tb, tb_state());
    if (tip) draw_badge(g, dc, kItems[g_hover].tip, (tr.left + tr.right) / 2, tr.top, tr.bottom - tr.top, true);
}

// Compose the changed region off-screen, then present it in one blit: no half-drawn frame
// (image, then dim, then badge) is ever visible, which is what made the size badge flash.
static void on_paint(HWND h) {
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    GetUpdateRgn(h, rgn, FALSE);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    if (!g_back) {
        // First frame: the window is still cloaked (invisible), so draw straight to it and skip the
        // back buffer allocation; that happens in WM_APP_SHOWN, after the user already sees the overlay.
        paint(dc);
        EndPaint(h, &ps);
        DeleteObject(rgn);
        return;
    }
    SelectClipRgn(g_back, rgn);  // only redraw what changed
    paint(g_back);
    SelectClipRgn(g_back, nullptr);
    RECT r = ps.rcPaint;
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, g_back, r.left, r.top, SRCCOPY);
    EndPaint(h, &ps);
    DeleteObject(rgn);
}

// ---------- actions ----------
static void end_drag() {
    int m = g_mode;
    if (m == M_NONE) return;
    g_mode = M_NONE;
    if (m == M_PEN) {
        canvas_stroke_end();
        return;
    }
    RECT r = sel_rect();
    if (m == M_SIZE && (r.right - r.left < 2 || r.bottom - r.top < 2)) {
        // A click or a collapsed rect: keep the previous selection instead of losing it.
        g_hasSel = g_hadSel;
        g_a = {g_prevSel.left, g_prevSel.top};
        g_b = {g_prevSel.right, g_prevSel.bottom};
        inval_all();
    }
    toolbar_layout(g_tb, sel_rect(), g_w, g_h);
    inval(g_tb.bar);
}

static void undo() {
    end_drag();
    if (canvas_undo()) inval_all();
}
static void redo() {
    end_drag();
    if (canvas_redo()) inval_all();
}

static HBITMAP sel_bitmap() {  // the selection (with strokes) as its own bitmap; caller owns it
    RECT r = sel_rect();
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC sdc = GetDC(nullptr);
    HBITMAP b = CreateCompatibleBitmap(sdc, w, h);
    if (b) {
        HDC m = CreateCompatibleDC(sdc);
        HGDIOBJ o = SelectObject(m, b);
        BitBlt(m, 0, 0, w, h, canvas_dc(), r.left, r.top, SRCCOPY);
        SelectObject(m, o);
        DeleteDC(m);
    }
    ReleaseDC(nullptr, sdc);
    return b;
}

static void copy_to_clipboard() {
    HBITMAP b = sel_bitmap();
    if (!b) return;
    // CF_BITMAP: Windows synthesizes CF_DIB for apps that want it. Clipboard owns b on success.
    if (OpenClipboard(g_ov)) {
        EmptyClipboard();
        if (SetClipboardData(CF_BITMAP, b)) b = nullptr;
        CloseClipboard();
    }
    if (b) DeleteObject(b);
}

static void free_overlay() {
    capture_release();  // in case the overlay closed before WM_APP_SHOWN ran
    canvas_close();
    if (g_back) {
        SelectObject(g_back, g_backOld);
        DeleteObject(g_backBmp);
        DeleteDC(g_back);
        g_back = nullptr;
    }
}

void overlay_close() {
    if (!g_open) return;
    end_drag();
    ReleaseCapture();  // closed mid-drag (global Esc): the hidden window must not keep the mouse
    ShowWindow(g_ov, SW_HIDE);  // the window is reused, not destroyed: no creation cost on the next PrtSc
    g_open = false;
    UnregisterHotKey(g_ov, ESC_HOTKEY);  // Esc belongs to other apps again
    free_overlay();
    if (g_prevFg && IsWindow(g_prevFg)) SetForegroundWindow(g_prevFg);  // give the game/app its focus back
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);  // drop back to idle RAM
}

void overlay_prewarm() {
    if (g_ov) return;
    RECT m;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &m, 0);  // any rect: it is moved to the right monitor on open
    g_ov = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"ScreenshotterOverlay", L"Screenshotter", WS_POPUP,
                           m.left, m.top, m.right - m.left, m.bottom - m.top, nullptr, nullptr, g_inst, nullptr);
    if (!g_ov) return;
    ImmAssociateContextEx(g_ov, nullptr, 0);  // no IME composition window on the overlay
    // Not a "fullscreen app" to the shell: otherwise the taskbar drops behind us, and on a quick Esc it
    // pops back after we're gone, which is the taskbar flash / icon glitch.
    SetPropW(g_ov, L"NonRudeHWND", (HANDLE)TRUE);
}

void overlay_open() {
    if (g_open) return;
    g_prevFg = GetForegroundWindow();
    POINT p;
    GetCursorPos(&p);
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    RECT m = mi.rcMonitor;
    g_w = m.right - m.left;
    g_h = m.bottom - m.top;

    // Capture before our window exists, so the frame is exactly what was on screen (e.g. the game).
    HBITMAP bmp = capture(mon, m);
    if (!bmp) return;
    canvas_open(bmp, g_w, g_h);
    g_hasSel = false;
    g_mode = M_NONE;
    g_tool = T_SELECT;
    g_color = 0;  // every capture starts with red
    g_hover = -1;

    overlay_prewarm();  // normally done at startup; here only if that failed
    if (!g_ov) { capture_release(); canvas_close(); return; }
    SetWindowPos(g_ov, HWND_TOPMOST, m.left, m.top, g_w, g_h, SWP_NOACTIVATE);  // still hidden
    ui_open(g_ov);  // after the move: the DPI is the target monitor's
    // Cloaked while the first frame is painted: DWM never shows a blank, stale or half-drawn overlay
    // (the window is reused, so it would otherwise flash the previous screenshot).
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(g_ov, DWMWA_CLOAK, &cloak, sizeof(cloak));
    InvalidateRect(g_ov, nullptr, FALSE);
    ShowWindow(g_ov, SW_SHOWNA);  // activation (focus change, shell hooks) waits until the frame is ready
    UpdateWindow(g_ov);
    cloak = FALSE;
    DwmSetWindowAttribute(g_ov, DWMWA_CLOAK, &cloak, sizeof(cloak));
    g_open = true;
    // Esc closes the overlay even when focus is on another monitor/app. If another program owns Esc as a
    // hotkey this fails silently and the normal (focused) Esc still works.
    RegisterHotKey(g_ov, ESC_HOTKEY, MOD_NOREPEAT, VK_ESCAPE);
    SetForegroundWindow(g_ov);  // allowed: we are handling our own hotkey / tray click
    PostMessageW(g_ov, WM_APP_SHOWN, 0, 0);
}

// end_drag first: a key pressed mid-drag must act on the final selection (a collapsed one reverts or clears).
static void copy_and_close() {
    end_drag();
    if (!g_hasSel) return;  // nothing selected yet: nothing to copy
    copy_to_clipboard();
    overlay_close();
}

static void save_and_close() {
    end_drag();
    if (!g_hasSel) return;
    HBITMAP b = sel_bitmap();
    if (!b) return;
    UnregisterHotKey(g_ov, ESC_HOTKEY);  // Esc in the dialog must cancel the dialog, not close the overlay
    bool saved = save_dialog(g_ov, b);
    DeleteObject(b);
    if (saved) overlay_close();
    else if (g_open) RegisterHotKey(g_ov, ESC_HOTKEY, MOD_NOREPEAT, VK_ESCAPE);  // cancelled: keep editing
}

static void set_tool(int t) {
    g_tool = t;
    inval(g_tb.bar);
}
static void set_color(int c) {  // picking a color while selecting means "I want to draw": switch to pen
    g_color = c;
    if (g_tool == T_SELECT) g_tool = T_PEN;
    inval(g_tb.bar);
}

static void activate(int i) {
    switch (kItems[i].action) {
    case A_UNDO: undo(); break;
    case A_REDO: redo(); break;
    case A_COPY: copy_and_close(); break;
    case A_CLOSE: overlay_close(); break;
    default: kItems[i].color >= 0 ? set_color(kItems[i].color) : set_tool(kItems[i].tool);
    }
}

// ---------- mouse ----------
static void on_lbutton_down(POINT p) {
    int i = hit(p);
    if (i > -2) {
        if (i >= 0 && !toolbar_disabled(i, tb_state())) activate(i);
        return;
    }
    SetCapture(g_ov);
    RECT s = sel_rect();
    int e = g_hasSel ? grab_edge(s, p) : 0;
    if (e) {  // resize from an edge or corner (any tool)
        g_hadSel = true;
        g_prevSel = s;
        Resize r = begin_resize(s, e);
        g_a = r.anchor, g_b = r.moving, g_moveX = r.moveX, g_moveY = r.moveY;
        g_off = {p.x - g_b.x, p.y - g_b.y};  // where in the grab zone the edge was taken: no jump to the cursor
        g_mode = M_SIZE;
        hide_bar();
    } else if (g_hasSel && PtInRect(&s, p) && g_tool == T_SELECT) {  // move
        g_mode = M_MOVE;
        g_off = {p.x - s.left, p.y - s.top};
        hide_bar();
    } else if (g_hasSel && PtInRect(&s, p)) {  // draw
        bool hl = g_tool == T_HIGHLIGHT;
        inval(canvas_stroke_begin(hl ? kHl[g_color] : kPen[g_color], hl ? B_MARK : B_COPY, hl ? S(24) : S(4), p));
        g_mode = M_PEN;
        inval(g_tb.bar);  // undo button becomes enabled
    } else {  // new selection (outside the current one, or none yet)
        g_hadSel = g_hasSel;
        g_prevSel = s;
        g_a = g_b = p;
        g_off = {0, 0};
        g_moveX = g_moveY = true;
        g_hasSel = true;
        g_mode = M_SIZE;
        hide_bar();
        inval_all();
    }
}

static void on_mouse_move(POINT p) {
    RECT o = sel_rect();
    switch (g_mode) {
    case M_NONE: {  // hover feedback on the toolbar
        int i = hit(p), nh = i >= 0 ? i : -1;
        if (nh != g_hover) {
            inval_item(g_hover);
            g_hover = nh;
            inval_item(nh);
        }
        return;
    }
    case M_PEN:
        inval(canvas_stroke_add(p));
        return;
    case M_SIZE:
        if (g_moveX) g_b.x = max(0, min(g_w, (int)(p.x - g_off.x)));
        if (g_moveY) g_b.y = max(0, min(g_h, (int)(p.y - g_off.y)));
        break;
    case M_MOVE: {
        int w = o.right - o.left, h = o.bottom - o.top;
        int x = max(0, min(g_w - w, (int)(p.x - g_off.x))), y = max(0, min(g_h - h, (int)(p.y - g_off.y)));
        g_a = {x, y};
        g_b = {x + w, y + h};
        break;
    }
    }
    inval_sel(o, sel_rect());
}

static void on_set_cursor(HWND h) {
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(h, &p);
    LPCWSTR c = IDC_CROSS;
    RECT s = sel_rect();
    int e = g_hasSel ? grab_edge(s, p) : 0;
    if (hit(p) > -2) c = IDC_HAND;
    else if (e) c = edge_cursor(e);
    else if (g_hasSel && g_tool == T_SELECT && PtInRect(&s, p)) c = IDC_SIZEALL;
    SetCursor(LoadCursorW(nullptr, c));
}

// ---------- keyboard: only the documented shortcuts, with exactly the documented modifiers ----------
static void on_key(WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    bool win = GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;  // Alt arrives as WM_SYSKEYDOWN
    if (shift || win) return;
    if (ctrl) {
        if (vk == 'C') copy_and_close();
        else if (vk == 'S') save_and_close();
        else if (vk == 'Z') undo();
        else if (vk == 'Y') redo();
    } else if (vk == VK_ESCAPE) overlay_close();
    else if (vk == VK_RETURN) copy_and_close();
    else if (vk == 'S') set_tool(T_SELECT);
    else if (vk == 'P') set_tool(T_PEN);
    else if (vk == 'H') set_tool(T_HIGHLIGHT);
    else if (vk >= '1' && vk <= '0' + N_COLORS) set_color((int)(vk - '1'));
}

static LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        on_paint(h);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) != HTCLIENT) break;
        on_set_cursor(h);
        return TRUE;
    case WM_LBUTTONDOWN:
        on_lbutton_down({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_MOUSEMOVE:
        on_mouse_move({max(0, min(g_w, GET_X_LPARAM(lp))), max(0, min(g_h, GET_Y_LPARAM(lp)))});
        return 0;
    case WM_LBUTTONUP:  // the release point is final, even if the last mouse move was coalesced away
        if (g_mode != M_NONE) on_mouse_move({max(0, min(g_w, GET_X_LPARAM(lp))), max(0, min(g_h, GET_Y_LPARAM(lp)))});
        end_drag();
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        end_drag();
        return 0;
    case WM_RBUTTONDOWN:  // right-click: clear the selection, or close if there is none
        if (g_mode != M_NONE) return 0;
        if (g_hasSel) {
            hide_bar();
            g_hasSel = false;
            inval_all();
        } else {
            overlay_close();
        }
        return 0;
    case WM_KEYDOWN:
        on_key(wp);
        return 0;
    // Hardening: no Alt combos, F10/Alt+Space system menu, character input or system commands.
    // Without this, Alt+F4 destroyed the overlay behind our back and PrtSc stopped working.
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR: case WM_SYSDEADCHAR:
    case WM_CHAR: case WM_DEADCHAR: case WM_SYSCOMMAND:
        return 0;
    case WM_CLOSE:  // any close request goes through our cleanup
        overlay_close();
        return 0;
    case WM_HOTKEY:  // global Esc (only our own registration)
        if (wp == ESC_HOTKEY) overlay_close();
        return 0;
    case WM_DPICHANGED:  // moved to a monitor with another DPI: keep our exact monitor rect (no auto-resize)
        return 0;
    case WM_APP_SHOWN:  // overlay is on screen: now do what the user shouldn't wait for
        if (!g_open) return 0;  // closed before this ran: free_overlay already cleaned up
        capture_release();
        if (!g_back) {
            HDC dc = GetDC(h);
            g_back = CreateCompatibleDC(dc);
            g_backBmp = CreateCompatibleBitmap(dc, g_w, g_h);
            g_backOld = SelectObject(g_back, g_backBmp);
            ReleaseDC(h, dc);
            paint(g_back);  // full compose once; later paints only redraw their (clipped) update region
        }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void overlay_register(HINSTANCE inst) {
    g_inst = inst;
    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = L"ScreenshotterOverlay";
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    RegisterClassW(&wc);
}
