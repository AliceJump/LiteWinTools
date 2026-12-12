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
    static bool Create(
        HINSTANCE hInst,
        PixelBuffer image,
        POINT screenPos,
        std::function<void(PixelBuffer)> onOpenEditor = nullptr,
        std::function<void()> onClosed = nullptr);

    static int ActiveCount() noexcept;
    static void CloseAll();

private:
    PinWindow() = default;
    ~PinWindow() = default;

    bool Init(HINSTANCE hInst, PixelBuffer image, POINT screenPos);
    void EnsureDeviceResources();
    void Render();
    void ShowContextMenu(POINT ptScreen);
    void UpdateWindowSize();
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
    bool collapsed_ = false;
    bool hovered_ = false;
    bool dragging_ = false;
    POINT dragOffset_{};
    ToastState toast_;
    std::function<void(PixelBuffer)> onOpenEditor_;
    std::function<void()> onClosed_;

    std::atomic<bool> ocrCancel_{ false };
    std::mutex ocrMutex_;
    OcrResult pendingOcr_;
    std::thread ocrThread_;
};

} // namespace lite
