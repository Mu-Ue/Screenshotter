#include "capture.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

static HBITMAP dib(int w, int h, void** bits) {
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    return CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, bits, nullptr, 0);
}

static HBITMAP capture_dxgi(HMONITOR mon, int w, int h) {
    ComPtr<IDXGIFactory1> f;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return nullptr;

    // Find the adapter that owns this monitor (matters on hybrid-GPU laptops).
    ComPtr<IDXGIAdapter1> ad;
    ComPtr<IDXGIOutput1> out;
    for (UINT i = 0; !out && f->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
        ComPtr<IDXGIOutput> o;
        for (UINT j = 0; ad->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; j++) {
            DXGI_OUTPUT_DESC d;
            o->GetDesc(&d);
            if (d.Monitor != mon) continue;
            // shortcut: rotated monitors use the GDI fallback, add rotation here if needed.
            if (d.Rotation != DXGI_MODE_ROTATION_IDENTITY && d.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) return nullptr;
            o.As(&out);
            break;
        }
    }
    if (!out) return nullptr;

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(D3D11CreateDevice(ad.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return nullptr;

    // shortcut: no HDR tonemapping; legacy DuplicateOutput returns SDR-converted BGRA8. Use DuplicateOutput1 + FP16 if needed.
    ComPtr<IDXGIOutputDuplication> dup;
    if (FAILED(out->DuplicateOutput(dev.Get(), &dup))) return nullptr;

    // Copy every frame we get. A frame with LastPresentTime == 0 is a cursor-only update, so briefly wait
    // for a real one, but keep the copy we have: on a static screen (paused game) no new frame ever comes.
    D3D11_TEXTURE2D_DESC td{};
    ComPtr<ID3D11Texture2D> st;
    for (int k = 0; k < 4; k++) {
        DXGI_OUTDUPL_FRAME_INFO fi;
        ComPtr<IDXGIResource> res;
        if (FAILED(dup->AcquireNextFrame(k ? 50 : 500, &fi, &res))) break;
        ComPtr<ID3D11Texture2D> tex;
        res.As(&tex);
        if (!st) {
            tex->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.MiscFlags = 0;
            td.MipLevels = td.ArraySize = 1;
            td.SampleDesc = {1, 0};
            if (td.Format != DXGI_FORMAT_B8G8R8A8_UNORM || FAILED(dev->CreateTexture2D(&td, nullptr, &st))) {
                dup->ReleaseFrame();
                return nullptr;
            }
        }
        ctx->CopyResource(st.Get(), tex.Get());
        dup->ReleaseFrame();
        if (fi.LastPresentTime.QuadPart) break;
    }
    if (!st) return nullptr;

    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return nullptr;
    void* bits;
    HBITMAP b = dib(w, h, &bits);
    if (b) {
        int rowBytes = min(w, (int)td.Width) * 4, rows = min(h, (int)td.Height);
        for (int y = 0; y < rows; y++)
            memcpy((BYTE*)bits + (size_t)y * w * 4, (BYTE*)m.pData + (size_t)y * m.RowPitch, rowBytes);
    }
    ctx->Unmap(st.Get(), 0);
    return b;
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
