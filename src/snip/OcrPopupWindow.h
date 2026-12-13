#pragma once

#include "core/Common.h"
#include "core/OcrEngine.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

namespace lite {

class OcrPopupWindow {
public:
    static bool Create(HINSTANCE hInst, PixelBuffer image, std::function<void()> onClosed);
    static int ActiveCount() noexcept;

private:
    OcrPopupWindow() = default;
    ~OcrPopupWindow() = default;

    bool Init(HINSTANCE hInst, PixelBuffer image, std::function<void()> onClosed);
    void LayoutControls();
    void RecreateFonts(float dpi);
    void SetButtonsEnabled(bool enabled);
    void CancelOcrWorker();
    void RunTier(OcrTier tier);
    void UpdateUiFromResult();
    void ApplyThemeBrushes();
    void OpenConfigIni();
    void MergeLinesAndCopy();
    void CopyAllAndClose();
    void DrawSourcePreview(HDC hdc);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HWND editHwnd_ = nullptr;
    HWND statusHwnd_ = nullptr;
    HWND btnTierA_ = nullptr;
    HWND btnTierB_ = nullptr;
    HWND btnTierD_ = nullptr;
    HWND btnCopy_ = nullptr;
    HWND btnMerge_ = nullptr;
    HWND btnPreview_ = nullptr;
    HWND btnConfig_ = nullptr;
    HWND btnClose_ = nullptr;

    HFONT uiFont_ = nullptr;
    HFONT monoFont_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    bool dark_ = true;
    bool showPreview_ = true;
    RECT previewRect_{};
    PixelBuffer previewStraight_;

    WNDPROC origEditProc_ = nullptr;
    PixelBuffer image_;
    OcrResult lastResult_;
    std::function<void()> onClosed_;

    std::atomic<bool> ocrCancel_{ false };
    uint64_t ocrJobSeq_ = 0;
    std::mutex ocrMutex_;
    OcrResult pendingResult_;
    uint64_t pendingSeq_ = 0;
    std::thread ocrThread_;
};

} // namespace lite
