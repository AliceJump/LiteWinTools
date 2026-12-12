#include "snip/ScreenCapture.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>

namespace lite {

namespace {

bool CaptureViaDxgiOverlay(PixelBuffer& canvas, const RECT& vBounds) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.PutVoid()))) return false;

    bool anyCaptured = false;
    for (UINT ai = 0;; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, adapter.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;

        // Check if adapter has any attached desktop outputs before creating D3D11 device
        bool hasOutput = false;
        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> out;
            if (adapter->EnumOutputs(oi, out.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(out->GetDesc(&od)) && od.AttachedToDesktop) {
                hasOutput = true;
                break;
            }
        }
        if (!hasOutput) continue;

        ComPtr<ID3D11Device> dev;
        ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL fl{};
        if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION, dev.ReleaseAndGetAddressOf(), &fl, ctx.ReleaseAndGetAddressOf()))) {
            continue;
        }

        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> out;
            if (adapter->EnumOutputs(oi, out.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (FAILED(out->GetDesc(&od)) || !od.AttachedToDesktop) continue;

            ComPtr<IDXGIOutput1> out1;
            if (FAILED(out.As(out1))) continue;

            ComPtr<IDXGIOutputDuplication> dup;
            if (FAILED(out1->DuplicateOutput(dev.Get(), dup.ReleaseAndGetAddressOf())) || !dup) continue;

            ComPtr<IDXGIResource> res;
            DXGI_OUTDUPL_FRAME_INFO info{};
            HRESULT hr = E_FAIL;
            // Quick 2 attempts (40ms total max) so static desktops don't stall capture
            for (int attempt = 0; attempt < 2; ++attempt) {
                hr = dup->AcquireNextFrame(25, &info, res.ReleaseAndGetAddressOf());
                if (SUCCEEDED(hr)) {
                    if (info.LastPresentTime.QuadPart != 0 || attempt == 1) break;
                    res.Reset();
                    dup->ReleaseFrame();
                } else if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
                    break;
                }
            }

            if (SUCCEEDED(hr) && res) {
                ComPtr<ID3D11Texture2D> tex;
                if (SUCCEEDED(res.As(tex))) {
                    D3D11_TEXTURE2D_DESC td{};
                    tex->GetDesc(&td);
                    if (td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
                        D3D11_TEXTURE2D_DESC sd = td;
                        sd.Usage = D3D11_USAGE_STAGING;
                        sd.BindFlags = 0;
                        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                        sd.MiscFlags = 0;
                        ComPtr<ID3D11Texture2D> staging;
                        if (SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, staging.ReleaseAndGetAddressOf()))) {
                            ctx->CopyResource(staging.Get(), tex.Get());
                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            if (SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                                int dstOffX = od.DesktopCoordinates.left - vBounds.left;
                                int dstOffY = od.DesktopCoordinates.top - vBounds.top;
                                int w = static_cast<int>(td.Width);
                                int h = static_cast<int>(td.Height);
                                for (int y = 0; y < h; ++y) {
                                    int dy = dstOffY + y;
                                    if (dy < 0 || dy >= canvas.height) continue;
                                    int x0 = std::max(0, dstOffX);
                                    int x1 = std::min(canvas.width, dstOffX + w);
                                    if (x1 <= x0) continue;
                                    int sx = x0 - dstOffX;
                                    const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch + sx * 4;
                                    uint8_t* dstRow = canvas.Row(dy) + x0 * 4;
                                    int cnt = x1 - x0;
                                    std::memcpy(dstRow, srcRow, static_cast<size_t>(cnt) * 4);
                                    for (int i = 0; i < cnt; ++i) dstRow[i * 4 + 3] = 255;
                                }
                                ctx->Unmap(staging.Get(), 0);
                                anyCaptured = true;
                            }
                        }
                    }
                }
                res.Reset();
                dup->ReleaseFrame();
            }
        }
    }
    return anyCaptured;
}

} // namespace

bool ScreenCapture::CaptureRectGdi(const RECT& screenRect, PixelBuffer& outPremul, bool includeCursor) {
    int w = screenRect.right - screenRect.left;
    int h = screenRect.bottom - screenRect.top;
    if (w <= 0 || h <= 0) return false;

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return false;
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp || !bits) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(hdcMem, hBmp);
    BOOL ok = BitBlt(hdcMem, 0, 0, w, h, hdcScreen, screenRect.left, screenRect.top, SRCCOPY | CAPTUREBLT);

    if (ok && includeCursor) {
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
            ICONINFO ii{};
            if (GetIconInfo(ci.hCursor, &ii)) {
                int cx = ci.ptScreenPos.x - screenRect.left - static_cast<int>(ii.xHotspot);
                int cy = ci.ptScreenPos.y - screenRect.top - static_cast<int>(ii.yHotspot);
                DrawIconEx(hdcMem, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                if (ii.hbmMask) DeleteObject(ii.hbmMask);
                if (ii.hbmColor) DeleteObject(ii.hbmColor);
            }
        }
    }

    if (ok) {
        outPremul.Allocate(w, h, true);
        std::memcpy(outPremul.pixels.data(), bits, outPremul.pixels.size());
        outPremul.EnsureOpaqueAlpha();
    }

    SelectObject(hdcMem, oldObj);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
    return ok != FALSE;
}

bool ScreenCapture::CaptureVirtualDesktop(PixelBuffer& outPremul, RECT& outVirtualBounds) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        vx = 0; vy = 0;
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
    }
    outVirtualBounds = { vx, vy, vx + vw, vy + vh };

    // 1. Ultra-fast low-memory DWM-composited GDI capture across entire virtual desktop
    bool ok = CaptureRectGdi(outVirtualBounds, outPremul, false);
    if (ok && outPremul.Valid()) {
        return true;
    }

    // 2. Multi-GPU DXGI Desktop Duplication fallback (for exclusive/DWM-bypass scenarios)
    outPremul.Allocate(vw, vh, true);
    if (CaptureViaDxgiOverlay(outPremul, outVirtualBounds)) {
        return true;
    }
    return false;
}

std::vector<WindowSnapRect> ScreenCapture::EnumVisibleWindows(HWND excludeHwnd) {
    struct EnumCtx {
        HWND exclude;
        std::vector<WindowSnapRect> list;
    } ctx{ excludeHwnd, {} };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        if (hwnd == c->exclude || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0)
            return TRUE;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TRANSPARENT) return TRUE;

        // Ignore zero-alpha layered windows
        if (exStyle & WS_EX_LAYERED) {
            BYTE alpha = 255;
            DWORD flags = 0;
            if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 8)
                return TRUE;
        }

        RECT rc{};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
            if (!GetWindowRect(hwnd, &rc)) return TRUE;
        }
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 16 || h < 16) return TRUE;

        wchar_t cls[64]{};
        GetClassNameW(hwnd, cls, 64);
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
            // Skip invisible desktop shell hosts unless they actually represent taskbar etc.
            if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) return TRUE;
        }

        wchar_t title[128]{};
        GetWindowTextW(hwnd, title, 128);
        c->list.push_back({ hwnd, rc, title });
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.list;
}

bool GdiRectCapturer::Initialize(const RECT& screenRect) {
    Reset();
    int w = screenRect.right - screenRect.left;
    int h = screenRect.bottom - screenRect.top;
    if (w <= 0 || h <= 0) return false;

    hdcScreen_ = GetDC(nullptr);
    if (!hdcScreen_) return false;
    hdcMem_ = CreateCompatibleDC(hdcScreen_);
    if (!hdcMem_) { Reset(); return false; }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hBmp_ = CreateDIBSection(hdcScreen_, &bmi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (!hBmp_ || !bits_) { Reset(); return false; }

    oldObj_ = SelectObject(hdcMem_, hBmp_);
    rect_ = screenRect;
    width_ = w;
    height_ = h;
    return true;
}

bool GdiRectCapturer::Capture(PixelBuffer& reuseBuf, bool includeCursor) {
    if (!hdcMem_ || !hdcScreen_ || !bits_ || width_ <= 0 || height_ <= 0) return false;
    BOOL ok = BitBlt(hdcMem_, 0, 0, width_, height_, hdcScreen_, rect_.left, rect_.top, SRCCOPY | CAPTUREBLT);
    if (!ok) return false;

    if (includeCursor) {
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
            ICONINFO ii{};
            if (GetIconInfo(ci.hCursor, &ii)) {
                int cx = ci.ptScreenPos.x - rect_.left - static_cast<int>(ii.xHotspot);
                int cy = ci.ptScreenPos.y - rect_.top - static_cast<int>(ii.yHotspot);
                DrawIconEx(hdcMem_, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                if (ii.hbmMask) DeleteObject(ii.hbmMask);
                if (ii.hbmColor) DeleteObject(ii.hbmColor);
            }
        }
    }

    if (reuseBuf.width != width_ || reuseBuf.height != height_ || !reuseBuf.Valid()) {
        reuseBuf.Allocate(width_, height_, true);
    }
    if (!reuseBuf.Valid()) return false;
    std::memcpy(reuseBuf.pixels.data(), bits_, static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4);
    reuseBuf.EnsureOpaqueAlpha();
    return true;
}

void GdiRectCapturer::Reset() {
    if (hdcMem_ && oldObj_) SelectObject(hdcMem_, oldObj_);
    if (hBmp_) DeleteObject(hBmp_);
    if (hdcMem_) DeleteDC(hdcMem_);
    if (hdcScreen_) ReleaseDC(nullptr, hdcScreen_);
    hdcScreen_ = nullptr;
    hdcMem_ = nullptr;
    hBmp_ = nullptr;
    oldObj_ = nullptr;
    bits_ = nullptr;
    width_ = height_ = 0;
}

} // namespace lite
