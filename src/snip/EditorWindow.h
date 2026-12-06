#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include "core/OcrEngine.h"
#include "snip/Annotations.h"
#include <functional>

namespace lite {

class EditorWindow {
public:
    struct Callbacks {
        std::function<void()> onNewCapture;
        std::function<void(PixelBuffer, POINT)> onPinImage;
        std::function<void()> onClosed;
    };

    static bool Create(HINSTANCE hInst, PixelBuffer image, std::wstring title, Callbacks cb,
                       const std::wstring& verifyOutPng = L"", UINT verifyCloseMs = 0);
    static int ActiveCount() noexcept;

private:
    EditorWindow() = default;
    ~EditorWindow() = default;

    bool Init(HINSTANCE hInst, PixelBuffer image, std::wstring title, Callbacks cb);
    void LayoutUI();
    void FitCanvas();
    void RebuildSourceBitmap();
    void Render();

    PointF ScreenToImage(PointF pt) const;
    PointF ImageToScreen(PointF pt) const;

    void HandleToolCommand(int id);
    bool BakeFinalImage(PixelBuffer& out);
    void CopyToClipboard();
    void QuickSave();
    void SaveAsDialog();
    void OpenFileDialog();
    void RunOcr();
    void ApplyCrop();
    void RotateImage(bool clockwise);
    void FlipImage(bool horizontal);
    void CommitTextInput();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    D2DContext d2d_;
    PixelBuffer sourcePixels_;
    ComPtr<ID2D1Bitmap1> sourceBitmap_;
    AnnotationStore annotations_;
    Callbacks callbacks_;

    // View transform
    float zoom_ = 1.0f;
    PointF pan_{ 0, 0 };
    bool panning_ = false;
    bool spaceDown_ = false;
    POINT lastMouse_{};

    // Active tool & style
    AnnotationTool activeTool_ = AnnotationTool::Arrow;
    ColorF activeColor_ = ColorF::FromHex(0xFF3B30, 1.0f);
    float strokeWidth_ = 3.0f;
    bool beautifyShadow_ = false;

    // Drawing / selection state
    bool drawing_ = false;
    AnnotationItem draftItem_;
    int selectedIdx_ = -1;
    bool draggingSelected_ = false;
    PointF lastDragImgPt_{};

    // Inline text input
    bool textInputActive_ = false;
    PointF textImgPos_{};
    std::wstring textBuffer_;

    // Secondary crop mode
    bool cropMode_ = false;
    bool draggingCrop_ = false;
    RectF cropRect_{};

    // Interactive OCR overlay
    bool ocrActive_ = false;
    OcrResult ocrResult_;
    OcrTier ocrTier_ = OcrTier::Auto;
    std::wstring ocrLang_ = L"zh-Hans-CN";
    int hoveredOcrWord_ = -1;
    bool ocrRedactMode_ = false;

    // UI bars
    std::vector<UIButton> topButtons_;
    std::vector<RectF> colorSwatches_;
    std::vector<ColorF> paletteColors_;
    int hoveredBtn_ = -1;
    int pressedBtn_ = -1;
    PointF mousePos_{};
    ToastState toast_;
    std::wstring verifyOutPng_;
    bool verifyPending_ = false;
};

} // namespace lite
