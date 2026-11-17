// Entry point: single instance, autostart, PrtSc hotkey, tray icon.
#include <windows.h>
#include <shellapi.h>
#include <imm.h>
#include "capture.h"
#include "overlay.h"
#include "ui.h"

enum { WM_TRAY = WM_APP + 1, WM_PREWARM = WM_APP + 2, HOTKEY_ID = 1, CMD_EXIT = 1, CMD_SHOT = 2 };

static HWND g_msg;
static HICON g_icon;
static UINT g_taskbarCreated;

// App icon drawn at runtime (no resource file): blue rounded square with white crop corners.
static HICON make_icon() {
    int s = GetSystemMetrics(SM_CXICON), m = s / 4, l = s * 3 / 10, t = max(2, s / 10);
    void* bits;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB};
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color) return LoadIconW(nullptr, IDI_APPLICATION);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ o = SelectObject(dc, color);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, RGB(0, 103, 192));
    RoundRect(dc, 0, 0, s + 1, s + 1, s / 3, s / 3);
    RECT w[4] = {{m, m, m + l, m + t}, {m, m, m + t, m + l}, {s - m - l, s - m - t, s - m, s - m}, {s - m - t, s - m - l, s - m, s - m}};
    for (RECT& r : w) FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SelectObject(dc, o);
    DeleteDC(dc);
    DWORD* px = (DWORD*)bits;  // GDI leaves alpha at 0: make every painted pixel opaque
    for (int i = 0; i < s * s; i++)
        if (px[i]) px[i] |= 0xFF000000;
    HBITMAP mask = CreateBitmap(s, s, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return ic ? ic : LoadIconW(nullptr, IDI_APPLICATION);
}

static void tray(DWORD op, const wchar_t* balloon = nullptr) {
    NOTIFYICONDATAW n{sizeof(n)};
    n.hWnd = g_msg;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = g_icon;
    lstrcpynW(n.szTip, L"Screenshotter \x2014 press Print Screen", ARRAYSIZE(n.szTip));
    if (balloon) {
        n.uFlags |= NIF_INFO;
        n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
        lstrcpynW(n.szInfoTitle, L"Screenshotter is running", ARRAYSIZE(n.szInfoTitle));
        lstrcpynW(n.szInfo, balloon, ARRAYSIZE(n.szInfo));
    }
    Shell_NotifyIconW(op, &n);
}

static void tray_menu(HWND h) {
    POINT p;
    GetCursorPos(&p);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_SHOT, L"Take screenshot\tPrtSc");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_EXIT, L"Exit");
    SetForegroundWindow(h);  // required so the menu closes when clicking elsewhere
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
    DestroyMenu(m);
    if (cmd == CMD_SHOT) overlay_open();
    if (cmd == CMD_EXIT) DestroyWindow(h);
}

static LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated) {  // Explorer restarted: re-add the icon or there's no way to exit
        tray(NIM_ADD);
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        if (wp == HOTKEY_ID) overlay_open();  // only our own PrtSc registration
        return 0;
    case WM_PREWARM:  // right after startup: pay the one-time costs now, not on the first PrtSc
        capture_prewarm();
        ui_prewarm();
        overlay_prewarm();
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);  // startup pages aren't needed while idle
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) overlay_open();
        else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) tray_menu(h);
        return 0;
    case WM_DESTROY:
        overlay_close();
        tray(NIM_DELETE);
        ui_shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Start with Windows (rewritten each launch so a moved exe stays registered). Returns true on first run.
static bool register_autostart() {
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    bool firstRun = RegGetValueW(HKEY_CURRENT_USER, runKey, L"Screenshotter", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS;
    wchar_t path[MAX_PATH + 2] = L"\"";
    DWORD n = GetModuleFileNameW(nullptr, path + 1, MAX_PATH);
    if (n && n < MAX_PATH) {
        lstrcatW(path, L"\"");
        RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"Screenshotter", REG_SZ, path, (lstrlenW(path) + 1) * sizeof(wchar_t));
    }
    return firstRun;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // Security: never load DLLs (incl. delay-loaded d3d11/dxgi/gdiplus) from the exe folder or CWD.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    // No hook-DLL / AppInit / LSP injection (e.g. RivaTuner's RTSSHooks64.dll on the first window: measured
    // ~9 ms and ~54 MB private). Not MicrosoftSignedOnly: that hangs CreateWindowEx and can block the GPU driver.
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ep{};
    ep.DisableExtensionPoints = 1;
    SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &ep, sizeof(ep));
    CreateMutexW(nullptr, FALSE, L"Local\\Screenshotter.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    // No IME anywhere (the overlay takes no text). Before the first window: measured ~2 ms off its creation.
    ImmDisableIME((DWORD)-1);

    // Physical pixels everywhere; otherwise captures are scaled/blurry and DXGI duplication can fail.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Zero CPU while idle, but a busy game can't delay our reaction to PrtSc.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

    bool firstRun = register_autostart();
    // Windows 11 otherwise swallows PrtSc for "open screen capture" (even with Snipping Tool uninstalled),
    // and our hotkey registers fine but never fires. Takes effect immediately.
    DWORD off = 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard", L"PrintScreenKeyForSnippingEnabled", REG_DWORD,
                    &off, sizeof(off));

    g_icon = make_icon();
    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.hIcon = g_icon;
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"ScreenshotterMain";
    RegisterClassW(&wc);
    overlay_register(inst);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_msg = CreateWindowExW(0, L"ScreenshotterMain", L"Screenshotter", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);

    if (!RegisterHotKey(g_msg, HOTKEY_ID, MOD_NOREPEAT, VK_SNAPSHOT)) {
        MessageBoxW(nullptr,
                    L"Could not take over the Print Screen key - another program is using it.\n\n"
                    L"Close other screenshot tools (ShareX, Lightshot, Greenshot, OneDrive screenshots) and start Screenshotter again.",
                    L"Screenshotter", MB_ICONERROR);
        return 1;
    }
    tray(NIM_ADD, firstRun ? L"Press Print Screen to capture. Right-click this icon to exit." : nullptr);
    PostMessageW(g_msg, WM_PREWARM, 0, 0);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
