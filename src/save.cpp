#include "save.h"
#include <commdlg.h>
#include <shlobj.h>
#include <stdio.h>
#include "ui.h"

bool save_dialog(HWND owner, HBITMAP bmp) {
    wchar_t path[MAX_PATH] = L"";
    PWSTR pics = nullptr;
    // Length check: swprintf_s overflow would end the process; a too-deep Pictures path just isn't preselected.
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics)) && wcslen(pics) < MAX_PATH - 80) {
        swprintf_s(path, L"%s\\Screenshotter", pics);
        CreateDirectoryW(path, nullptr);  // fine if it already exists
    }
    CoTaskMemFree(pics);
    SYSTEMTIME t;
    GetLocalTime(&t);
    size_t n = wcslen(path);  // a full path in lpstrFile makes the dialog open in that folder
    swprintf_s(path + n, MAX_PATH - n, L"%sScreenshot %04d-%02d-%02d %02d-%02d-%02d", n ? L"\\" : L"", t.wYear,
               t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    size_t base = wcslen(path);
    wcscat_s(path, L".png");
    // Name taken (e.g. two saves in one second): suggest "... (n).png" like Explorer, no upper limit.
    auto taken = [&](unsigned long long i) {
        swprintf_s(path + base, MAX_PATH - base, L" (%llu).png", i);
        return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
    };
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) taken(free_suffix(taken));  // leaves that name in path

    OPENFILENAMEW o{sizeof(o)};
    o.hwndOwner = owner;
    o.lpstrFilter = L"PNG image (*.png)\0*.png\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"png";
    o.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&o)) return false;  // cancelled

    static const CLSID kPng = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    gp::Bitmap b(bmp, nullptr);
    if (b.Save(path, &kPng) == gp::Ok) return true;
    MessageBoxW(owner, L"The screenshot could not be saved there. Pick another folder or name.", L"Screenshotter",
                MB_OK | MB_ICONWARNING);
    return false;
}
