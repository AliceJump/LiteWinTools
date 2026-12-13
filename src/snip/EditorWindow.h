#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include "core/OcrEngine.h"
#include "snip/Annotations.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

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
    struct ImageUndoState {
        PixelBuffer pixels;
        std::vector<AnnotationItem> items;
    };

    EditorWindow() = default;
    ~EditorWindow() = default;

    bool Init(HINSTANCE hInst, PixelBuffer image, std::wstring title, Callbacks cb);
    void EnsureDeviceResources();
    void LayoutUI();
    void FitCanvas();
    void RebuildSourceBitmap();
    void Render();

    PointF ScreenToImage(PointF pt) const;
    PointF ImageToScreen(PointF pt) const;

    void PushImageUndoState();
    bool CanUndoAny() const noexcept { return annotations_.CanUndo() || !imgUndoStack_.empty(); }
    bool CanRedoAny() const noexcept { return annotations_.CanRedo() || !imgRedoStack_.empty(); }

    void HandleToolCommand(int id);
    void PersistStyleSettings();
    void AdjustActiveToolSize(int steps);
    bool BakeFinalImage(PixelBuffer& out);
    void CopyToClipboard();
    void QuickSave();
    void SaveAsDialog();
    void OpenFileDialog();
    void CancelOcrWorker();
    void RunOcr();
    void ApplyCrop();
    void RotateImage(bool clockwise);
    void FlipImage(bool horizontal);
    void BeginTextInput(PointF imgPt);
    void CommitTextInput();
    void CancelTextInput();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    D2DContext d2d_;
    uint64_t bitmapGen_ = 0;
    PixelBuffer sourcePixels_;
    ComPtr<ID2D1Bitmap1> sourceBitmap_;
    AnnotationStore annotations_;
    std::vector<ImageUndoState> imgUndoStack_;
    std::vector<ImageUndoState> imgRedoStack_;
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
    float fontSize_ = 20.0f;
    bool beautifyShadow_ = false;

    // Drawing / selection state
    bool drawing_ = false;
    AnnotationItem draftItem_;
    int selectedIdx_ = -1;
    bool draggingSelected_ = false;
    bool dragSnapshotPushed_ = false;
    PointF lastDragImgPt_{};

    // Native IME inline text input
    HWND textEditHwnd_ = nullptr;
    HFONT textEditFont_ = nullptr;
    HBRUSH textEditBg_ = nullptr;
    WNDPROC origTextEditProc_ = nullptr;
    PointF textImgPos_{};

    // Secondary crop mode
    bool cropMode_ = false;
    bool draggingCrop_ = false;
    RectF cropRect_{};

    // Interactive OCR overlay (async)
    bool ocrActive_ = false;
    OcrResult ocrResult_;
    OcrTier ocrTier_ = OcrTier::Auto;
    std::wstring ocrLang_ = L"zh-Hans-CN";
    int hoveredOcrWord_ = -1;
    bool ocrRedactMode_ = false;
    std::atomic<bool> ocrCancel_{ false };
    uint64_t ocrJobSeq_ = 0;
    std::mutex ocrMutex_;
    OcrResult pendingOcrResult_;
    uint64_t pendingOcrSeq_ = 0;
    std::thread ocrThread_;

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
