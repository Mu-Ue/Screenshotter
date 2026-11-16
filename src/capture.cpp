#include "capture.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

// Kept for the app's lifetime: creating a D3D device costs ~30 ms, so it is made once (prewarmed at startup)
// and recreated only if the GPU changes or resets. The duplication itself is NOT kept: an active duplicator
// makes DWM compose every frame, which can cost fullscreen games their low-latency flip mode.
static ComPtr<IDXGIFactory1> g_factory;
static ComPtr<ID3D11Device> g_dev;
static ComPtr<ID3D11DeviceContext> g_ctx;
static LUID g_devLuid;
// Per capture, released by capture_release() once the overlay is on screen.
static ComPtr<IDXGIOutputDuplication> g_dup;
static ComPtr<ID3D11Texture2D> g_staging;

static HBITMAP dib(int w, int h, void** bits) {
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    return CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, bits, nullptr, 0);
}

// True if a 16x16 grid of samples is all black (RGB 0): the frame carries no image.
static bool blank(const D3D11_MAPPED_SUBRESOURCE& m, const D3D11_TEXTURE2D_DESC& td) {
    for (UINT y = 0; y < 16; y++)
        for (UINT x = 0; x < 16; x++) {
            const DWORD* row = (const DWORD*)((const BYTE*)m.pData + (size_t)(td.Height * y / 16) * m.RowPitch);
            if (row[td.Width * x / 16] & 0x00FFFFFF) return false;
        }
    return true;
}

// The adapter + output showing monitor `mon` (matters on hybrid-GPU laptops).
static bool find_output(HMONITOR mon, ComPtr<IDXGIAdapter1>& ad, ComPtr<IDXGIOutput1>& out) {
    if (!g_factory || !g_factory->IsCurrent()) {  // monitors/GPUs changed: re-enumerate
        g_factory.Reset();
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&g_factory)))) return false;
    }
    for (UINT i = 0; g_factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
        ComPtr<IDXGIOutput> o;
        for (UINT j = 0; ad->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; j++) {
            DXGI_OUTPUT_DESC d;
            o->GetDesc(&d);
            if (d.Monitor != mon) continue;
            // shortcut: rotated monitors use the GDI fallback, add rotation here if needed.
            if (d.Rotation != DXGI_MODE_ROTATION_IDENTITY && d.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) return false;
            return SUCCEEDED(o.As(&out));
        }
    }
    return false;
}

static bool ensure_device(IDXGIAdapter1* ad) {
    DXGI_ADAPTER_DESC1 d;
    ad->GetDesc1(&d);
    if (g_dev && !memcmp(&d.AdapterLuid, &g_devLuid, sizeof(LUID)) && g_dev->GetDeviceRemovedReason() == S_OK) return true;
    g_ctx.Reset();
    g_dev.Reset();
    if (FAILED(D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx)))
        return false;
    g_devLuid = d.AdapterLuid;
    return true;
}

void capture_prewarm() {
    ComPtr<IDXGIAdapter1> ad;
    ComPtr<IDXGIOutput1> out;
    if (find_output(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), ad, out)) ensure_device(ad.Get());
}

void capture_release() {
    g_staging.Reset();
    g_dup.Reset();
}

static HBITMAP capture_dxgi(HMONITOR mon, int w, int h) {
    ComPtr<IDXGIAdapter1> ad;
    ComPtr<IDXGIOutput1> out;
    if (!find_output(mon, ad, out) || !ensure_device(ad.Get())) return nullptr;

    // shortcut: no HDR tonemapping; legacy DuplicateOutput returns SDR-converted BGRA8. Use DuplicateOutput1 + FP16 if needed.
    if (FAILED(out->DuplicateOutput(g_dev.Get(), &g_dup))) {
        g_dev.Reset();  // maybe the cached device went stale: one retry with a fresh one
        if (!ensure_device(ad.Get()) || FAILED(out->DuplicateOutput(g_dev.Get(), &g_dup))) return nullptr;
    }

    // Copy every frame we get. A frame with LastPresentTime == 0 is a cursor-only update, so briefly wait
    // for a real one, but keep the copy we have: on a static screen (paused game) no new frame ever comes.
    D3D11_TEXTURE2D_DESC td{};
    D3D11_MAPPED_SUBRESOURCE m{};
    bool mapped = false, blankCopy = false;  // blankCopy: what's in g_staging is a known-blank frame
    for (int k = 0; k < 4; k++) {
        DXGI_OUTDUPL_FRAME_INFO fi;
        ComPtr<IDXGIResource> res;
        if (FAILED(g_dup->AcquireNextFrame(k ? 50 : 500, &fi, &res))) break;
        ComPtr<ID3D11Texture2D> tex;
        res.As(&tex);
        if (!g_staging) {
            tex->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.MiscFlags = 0;
            td.MipLevels = td.ArraySize = 1;
            td.SampleDesc = {1, 0};
            if (td.Format != DXGI_FORMAT_B8G8R8A8_UNORM || FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_staging))) {
                g_dup->ReleaseFrame();
                capture_release();
                return nullptr;
            }
        }
        g_ctx->CopyResource(g_staging.Get(), tex.Get());
        g_dup->ReleaseFrame();
        blankCopy = false;
        if (fi.LastPresentTime.QuadPart) break;
        // A "cursor-only" first frame still holds the whole current desktop on almost all drivers: use it
        // instead of waiting up to a refresh for the next desktop update. Some drivers hand out a blank one.
        if (SUCCEEDED(g_ctx->Map(g_staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
            if (!blank(m, td)) { mapped = true; break; }
            g_ctx->Unmap(g_staging.Get(), 0);
            blankCopy = true;
        }
    }
    // Only a blank frame (static screen, no real frame came): GDI gives a real image instead of black.
    if (!g_staging || blankCopy) { capture_release(); return nullptr; }

    if (!mapped && FAILED(g_ctx->Map(g_staging.Get(), 0, D3D11_MAP_READ, 0, &m))) { capture_release(); return nullptr; }
    void* bits;
    HBITMAP b = dib(w, h, &bits);
    if (b) {
        int rowBytes = min(w, (int)td.Width) * 4, rows = min(h, (int)td.Height);
        for (int y = 0; y < rows; y++)
            memcpy((BYTE*)bits + (size_t)y * w * 4, (BYTE*)m.pData + (size_t)y * m.RowPitch, rowBytes);
    }
    g_ctx->Unmap(g_staging.Get(), 0);
    return b;  // g_dup/g_staging stay until capture_release(), off the latency path
}

static HBITMAP capture_gdi(RECT r, int w, int h) {
    void* bits;
    HBITMAP b = dib(w, h, &bits);
    if (!b) return nullptr;
    HDC s = GetDC(nullptr), m = CreateCompatibleDC(s);
    HGDIOBJ o = SelectObject(m, b);
    BitBlt(m, 0, 0, w, h, s, r.left, r.top, SRCCOPY | CAPTUREBLT);
    SelectObject(m, o);
    DeleteDC(m);
    ReleaseDC(nullptr, s);
    return b;
}

HBITMAP capture(HMONITOR mon, RECT r) {
    int w = r.right - r.left, h = r.bottom - r.top;
    HBITMAP b = capture_dxgi(mon, w, h);
    return b ? b : capture_gdi(r, w, h);
}
