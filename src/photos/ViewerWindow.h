#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include "core/OcrEngine.h"
#include "core/Settings.h"
#include "photos/FolderScanner.h"
#include "photos/ImagePipeline.h"
#include "photos/FilmstripBar.h"
#include "photos/InfoPanel.h"
#include <d2d1svg.h>
#include <atomic>
#include <mutex>
#include <thread>

namespace lite {

class ViewerWindow {
public:
    bool Create(HINSTANCE hInst, const std::wstring& initialPath = L"");
    int RunMessageLoop();
    HWND Hwnd() const noexcept { return hwnd_; }
    void ConfigureVerifyMode(const std::wstring& outPng, UINT closeMs, bool openInfo, bool openEdit, bool openCompare = false);

private:
    void EnsureDeviceResources();
    void InvalidateColorChain() noexcept { colorChainDirty_ = true; cachedColorChain_ = {}; }
    bool ConfirmDiscardEdits();
    void LoadPath(const std::wstring& path);
    void LoadFromClipboard();
    void LoadCurrentEntry();
    void UploadCurrentFrameGpu();
    void RebuildSvgDoc();
    void RebuildCompareSvgDoc();
    void LoadCompareSecondImage(const std::wstring& explicitPath = L"");
    void PickCompareImageDialog();

    void LayoutUI();
    RectF GetViewportRect() const;
    RectF GetImageScreenRect(int orientedW, int orientedH) const;
    float ComputeFitZoom() const;
    void FitToWindow(bool animate = false);
    void ZoomToActual(bool animate = false);
    void StartViewTween(float targetZoom, PointF targetPan);
    void StopViewTween() noexcept;
    void TickViewTween();
    void ZoomAtPoint(float factor, PointF screenPt);
    void Navigate(int delta);
    void StepAnimFrame(int delta);
    void UpdateAnimTimer();
    void LaunchSiblingLiteSnip(bool pinMode);

    void Render();
    void RenderSingleImage(const RectF& vp, const ThemePalette& pal, float dpi);
    void RenderCompareImages(const RectF& vp, const ThemePalette& pal, float dpi);
    void RenderMinimap(const RectF& vp, const RectF& imgRc, const ThemePalette& pal, float dpi);
    void RenderEditPanel(const RectF& panelRc, const ThemePalette& pal, float dpi);
    void RenderAnimBar(const RectF& vp, const ThemePalette& pal, float dpi);

    void HandleCommand(int cmd);
    void ShowContextMenu(POINT ptScreen);
    void OpenFileDialog();
    void SaveEdited(bool saveAsCopy, int resizeW = 0, int resizeH = 0);
    void ExportCurrentFramePng();
    void DeleteCurrentToRecycleBin();
    void SetAsDesktopWallpaper();
    void ToggleFullscreen();
    void ToggleSlideshow();
    void CancelOcrWorker();
    void RunOcr(bool forceReRun = false);
    void ApplyCropAspect(float aspect);

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    D2DContext d2d_;
    uint64_t gpuGen_ = 0;
    PhotosSettings settings_;
    FolderScanner scanner_;
    FilmstripBar filmstrip_;

    // Current image & GPU assets
    std::shared_ptr<DecodedImage> currentImg_;
    ComPtr<ID2D1Bitmap1> currentBmp_;
    ComPtr<ID2D1SvgDocument> svgDoc_;
    ImagePipeline::EffectChain cachedColorChain_;
    bool colorChainDirty_ = true;
    ImageHistogram currentHist_;
    int currentFrameIdx_ = 0;
    bool animPlaying_ = true;
    float animSpeed_ = 1.0f;

    // Compare mode second image & wipe slider
    bool compareMode_ = false;
    bool compareWipeMode_ = true; // true = superimposed wipe slider, false = side-by-side split
    float wipeRatio_ = 0.5f;
    bool draggingWipe_ = false;
    bool compareFlipHold_ = false;
    RectF comparePillRect_{};
    std::wstring compareCustomPath_;
    std::shared_ptr<DecodedImage> compareImg_;
    ComPtr<ID2D1Bitmap1> compareBmp_;
    ComPtr<ID2D1SvgDocument> compareSvgDoc_;

    // Viewport camera & micro-animations (0% CPU when settled)
    float zoom_ = 1.0f;
    bool fitMode_ = true;
    PointF pan_{ 0.0f, 0.0f };
    bool tweenActive_ = false;
    float targetZoom_ = 1.0f;
    PointF targetPan_{ 0.0f, 0.0f };
    float rotAnimDeg_ = 0.0f;
    ULONGLONG lastTweenTick_ = 0;
    bool panning_ = false;
    bool draggingMinimap_ = false;
    POINT lastDragPt_{};
    RectF minimapRect_{};

    // Edit mode & GPU pipeline
    bool editMode_ = false;
    bool editsSavedAsCopy_ = false;
    bool compareOriginalHold_ = false;
    EditParams editParams_;
    std::vector<UISlider> editSliders_;
    std::vector<UIButton> editButtons_;
    RectF editSliderClipRect_{};
    float editScrollY_ = 0.0f;
    float editMaxScrollY_ = 0.0f;
    int activeSliderIdx_ = -1;
    int hoveredSliderIdx_ = -1;
    bool draggingCrop_ = false;
    int cropDragCorner_ = -1; // 0:TL 1:TR 2:BR 3:BL 4:move
    PointF cropDragStart_{};
    RectF cropDragOrig_{};

    // OCR overlay (async)
    bool ocrActive_ = false;
    OcrResult ocrResult_;
    OcrTier ocrTier_ = OcrTier::Auto;
    std::atomic<bool> ocrCancel_{ false };
    uint64_t ocrJobSeq_ = 0;
    std::mutex ocrMutex_;
    OcrResult pendingOcrResult_;
    uint64_t pendingOcrSeq_ = 0;
    std::thread ocrThread_;

    // Modes & chrome
    bool fullscreen_ = false;
    WINDOWPLACEMENT savedPlacement_{ sizeof(WINDOWPLACEMENT) };
    DWORD savedStyle_ = 0;
    bool slideshow_ = false;
    bool showInfoPanel_ = false;
    bool showFilmstrip_ = true;
    bool uiVisibleInFs_ = true;
    ULONGLONG lastMouseMoveTick_ = 0;

    // UI hit-test state
    std::vector<UIButton> topButtons_;
    std::vector<UIButton> animButtons_;
    RectF prevNavRect_{};
    RectF nextNavRect_{};
    RectF filmstripRect_{};
    RectF rightPanelRect_{};
    int hoveredTopBtn_ = -1;
    int pressedTopBtn_ = -1;
    int hoveredEditBtn_ = -1;
    int pressedEditBtn_ = -1;
    int hoveredAnimBtn_ = -1;
    int hoveredFilmIdx_ = -1;
    int edgeNavVisualState_ = 0; // bitmask for prev/next edge nav hover/visibility to avoid redundant redraws
    PointF mousePos_{};
    ToastState toast_;
    std::wstring verifyOutPng_;
    bool verifyPending_ = false;
};

} // namespace lite
