#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include "core/OcrEngine.h"
#include "snip/ScreenCapture.h"
#include "snip/Annotations.h"
#include <functional>

namespace lite {

enum class CaptureMode {
    Rect,
    Window,
    Lasso,
    Ocr,
    Record,
    Fullscreen,
    CurrentMonitor
};

struct OverlayResult {
    enum class Action {
        Cancelled,
        CopiedOrSaved,
        OpenEditor,
        PinToScreen,
        OpenOcrPopup,
        StartRecord,
        DelayRetry
    };
    Action action = Action::Cancelled;
    PixelBuffer image;
    RECT screenRect{};
    int delaySeconds = 0;
    bool copiedToClipboard = false;
    int outWidth = 0;
    int outHeight = 0;
    std::wstring savedFilePath;
};

class OverlayWindow {
public:
    static bool RunModal(
        HINSTANCE hInst,
        CaptureMode initialMode,
        OverlayResult& outResult);

private:
    OverlayWindow() = default;
    ~OverlayWindow() = default;

    bool Init(HINSTANCE hInst, CaptureMode initialMode);
    void EnsureDeviceResources();
    RectF GetMonitorClientRect(PointF clientPt) const;
    float GetMonitorDpi(PointF clientPt) const;
    void LayoutModeBar();
    void LayoutActionBar();
    void StepAdaptiveAnimations();
    void Render();
    void DrawDimensionBadge(const RectF& targetRect, const AdaptiveSurfaceTokens& tok, float dpi);
    void DrawMagnifier(const AdaptiveSurfaceTokens& tok, float dpi);
    void DrawSelectionHandles(const AdaptiveSurfaceTokens& tok, float dpi);

    int HitTestHandle(PointF pt) const;
    void UpdateHoveredWindow(PointF pt);
    void BeginInlineText(PointF pos);
    void CommitInlineText();
    void CancelInlineText();
    bool BakeSelected(PixelBuffer& out, bool applyBeautify = false);
    void PersistStyleSettings();
    void AdjustActiveToolSize(int steps);
    void ExecuteAction(int cmd);
    void Finish(OverlayResult::Action act);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    D2DContext d2d_;
    uint64_t bitmapGen_ = 0;
    RECT virtualBounds_{};
    PixelBuffer desktopPixels_;
    ComPtr<ID2D1Bitmap1> desktopBitmap_;
    ComPtr<ID2D1Bitmap1> blurredDesktopBitmap_;
    ComPtr<ID2D1BitmapBrush> blurredDesktopBrush_;
    AdaptiveState adpSel_;
    AdaptiveState adpModeBar_;
    AdaptiveState adpActionBar_;
    AdaptiveState adpStyleBar_;
    SpringPill modePill_;
    SpringPill actionPill_;
    ULONGLONG lastAnimTick_ = 0;
    float marqueePhase_ = 0.15f;
    float shockAge_ = 999.0f;
    bool animMoving_ = false;
    std::vector<WindowSnapRect> windows_;

    CaptureMode mode_ = CaptureMode::Rect;
    bool hasSelection_ = false;
    bool draggingSelection_ = false;
    bool movingSelection_ = false;
    int activeHandle_ = -1; // 0..7 corners/edges
    RectF selection_{};
    RectF hoveredWinRect_{};
    PointF dragStart_{};
    RectF dragOrigSel_{};

    // Lasso mode
    bool drawingLasso_ = false;
    std::vector<PointF> lassoPoints_;
    std::vector<PointF> dragOrigLasso_;

    // Inline annotations inside overlay
    AnnotationStore annotations_;
    AnnotationTool activeTool_ = AnnotationTool::None;
    ColorF activeColor_ = ColorF::FromHex(0xFF3B30, 1.0f);
    float strokeWidth_ = 3.0f;
    float fontSize_ = 20.0f;
    bool drawingAnno_ = false;
    AnnotationItem draftAnno_;
    HWND textEditHwnd_ = nullptr;
    HFONT textEditFont_ = nullptr;
    HBRUSH textEditBg_ = nullptr;
    WNDPROC origTextEditProc_ = nullptr;
    PointF textPos_{};

    // Floating UI bars
    RectF modeBarRect_{};
    std::vector<UIButton> modeButtons_;
    RectF actionBarRect_{};
    std::vector<UIButton> actionButtons_;
    RectF styleBarRect_{};
    std::vector<RectF> colorSwatches_;
    std::vector<ColorF> paletteColors_;

    int hoveredModeBtn_ = -1;
    int hoveredActionBtn_ = -1;
    int pressedBtn_ = -1;
    bool pressedIsMode_ = false;
    PointF cursorPos_{};
    ToastState toast_;

    bool done_ = false;
    bool instantCopyOnRelease_ = true;
    OverlayResult result_{};
};

} // namespace lite
