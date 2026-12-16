#pragma once
// Ctrl+S: Save As dialog, opening in Pictures\Screenshotter, writes the bitmap as PNG.
#include <windows.h>

// True when the file was written; false when cancelled or it failed (the user was told).
bool save_dialog(HWND owner, HBITMAP bmp);

// Writes a PNG to an absolute file path. replace requires an existing, confirmed target.
bool save_png(HBITMAP bmp, const wchar_t* path, bool replace);

// Smallest free " (n)" suffix after a run of taken ones (n >= 2), in ~2*log2(n) calls of taken(n).
// Exact-name lookups are O(log n) in the NTFS index, so this never scans the folder. Gaps may yield a
// lower free n; any free n is fine. Stops at 2^63 (more files than NTFS can hold; overwrite prompt follows).
template <class F> unsigned long long free_suffix(F taken) {
    unsigned long long lo = 1, hi = 2;  // invariant: lo taken (1 = the plain name), hi the candidate
    while (taken(hi)) {
        if (hi >> 63) return hi;
        lo = hi;
        hi *= 2;
    }
    while (hi - lo > 1) {
        unsigned long long m = lo + (hi - lo) / 2;
        (taken(m) ? lo : hi) = m;
    }
    return hi;
}
