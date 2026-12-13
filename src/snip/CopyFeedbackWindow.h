#pragma once

#include "core/Common.h"
#include <functional>
#include <string>

namespace lite {

class CopyFeedbackWindow {
public:
    // Displays a non-activating Win11 floating confirmation pill on the cursor's monitor.
    // Click-through (WS_EX_TRANSPARENT) when savedFilePath is empty; clickable to reveal file in Explorer otherwise.
    static bool Show(
        HINSTANCE hInst,
        std::wstring message,
        std::wstring savedFilePath = L"",
        DWORD holdDurationMs = 460,
        std::function<void()> onClosed = nullptr);

    static int ActiveCount() noexcept;

private:
    CopyFeedbackWindow() = default;
    ~CopyFeedbackWindow() = default;

    bool Init(
        HINSTANCE hInst,
        std::wstring message,
        std::wstring savedFilePath,
        DWORD holdDurationMs,
        std::function<void()> onClosed);
    void RenderGdi(HDC hdc, const RECT& rc);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    std::wstring message_;
    std::wstring savedFilePath_;
    ULONGLONG startTick_ = 0;
    DWORD holdMs_ = 460;
    DWORD fadeMs_ = 160;
    BYTE currentAlpha_ = 238;
    bool dark_ = true;
    bool hovered_ = false;
    HFONT font_ = nullptr;
    std::function<void()> onClosed_;
};

} // namespace lite
