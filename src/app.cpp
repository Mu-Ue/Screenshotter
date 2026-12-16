// Entry point: single instance, autostart, PrtSc hotkey, tray icon.
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <imm.h>
#include <taskschd.h>
#include "overlay.h"
#include "ui.h"

enum { WM_TRAY = WM_APP + 1, WM_PREWARM = WM_APP + 2, HOTKEY_ID = 1, CMD_EXIT = 1, CMD_SHOT = 2 };

static HWND g_msg;
static HICON g_icon;
static UINT g_taskbarCreated;
static bool g_elevated;
static void register_task();

// App icon from the exe's resources (src/app.rc), so tray, Task Manager and Windows Search show the same one.
static HICON make_icon(HINSTANCE inst) {
    HICON ic = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON), 0);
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
        n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND;  // no audio, ever
        lstrcpynW(n.szInfoTitle, L"Screenshotter is running", ARRAYSIZE(n.szInfoTitle));
        lstrcpynW(n.szInfo, balloon, ARRAYSIZE(n.szInfo));
    }
    Shell_NotifyIconW(op, &n);
}

static void tray_menu(HWND h) {
    POINT p;
    if (!GetCursorPos(&p)) return;
    HMENU m = CreatePopupMenu();
    if (!m) return;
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
    if (g_taskbarCreated && msg == g_taskbarCreated) {  // Explorer restarted: re-add the icon or there's no way to exit
        tray(NIM_ADD);
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        if (wp == HOTKEY_ID && HIWORD(lp) == VK_SNAPSHOT) overlay_open();
        return 0;
    case WM_PREWARM: {  // right after startup: pay the one-time costs now, not on the first PrtSc
        static bool started = false;
        if (started) return 0;
        started = true;
        ui_prewarm();
        overlay_prewarm();
        if (g_elevated) register_task();
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);  // startup pages aren't needed while idle
        return 0;
    }
    case WM_TRAY:
        if (wp != 1) return 0;  // the icon id, with the original Shell_NotifyIcon callback format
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

// Elevated, so PrtSc still fires while an admin window (Task Manager, regedit...) has focus: UIPI
// withholds a normal app's hotkey there.
static bool is_elevated() {
    HANDLE t;
    TOKEN_ELEVATION e{};
    DWORD n;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    bool ok = GetTokenInformation(t, TokenElevation, &e, sizeof(e), &n) && e.TokenIsElevated;
    CloseHandle(t);
    return ok;
}

static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static bool task_path(wchar_t (&p)[MAX_PATH]) {  // the task's stored XML (UTF-16), readable by the user
    UINT n = GetSystemDirectoryW(p, MAX_PATH - 32);
    if (!n || n >= MAX_PATH - 32) return false;
    lstrcatW(p, L"\\Tasks\\Screenshotter");
    return true;
}

static bool task_exists() {
    wchar_t p[MAX_PATH];
    return task_path(p) && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

// True if the registered task already contains `cmd`. Not a trust boundary: it only decides whether to skip
// re-registering, which can't change what the task runs. Saves loading COM + Task Scheduler on every logon.
static bool task_has(const wchar_t* cmd) {
    wchar_t p[MAX_PATH];
    if (!task_path(p)) return false;
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    wchar_t s[8192];  // the file is ~4 KB; a longer one just gets re-registered
    DWORD n = 0;
    BOOL ok = ReadFile(f, s, sizeof(s) - sizeof(wchar_t), &n, nullptr);
    CloseHandle(f);
    if (!ok || n % sizeof(wchar_t) || n == sizeof(s) - sizeof(wchar_t)) return false;
    s[n / sizeof(wchar_t)] = 0;
    return wcsstr(s, cmd) != nullptr;
}

// Appends s to dst (capacity cap), escaping & and < (paths/user names) when esc. False if it doesn't fit.
static bool xml_append(wchar_t* dst, size_t cap, const wchar_t* s, bool esc = true) {
    size_t i = lstrlenW(dst);
    bool fits = true;
    for (; *s; s++) {
        const wchar_t* r = esc && *s == L'&' ? L"&amp;" : esc && *s == L'<' ? L"&lt;" : nullptr;
        size_t k = r ? lstrlenW(r) : 1;
        if (i + k >= cap) {
            fits = false;
            break;
        }
        if (r) for (; *r; r++) dst[i++] = *r;
        else dst[i++] = *s;
    }
    dst[i] = 0;
    return fits;
}

// Elevated autostart: a logon task with highest privileges (an elevated exe in the Run key is skipped).
// XML because the task settings must lift the 72 h time limit and the battery rules that would kill a tray app.
// Registered through the Task Scheduler API, not schtasks + a temp file: %TEMP% is writable by any
// same-user process, which could swap the file (and run its own command elevated) or redirect the write.
// Re-registered only when missing or the exe moved.
static void register_task() {
    wchar_t exe[MAX_PATH], user[256] = L"", dom[256] = L"";
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t cmd[MAX_PATH * 5 + 32] = L"<Command>";  // every path char may escape to 5
    if (!xml_append(cmd, ARRAYSIZE(cmd), exe) || !xml_append(cmd, ARRAYSIZE(cmd), L"</Command>", false)) return;
    if (!task_has(cmd)) {
        const DWORD domainLength = GetEnvironmentVariableW(L"USERDOMAIN", dom, ARRAYSIZE(dom));
        const DWORD userLength = GetEnvironmentVariableW(L"USERNAME", user, ARRAYSIZE(user));
        if (!domainLength || domainLength >= ARRAYSIZE(dom) || !userLength || userLength >= ARRAYSIZE(user)) return;
        wchar_t x[8192];
        const size_t cap = ARRAYSIZE(x);
        x[0] = 0;
        bool fits =
            xml_append(x, cap, L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
                               L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
                               L"<Triggers><LogonTrigger><UserId>", false) &&
            xml_append(x, cap, dom) && xml_append(x, cap, L"\\", false) && xml_append(x, cap, user) &&
            xml_append(x, cap, L"</UserId></LogonTrigger></Triggers><Principals><Principal id=\"Author\"><UserId>", false) &&
            xml_append(x, cap, dom) && xml_append(x, cap, L"\\", false) && xml_append(x, cap, user) &&
            xml_append(x, cap, L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
                               L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
                               L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
                               L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>"
                               L"<Actions Context=\"Author\"><Exec>", false) &&
            xml_append(x, cap, cmd, false) && xml_append(x, cap, L"</Exec></Actions></Task>", false);
        if (!fits) return;

        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return;
        ITaskService* svc = nullptr;
        ITaskFolder* root = nullptr;
        IRegisteredTask* task = nullptr;
        VARIANT none{};  // VT_EMPTY: this machine, this user
        BSTR rootName = SysAllocString(L"\\"), name = SysAllocString(L"Screenshotter"), xml = SysAllocString(x);
        bool ok = rootName && name && xml &&
                  SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&svc))) &&
                  SUCCEEDED(svc->Connect(none, none, none, none)) && SUCCEEDED(svc->GetFolder(rootName, &root)) &&
                  SUCCEEDED(root->RegisterTask(name, xml, TASK_CREATE_OR_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN,
                                               none, &task));
        if (task) task->Release();
        if (root) root->Release();
        if (svc) svc->Release();
        SysFreeString(xml);
        SysFreeString(name);
        SysFreeString(rootName);
        CoUninitialize();
        if (!ok) return;
    }
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"Screenshotter");  // the task exists: drop the old autostart
}

// Only the installed copy may request elevation or register elevated logon.
static bool installed_copy() {
    wchar_t file[MAX_PATH], expected[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, file, MAX_PATH);
    if (!n || n >= MAX_PATH || FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, expected))) return false;
    auto ordinary = [](const wchar_t* path) {
        DWORD flags = GetFileAttributesW(path);
        return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
    };
    if (wcslen(expected) + ARRAYSIZE(L"\\Screenshotter\\Screenshotter.exe") > MAX_PATH) return false;
    wcscat_s(expected, L"\\Screenshotter");
    if (!ordinary(expected)) return false;
    wcscat_s(expected, L"\\Screenshotter.exe");
    return CompareStringOrdinal(file, -1, expected, -1, TRUE) == CSTR_EQUAL && ordinary(file);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // Security: never load DLLs (incl. delay-loaded gdiplus/comdlg32) from the exe folder or CWD.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    // No hook-DLL / AppInit / LSP injection (e.g. RivaTuner's RTSSHooks64.dll on the first window: measured
    // ~9 ms and ~54 MB private). Not MicrosoftSignedOnly: that hangs CreateWindowEx and can block the GPU driver.
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ep{};
    ep.DisableExtensionPoints = 1;
    SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &ep, sizeof(ep));
    HANDLE mtx = CreateMutexW(nullptr, FALSE, L"Local\\Screenshotter.SingleInstance");
    if (!mtx) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    const bool installed = installed_copy();
    g_elevated = installed && is_elevated();
    if (installed && !g_elevated) {  // one UAC prompt; afterwards the logon task starts us elevated silently
        wchar_t exe[MAX_PATH];
        DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        CloseHandle(mtx);  // the elevated copy must be able to take it
        SHELLEXECUTEINFOW se{sizeof(se)};
        se.lpVerb = L"runas";
        se.lpFile = exe;
        se.nShow = SW_SHOWNORMAL;
        if (n && n < MAX_PATH && ShellExecuteExW(&se)) return 0;
        // UAC declined: keep working unelevated (PrtSc just won't fire over admin windows)
        mtx = CreateMutexW(nullptr, FALSE, L"Local\\Screenshotter.SingleInstance");
        if (!mtx) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    }
    // No IME anywhere (the overlay takes no text). Before the first window: measured ~2 ms off its creation.
    ImmDisableIME((DWORD)-1);

    // Physical pixels everywhere; otherwise captures are scaled/blurry.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Zero CPU while idle, but a busy game can't delay our reaction to PrtSc.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

    bool firstRun = installed && (g_elevated ? !task_exists() : register_autostart());
    // Windows 11 otherwise swallows PrtSc for "open screen capture" (even with Snipping Tool uninstalled),
    // and our hotkey registers fine but never fires. Takes effect immediately.
    DWORD off = 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard", L"PrintScreenKeyForSnippingEnabled", REG_DWORD,
                    &off, sizeof(off));

    g_icon = make_icon(inst);
    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.hIcon = g_icon;
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"ScreenshotterMain";
    if (!RegisterClassW(&wc)) return 1;
    overlay_register(inst);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_msg = CreateWindowExW(0, L"ScreenshotterMain", L"Screenshotter", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_msg) return 1;
    // Elevated: UIPI would drop Explorer's tray clicks and its restart broadcast to us.
    ChangeWindowMessageFilterEx(g_msg, WM_TRAY, MSGFLT_ALLOW, nullptr);
    if (g_taskbarCreated) ChangeWindowMessageFilterEx(g_msg, g_taskbarCreated, MSGFLT_ALLOW, nullptr);

    if (!RegisterHotKey(g_msg, HOTKEY_ID, MOD_NOREPEAT, VK_SNAPSHOT)) {
        ui_dialog(nullptr, L"Could not take over the Print Screen key - another program is using it.",
                  L"Close other screenshot tools (ShareX, Lightshot, Greenshot, OneDrive screenshots) and start Screenshotter again.",
                  TDCBF_OK_BUTTON, TD_ERROR_ICON);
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
