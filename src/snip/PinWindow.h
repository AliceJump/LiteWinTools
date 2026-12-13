#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include "core/OcrEngine.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

namespace lite {

class PinWindow {
public:
    static constexpr UINT WM_APP_PIN_UNLOCK_GHOST = WM_APP + 33;

    static bool Create(
        HINSTANCE hInst,
        PixelBuffer image,
        POINT screenPos,
        std::function<void(PixelBuffer)> onOpenEditor = nullptr,
        std::function<void()> onClosed = nullptr);

    static int ActiveCount() noexcept;
    static void CloseAll();
    static int UnlockAllGhostWindows() noexcept;

private:
    PinWindow() = default;
    ~PinWindow() = default;

    bool Init(HINSTANCE hInst, PixelBuffer image, POINT screenPos);
    void EnsureDeviceResources();
    void LayoutMicroBar();
    void Render();
    void ShowContextMenu(POINT ptScreen);
    void UpdateWindowSize();
    void SetGhostMode(bool enable);
    void UpdateGhostAltOverride();
    void CopyPixelColorAtCursor(bool asRgbFunc);
    void CancelOcrWorker();
    void RunOcrAndCopy();
    void SaveImageDialog();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    D2DContext d2d_;
    uint64_t bitmapGen_ = 0;
    PixelBuffer pixels_;
    ComPtr<ID2D1Bitmap1> bitmap_;
    float scale_ = 1.0f;
    BYTE opacity_ = 255;
    BYTE preGhostOpacity_ = 255;
    bool ghostMode_ = false;
    bool altOverrideActive_ = false;
    bool collapsed_ = false;
    bool hovered_ = false;
    bool dragging_ = false;
    POINT dragOffset_{};
    PointF cursorClient_{};
    std::vector<UIButton> microButtons_;
    int hoveredMicroBtn_ = -1;
    int pressedMicroBtn_ = -1;
    ToastState toast_;
    std::function<void(PixelBuffer)> onOpenEditor_;
    std::function<void()> onClosed_;

    std::atomic<bool> ocrCancel_{ false };
    std::mutex ocrMutex_;
    OcrResult pendingOcr_;
    std::thread ocrThread_;
};

} // namespace lite
