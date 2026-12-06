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

} // namespace lite
