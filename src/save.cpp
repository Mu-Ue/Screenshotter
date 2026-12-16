#include "save.h"
#include <commdlg.h>
#include <shlobj.h>
#include <stdio.h>
#include "ui.h"

// Only drive and UNC paths from the dialog. Avoid device namespaces, pipes and alternate streams.
static bool file_path(const wchar_t* path) {
    if (!path || !*path || wcschr(path, L'/')) return false;
    if (path[1] == L':' && path[2] == L'\\')
        return ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) && !wcschr(path + 3, L':');
    if (path[0] != L'\\' || path[1] != L'\\' || wcschr(path, L':')) return false;
    const wchar_t* server = path + 2;
    const wchar_t* end = wcschr(server, L'\\');
    if (!end || end == server || (end == server + 1 && (*server == L'.' || *server == L'?'))) return false;
    const wchar_t* share = end + 1;
    return *share && _wcsnicmp(share, L"pipe\\", 5) != 0 && _wcsnicmp(share, L"mailslot\\", 9) != 0;
}

bool save_png(HBITMAP bmp, const wchar_t* path, bool replace) {
    if (!bmp || !file_path(path)) return false;
    static const CLSID kPng = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    gp::Bitmap b(bmp, nullptr);
    IStream* stream = nullptr;
    if (b.GetLastStatus() != gp::Ok || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
    // Finish encoding before touching the destination. Use the stream's exact length, not GlobalSize's padding.
    STATSTG stat{};
    HGLOBAL memory = nullptr;
    bool ok = b.Save(stream, &kPng) == gp::Ok && SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
              !stat.cbSize.HighPart && stat.cbSize.LowPart && SUCCEEDED(GetHGlobalFromStream(stream, &memory));
    const void* data = ok ? GlobalLock(memory) : nullptr;
    if (data) {
        // Check and write the same exclusive handle. Preserve the existing file's permissions on overwrite.
        HANDLE file = CreateFileW(path, GENERIC_WRITE | (replace ? 0 : DELETE), 0, nullptr,
                                  replace ? OPEN_EXISTING : CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        ok = file != INVALID_HANDLE_VALUE;
        if (ok) {
            BY_HANDLE_FILE_INFORMATION info{};
            DWORD written = 0;
            ok = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
                 info.nNumberOfLinks == 1 && !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                 WriteFile(file, data, stat.cbSize.LowPart, &written, nullptr) && written == stat.cbSize.LowPart &&
                 (!replace || SetEndOfFile(file));
            if (!ok && !replace) {
                FILE_DISPOSITION_INFO discard{TRUE};
                SetFileInformationByHandle(file, FileDispositionInfo, &discard, sizeof(discard));
            }
            CloseHandle(file);
        }
        GlobalUnlock(memory);
    } else {
        ok = false;
    }
    stream->Release();
    return ok;
}

bool save_dialog(HWND owner, HBITMAP bmp) {
    wchar_t path[MAX_PATH] = L"";
    PWSTR pics = nullptr;
    // Length check: swprintf_s overflow would end the process; a too-deep Pictures path just isn't preselected.
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics)) && wcslen(pics) < MAX_PATH - 80) {
        swprintf_s(path, L"%s\\Screenshotter", pics);
        if (!CreateDirectoryW(path, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) path[0] = 0;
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
    auto suffix = [&](unsigned long long i) {
        swprintf_s(path + base, MAX_PATH - base, L" (%llu).png", i);
    };
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        suffix(free_suffix([&](unsigned long long i) {
            suffix(i);
            return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
        }));
    }

    OPENFILENAMEW o{sizeof(o)};
    o.hwndOwner = owner;
    o.lpstrFilter = L"PNG image (*.png)\0*.png\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"png";
    // Our own replace prompt, not OFN_OVERWRITEPROMPT: the dialog's prompt plays a system sound.
    o.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NOTESTFILECREATE;
    bool replace = false;
    for (;;) {
        if (!GetSaveFileNameW(&o)) {
            if (!CommDlgExtendedError()) return false;  // cancelled
            break;
        }
        if (!file_path(path)) break;
        replace = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
        if (!replace || ui_dialog(owner, L"This file already exists. Replace it?", path, TDCBF_YES_BUTTON | TDCBF_NO_BUTTON,
                                  TD_WARNING_ICON) == IDYES) {
            if (save_png(bmp, path, replace)) return true;
            break;
        }
    }

    ui_dialog(owner, L"The screenshot could not be saved there.", L"Pick another folder or name.", TDCBF_OK_BUTTON,
              TD_WARNING_ICON);
    return false;
}
