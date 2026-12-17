#include "snip/ScreenCapture.h"
#include <d3d11.h>
#include <dxgi1_5.h>
#include <dwmapi.h>
#include <cmath>
#include <unordered_map>

namespace lite {

namespace {

// Query active monitors with Windows HDR (Advanced Color) enabled, returning DeviceName -> SDR white linear multiplier
std::unordered_map<std::wstring, float> QueryHdrMonitors() {
    std::unordered_map<std::wstring, float> hdrMap;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || pathCount == 0) {
        return hdrMap;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return hdrMap;
    }
    paths.resize(pathCount);

    for (const auto& p : paths) {
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO adv{};
        adv.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        adv.header.size = sizeof(adv);
        adv.header.adapterId = p.targetInfo.adapterId;
        adv.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&adv.header) != ERROR_SUCCESS || !adv.advancedColorEnabled) {
            continue;
        }

        DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
        srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        srcName.header.size = sizeof(srcName);
        srcName.header.adapterId = p.sourceInfo.adapterId;
        srcName.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS || srcName.viewGdiDeviceName[0] == L'\0') {
            continue;
        }

        float sdrWhiteMult = 1.0f;
        DISPLAYCONFIG_SDR_WHITE_LEVEL sdr{};
        sdr.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        sdr.header.size = sizeof(sdr);
        sdr.header.adapterId = p.targetInfo.adapterId;
        sdr.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&sdr.header) == ERROR_SUCCESS && sdr.SDRWhiteLevel >= 1000) {
            sdrWhiteMult = static_cast<float>(sdr.SDRWhiteLevel) / 1000.0f;
        }
        hdrMap[srcName.viewGdiDeviceName] = sdrWhiteMult;
    }
    return hdrMap;
}

float HalfToFloat(uint16_t h) noexcept {
    uint32_t sign = static_cast<uint32_t>(h >> 15) << 31;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            exp = 127 - 14;
            while ((mant & 0x400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3FFu;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

uint8_t LinearScRgbToSrgbByte(float lin, float invSdrWhiteMult) noexcept {
    float v = lin * invSdrWhiteMult;
    if (!(v > 0.0f)) return 0;
    if (v >= 1.0f) return 255;
    float srgb = (v <= 0.0031308f) ? (12.92f * v) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
    return static_cast<uint8_t>(Clamp(static_cast<int>(std::lround(srgb * 255.0f)), 0, 255));
}

bool CaptureViaDxgiOverlay(
    PixelBuffer& canvas,
    const RECT& vBounds,
    const std::unordered_map<std::wstring, float>& hdrMap,
    bool hdrOnly) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.PutVoid()))) return false;

    bool anyCaptured = false;
    for (UINT ai = 0;; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, adapter.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;

        // Check if adapter has any attached target outputs before creating D3D11 device
        bool hasOutput = false;
        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> out;
            if (adapter->EnumOutputs(oi, out.ReleaseAndGetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(out->GetDesc(&od)) && od.AttachedToDesktop) {
                if (!hdrOnly || hdrMap.find(od.DeviceName) != hdrMap.end()) {
                    hasOutput = true;
                    break;
                }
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

            auto hdrIt = hdrMap.find(od.DeviceName);
            bool isHdrOut = (hdrIt != hdrMap.end());
            if (hdrOnly && !isHdrOut) continue;
            float sdrWhiteMult = isHdrOut ? std::max(1.0f, hdrIt->second) : 1.0f;

            ComPtr<IDXGIOutputDuplication> dup;
            if (isHdrOut) {
                ComPtr<IDXGIOutput5> out5;
                if (SUCCEEDED(out.As(out5)) && out5) {
                    static constexpr DXGI_FORMAT kHdrFormats[3] = {
                        DXGI_FORMAT_R16G16B16A16_FLOAT,
                        DXGI_FORMAT_R10G10B10A2_UNORM,
                        DXGI_FORMAT_B8G8R8A8_UNORM
                    };
                    out5->DuplicateOutput1(dev.Get(), 0, 3, kHdrFormats, dup.ReleaseAndGetAddressOf());
                }
            }
            if (!dup) {
                ComPtr<IDXGIOutput1> out1;
                if (FAILED(out.As(out1))) continue;
                if (FAILED(out1->DuplicateOutput(dev.Get(), dup.ReleaseAndGetAddressOf())) || !dup) continue;
            }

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
                    bool supportedFmt =
                        (td.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                         td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                         td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                         td.Format == DXGI_FORMAT_R10G10B10A2_UNORM);
                    if (supportedFmt) {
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
                                float invWhite = 1.0f / std::max(1.0f, sdrWhiteMult);

                                for (int y = 0; y < h; ++y) {
                                    int dy = dstOffY + y;
                                    if (dy < 0 || dy >= canvas.height) continue;
                                    int x0 = std::max(0, dstOffX);
                                    int x1 = std::min(canvas.width, dstOffX + w);
                                    if (x1 <= x0) continue;
                                    int sx = x0 - dstOffX;
                                    int cnt = x1 - x0;
                                    uint8_t* dstRow = canvas.Row(dy) + x0 * 4;

                                    if (td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                                        const auto* srcHalf = reinterpret_cast<const uint16_t*>(
                                            static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch) + static_cast<size_t>(sx) * 4;
                                        for (int i = 0; i < cnt; ++i) {
                                            float r = HalfToFloat(srcHalf[i * 4 + 0]);
                                            float g = HalfToFloat(srcHalf[i * 4 + 1]);
                                            float b = HalfToFloat(srcHalf[i * 4 + 2]);
                                            dstRow[i * 4 + 0] = LinearScRgbToSrgbByte(b, invWhite);
                                            dstRow[i * 4 + 1] = LinearScRgbToSrgbByte(g, invWhite);
                                            dstRow[i * 4 + 2] = LinearScRgbToSrgbByte(r, invWhite);
                                            dstRow[i * 4 + 3] = 255;
                                        }
                                    } else if (td.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                                        const auto* src32 = reinterpret_cast<const uint32_t*>(
                                            static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch) + sx;
                                        for (int i = 0; i < cnt; ++i) {
                                            uint32_t px = src32[i];
                                            dstRow[i * 4 + 0] = static_cast<uint8_t>((((px >> 20) & 0x3FFu) * 255u + 511u) / 1023u);
                                            dstRow[i * 4 + 1] = static_cast<uint8_t>((((px >> 10) & 0x3FFu) * 255u + 511u) / 1023u);
                                            dstRow[i * 4 + 2] = static_cast<uint8_t>(((px & 0x3FFu) * 255u + 511u) / 1023u);
                                            dstRow[i * 4 + 3] = 255;
                                        }
                                    } else {
                                        const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch + sx * 4;
                                        std::memcpy(dstRow, srcRow, static_cast<size_t>(cnt) * 4);
                                        for (int i = 0; i < cnt; ++i) dstRow[i * 4 + 3] = 255;
                                    }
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
    auto hdrMonitors = QueryHdrMonitors();
    if (ok && outPremul.Valid()) {
        // On Windows HDR monitors, GDI BitBlt washes out highlights; overlay exact scRGB FP16 tone-mapped regions via DXGI
        if (!hdrMonitors.empty()) {
            CaptureViaDxgiOverlay(outPremul, outVirtualBounds, hdrMonitors, true);
        }
        return true;
    }

    // 2. Multi-GPU DXGI Desktop Duplication fallback (for exclusive/DWM-bypass scenarios)
    outPremul.Allocate(vw, vh, true);
    if (CaptureViaDxgiOverlay(outPremul, outVirtualBounds, hdrMonitors, false)) {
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
