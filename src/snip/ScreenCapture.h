#pragma once

#include "core/Common.h"
#include <vector>

namespace lite {

struct WindowSnapRect {
    HWND hwnd = nullptr;
    RECT rect{};
    std::wstring title;
};

class ScreenCapture {
public:
    // Captures entire virtual desktop (multi-monitor, multi-GPU DXGI Duplication with GDI BitBlt fallback)
    // Output is premultiplied BGRA (opaque alpha=255)
    static bool CaptureVirtualDesktop(PixelBuffer& outPremul, RECT& outVirtualBounds);

    // Fast capture of an arbitrary screen rectangle (used by recorder and quick grabs)
    static bool CaptureRectGdi(const RECT& screenRect, PixelBuffer& outPremul, bool includeCursor = false);

    // Enumerates visible top-level windows in Z-order (front-to-back) using DWM extended frame bounds
    static std::vector<WindowSnapRect> EnumVisibleWindows(HWND excludeHwnd = nullptr);
};

// Reusable zero-allocation-per-frame GDI rectangle capturer for smooth 30-60fps recording
class GdiRectCapturer {
public:
    GdiRectCapturer() = default;
    ~GdiRectCapturer() { Reset(); }

    GdiRectCapturer(const GdiRectCapturer&) = delete;
    GdiRectCapturer& operator=(const GdiRectCapturer&) = delete;

    bool Initialize(const RECT& screenRect);
    bool Capture(PixelBuffer& reuseBuf, bool includeCursor);
    void Reset();

private:
    RECT rect_{};
    int width_ = 0;
    int height_ = 0;
    HDC hdcScreen_ = nullptr;
    HDC hdcMem_ = nullptr;
    HBITMAP hBmp_ = nullptr;
    HGDIOBJ oldObj_ = nullptr;
    void* bits_ = nullptr;
};

} // namespace lite
