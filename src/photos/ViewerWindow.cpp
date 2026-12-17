#include "photos/ViewerWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/ImageCodec.h"
#include "core/MemoryGuard.h"
#include <commdlg.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <cmath>

namespace lite {

namespace {
constexpr wchar_t kPhotosClass[] = L"LitePhotos_MainWindow";
constexpr UINT_PTR kAnimTimerId = 301;
constexpr UINT_PTR kSlideTimerId = 302;
constexpr UINT_PTR kToastTimerId = 303;
constexpr UINT_PTR kFsHideTimerId = 304;
constexpr UINT_PTR kVerifyTimerId = 305;
constexpr UINT_PTR kViewTweenTimerId = 306;
constexpr UINT WM_APP_VIEW_OCR_DONE = WM_APP + 51;

enum ViewCmd {
    VC_OPEN = 1,
    VC_ZOOM_OUT,
    VC_ZOOM_FIT,
    VC_ZOOM_100,
    VC_ZOOM_IN,
    VC_ROT_L,
    VC_ROT_R,
    VC_FLIP_H,
    VC_FLIP_V,
    VC_EDIT_TOGGLE,
    VC_COMPARE_TOGGLE,
    VC_COMPARE_MODE_SWITCH,
    VC_OCR,
    VC_SNIP_ANNOTATE,
    VC_SNIP_PIN,
    VC_BG_CYCLE,
    VC_FILMSTRIP_TOGGLE,
    VC_INFO_TOGGLE,
    VC_SLIDESHOW,
    VC_FULLSCREEN,
    VC_COPY,
    VC_DELETE,

    // Edit drawer buttons
    VC_PRESET_BASE = 200, // 200..206
    VC_CROP_FREE = 220,
    VC_CROP_1_1,
    VC_CROP_4_3,
    VC_CROP_3_2,
    VC_CROP_16_9,
    VC_CROP_CLEAR,
    VC_COMPARE_ORIG_HOLD,
    VC_EDIT_RESET,
    VC_EDIT_SAVE_OVERWRITE,
    VC_EDIT_SAVE_COPY,
    VC_EDIT_RESIZE_HALF,
    VC_EDIT_RESIZE_1080,

    // Anim bar
    VC_ANIM_PREV = 300,
    VC_ANIM_PLAY,
    VC_ANIM_NEXT,
    VC_ANIM_SPEED,
    VC_ANIM_EXPORT_FRAME,

    // Context menu extras
    VC_CTX_COPY_PATH = 400,
    VC_CTX_OPEN_EXPLORER,
    VC_CTX_SET_WALLPAPER,
    VC_CTX_PROPERTIES,
    VC_CTX_WHEEL_TOGGLE,
    VC_CTX_SORT_NAME,
    VC_CTX_SORT_DATE,
    VC_CTX_SORT_SIZE,
    VC_CTX_SORT_TYPE,
    VC_CTX_PASTE_CLIP,
    VC_CTX_OCR_COPY_ALL,
    VC_CTX_OCR_TIER_AUTO,
    VC_CTX_OCR_TIER_A,
    VC_CTX_OCR_TIER_B,
    VC_CTX_OCR_TIER_D,
    VC_CTX_OCR_OPEN_INI,
    VC_CTX_COMPARE_PICK
};

enum SliderId {
    SL_EXPOSURE = 1,
    SL_BRIGHTNESS,
    SL_CONTRAST,
    SL_SATURATION,
    SL_TEMPERATURE,
    SL_TINT,
    SL_HIGHLIGHTS,
    SL_SHADOWS,
    SL_SHARPEN,
    SL_VIGNETTE,
    SL_STRAIGHTEN
};
} // namespace

bool ViewerWindow::Create(HINSTANCE hInst, const std::wstring& initialPath) {
    hInst_ = hInst;
    settings_ = SettingsStore::LoadPhotos();
    ocrTier_ = SettingsStore::LoadOcr().defaultTier;
    showFilmstrip_ = settings_.showFilmstrip;
    showInfoPanel_ = settings_.showInfoPanel;

    HICON hIconLg = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = hIconLg ? hIconLg : LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = hIconSm ? hIconSm : wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPhotosClass;
    RegisterClassExW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = std::min(1280, static_cast<int>(sw * 0.82));
    int wh = std::min(820, static_cast<int>(sh * 0.84));

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        kPhotosClass, L"LitePhotos — 极速原生看图",
        WS_OVERLAPPEDWINDOW,
        (sw - ww) / 2, (sh - wh) / 2, ww, wh,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    if (wc.hIcon) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(wc.hIcon));
    if (wc.hIconSm) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(wc.hIconSm));

    EnableDarkModeForAppMenus(IsSystemDarkMode());
    ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);
    if (!d2d_.Initialize(hwnd_)) {
        DestroyWindow(hwnd_);
        return false;
    }
    gpuGen_ = d2d_.DeviceGeneration();

    filmstrip_.SetOwnerHwnd(hwnd_);
    LayoutUI();

    if (!initialPath.empty()) {
        LoadPath(initialPath);
    }

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    Render();
    return true;
}

void ViewerWindow::EnsureDeviceResources() {
    if (!d2d_.IsValid() || gpuGen_ == d2d_.DeviceGeneration()) return;
    gpuGen_ = d2d_.DeviceGeneration();
    InvalidateColorChain();
    filmstrip_.ReleaseGpuResources();
    UploadCurrentFrameGpu();
    if (compareMode_ && compareImg_) {
        compareBmp_.Reset();
        compareSvgDoc_.Reset();
        if (compareImg_->isSvg) RebuildCompareSvgDoc();
        else if (!compareImg_->frames.empty()) compareBmp_ = d2d_.CreateBitmapFromPixels(compareImg_->frames[0].pixels);
    }
}

bool ViewerWindow::ConfirmDiscardEdits() {
    if (verifyPending_ || editsSavedAsCopy_) return true;
    bool hasSubstantive = editParams_.HasColorChanges() || editParams_.hasCrop ||
                          std::fabs(editParams_.straightenDeg) > 0.05f;
    bool hasUnsaved = editMode_ ? editParams_.HasAnyChanges() : hasSubstantive;
    if (!hasUnsaved) return true;
    int r = MessageBoxW(hwnd_, L"当前图片有未保存的调色/裁剪修改，是否放弃修改并继续？",
        L"LitePhotos 提示", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    return r == IDYES;
}

void ViewerWindow::ConfigureVerifyMode(const std::wstring& outPng, UINT closeMs, bool openInfo, bool openEdit, bool openCompare) {
    verifyOutPng_ = outPng;
    verifyPending_ = true;
    if (openInfo && !showInfoPanel_) HandleCommand(VC_INFO_TOGGLE);
    else if (openEdit && !editMode_) HandleCommand(VC_EDIT_TOGGLE);
    else if (openCompare && !compareMode_) HandleCommand(VC_COMPARE_TOGGLE);
    if (hwnd_) SetTimer(hwnd_, kVerifyTimerId, std::max<UINT>(300, closeMs), nullptr);
}

int ViewerWindow::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void ViewerWindow::LoadPath(const std::wstring& path) {
    if (path.empty()) return;
    CancelOcrWorker();
    filmstrip_.ResetForFolder();
    if (scanner_.ScanFromPath(path, scanner_.CurrentOrder())) {
        LoadCurrentEntry();
    } else {
        // Try direct decode if path is a standalone file not matched by scanner
        auto dec = std::make_shared<DecodedImage>();
        if (ImageCodec::LoadImageFile(path, *dec, 8192, true)) {
            currentImg_ = dec;
            currentFrameIdx_ = 0;
            editParams_.ResetAll();
            editsSavedAsCopy_ = false;
            InvalidateColorChain();
            ocrActive_ = false;
            UploadCurrentFrameGpu();
            FitToWindow();
            SetWindowTextW(hwnd_, (dec->meta.fileName + L" — LitePhotos").c_str());
        } else {
            toast_.Show(L"无法解码该图像文件", 2400, true);
            SetTimer(hwnd_, kToastTimerId, 2500, nullptr);
        }
    }
    LayoutUI();
    Render();
}

void ViewerWindow::LoadFromClipboard() {
    if (!ConfirmDiscardEdits()) return;
    PixelBuffer clip;
    if (!ClipboardUtil::GetImage(clip, hwnd_)) {
        toast_.Show(L"剪贴板中没有图像", 1800, true);
        SetTimer(hwnd_, kToastTimerId, 1900, nullptr);
        Render();
        return;
    }
    CancelOcrWorker();
    auto dec = std::make_shared<DecodedImage>();
    dec->meta.fileName = L"剪贴板图像";
    dec->meta.formatName = L"Clipboard";
    dec->meta.width = clip.width;
    dec->meta.height = clip.height;
    dec->frames.push_back({ std::move(clip), 100 });
    currentImg_ = std::move(dec);
    currentFrameIdx_ = 0;
    editParams_.ResetAll();
    editsSavedAsCopy_ = false;
    InvalidateColorChain();
    ocrActive_ = false;
    UploadCurrentFrameGpu();
    FitToWindow();
    SetWindowTextW(hwnd_, L"剪贴板图像 — LitePhotos");
    toast_.Show(L"已从剪贴板载入图片");
    SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
    LayoutUI();
    Render();
}

void ViewerWindow::LoadCurrentEntry() {
    CancelOcrWorker();
    StopViewTween();
    rotAnimDeg_ = 0.0f;
    compareFlipHold_ = false;
    KillTimer(hwnd_, kAnimTimerId);
    currentBmp_.Reset();
    svgDoc_.Reset();
    InvalidateColorChain();
    ocrActive_ = false;
    ocrResult_ = OcrResult{};
    editParams_.ResetAll();
    editsSavedAsCopy_ = false;
    currentFrameIdx_ = 0;
    animPlaying_ = true;

    currentImg_ = scanner_.LoadCurrentAndPreload(8192);
    if (!currentImg_ || !currentImg_->Valid()) {
        currentHist_ = ImageHistogram{};
        SetWindowTextW(hwnd_, L"LitePhotos — 极速原生看图");
        LayoutUI();
        Render();
        return;
    }

    UploadCurrentFrameGpu();
    if (compareMode_) LoadCompareSecondImage(compareCustomPath_);

    float dpi = GetWindowDpiScale(hwnd_);
    filmstrip_.EnsureVisible(scanner_.CurrentIndex(), static_cast<float>(d2d_.Width()), dpi);
    FitToWindow();
    UpdateAnimTimer();

    wchar_t title[512]{};
    swprintf_s(title, L"%ls (%d/%d) — %dx%d — LitePhotos",
        currentImg_->meta.fileName.c_str(),
        scanner_.CurrentIndex() + 1, std::max(1, scanner_.Count()),
        currentImg_->Width(), currentImg_->Height());
    SetWindowTextW(hwnd_, title);
    LayoutUI();
    Render();
}

void ViewerWindow::RebuildSvgDoc() {
    svgDoc_.Reset();
    if (!currentImg_ || !currentImg_->isSvg || currentImg_->svgUtf8.empty() || !d2d_.DC()) return;
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(
        reinterpret_cast<const BYTE*>(currentImg_->svgUtf8.data()),
        static_cast<UINT>(currentImg_->svgUtf8.size())));
    if (!st) return;
    d2d_.DC()->CreateSvgDocument(
        st.Get(),
        D2D1::SizeF(static_cast<float>(currentImg_->Width()), static_cast<float>(currentImg_->Height())),
        svgDoc_.ReleaseAndGetAddressOf());
}

void ViewerWindow::RebuildCompareSvgDoc() {
    compareSvgDoc_.Reset();
    if (!compareImg_ || !compareImg_->isSvg || compareImg_->svgUtf8.empty() || !d2d_.DC()) return;
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(
        reinterpret_cast<const BYTE*>(compareImg_->svgUtf8.data()),
        static_cast<UINT>(compareImg_->svgUtf8.size())));
    if (!st) return;
    d2d_.DC()->CreateSvgDocument(
        st.Get(),
        D2D1::SizeF(static_cast<float>(compareImg_->Width()), static_cast<float>(compareImg_->Height())),
        compareSvgDoc_.ReleaseAndGetAddressOf());
}

void ViewerWindow::UploadCurrentFrameGpu() {
    currentBmp_.Reset();
    svgDoc_.Reset();
    InvalidateColorChain();
    currentHist_ = ImageHistogram{};
    if (!currentImg_ || !currentImg_->Valid()) return;

    if (currentImg_->isSvg) {
        RebuildSvgDoc();
        return;
    }

    currentFrameIdx_ = Clamp(currentFrameIdx_, 0, static_cast<int>(currentImg_->frames.size()) - 1);
    const auto& pb = currentImg_->frames[currentFrameIdx_].pixels;
    currentBmp_ = d2d_.CreateBitmapFromPixels(pb);
    gpuGen_ = d2d_.DeviceGeneration();
    if (showInfoPanel_ && currentFrameIdx_ == 0) {
        currentHist_ = ImageCodec::ComputeHistogram(pb);
    }
}

void ViewerWindow::LoadCompareSecondImage(const std::wstring& explicitPath) {
    compareBmp_.Reset();
    compareSvgDoc_.Reset();
    compareImg_.reset();
    if (!compareMode_) return;
    if (!explicitPath.empty()) {
        auto dec = std::make_shared<DecodedImage>();
        if (ImageCodec::LoadImageFile(explicitPath, *dec, 4096, false) && dec->Valid()) {
            compareImg_ = std::move(dec);
        }
    }
    if (!compareImg_ && scanner_.Count() >= 2) {
        int nextIdx = (scanner_.CurrentIndex() + 1) % scanner_.Count();
        compareImg_ = scanner_.LoadIndex(nextIdx, 4096);
    }
    if (compareImg_) {
        if (compareImg_->isSvg) RebuildCompareSvgDoc();
        else if (!compareImg_->frames.empty()) compareBmp_ = d2d_.CreateBitmapFromPixels(compareImg_->frames[0].pixels);
    }
}

void ViewerWindow::PickCompareImageDialog() {
    std::wstring buf(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"所有支持的图片\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.ico;*.heic;*.heif;*.avif;*.jxl;*.svg;*.tga;*.ppm;*.pgm;*.pbm;*.dng;*.cr2;*.cr3;*.nef;*.arw;*.raf\0所有文件\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        compareCustomPath_ = buf.c_str();
        compareMode_ = true;
        editMode_ = false;
        LoadCompareSecondImage(compareCustomPath_);
        LayoutUI();
        if (fitMode_) FitToWindow();
        Render();
    }
}

void ViewerWindow::UpdateAnimTimer() {
    KillTimer(hwnd_, kAnimTimerId);
    if (currentImg_ && currentImg_->isAnimated && animPlaying_ && currentImg_->frames.size() > 1) {
        uint32_t delay = currentImg_->frames[currentFrameIdx_].delayMs;
        UINT ms = static_cast<UINT>(std::max(16.0f, delay / std::max(0.25f, animSpeed_)));
        SetTimer(hwnd_, kAnimTimerId, ms, nullptr);
    }
}

RectF ViewerWindow::GetViewportRect() const {
    float dpi = GetWindowDpiScale(hwnd_);
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float topH = (fullscreen_ && !uiVisibleInFs_) ? 0.0f : 48.0f * dpi;
    float statusH = fullscreen_ ? 0.0f : 26.0f * dpi;
    float filmH = (!fullscreen_ && showFilmstrip_ && scanner_.Count() > 1) ? 74.0f * dpi : 0.0f;
    float rightW = (editMode_ || showInfoPanel_) ? 290.0f * dpi : 0.0f;
    return { 0.0f, topH, std::max(64.0f, w - rightW), std::max(topH + 64.0f, h - statusH - filmH) };
}

RectF ViewerWindow::GetImageScreenRect(int orientedW, int orientedH) const {
    RectF vp = GetViewportRect();
    float cx = (vp.left + vp.right) * 0.5f + pan_.x;
    float cy = (vp.top + vp.bottom) * 0.5f + pan_.y;
    float dw = orientedW * zoom_;
    float dh = orientedH * zoom_;
    return { cx - dw * 0.5f, cy - dh * 0.5f, cx + dw * 0.5f, cy + dh * 0.5f };
}

float ViewerWindow::ComputeFitZoom() const {
    if (!currentImg_ || !currentImg_->Valid()) return 1.0f;
    int ow = 0, oh = 0;
    ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
    RectF vp = GetViewportRect();
    bool splitHalf = (compareMode_ && !editMode_ && !compareWipeMode_);
    float availW = std::max(32.0f, (splitHalf ? vp.Width() * 0.5f : vp.Width()) - 32.0f);
    float availH = std::max(32.0f, vp.Height() - 32.0f);
    float sx = availW / static_cast<float>(std::max(1, ow));
    float sy = availH / static_cast<float>(std::max(1, oh));
    if (currentImg_->isSvg) {
        return Clamp(std::min(sx, sy), 0.1f, 8.0f);
    }
    return Clamp(std::min({ 1.0f, sx, sy }), 0.05f, 32.0f);
}

void ViewerWindow::StartViewTween(float targetZoom, PointF targetPan) {
    targetZoom_ = Clamp(targetZoom, 0.05f, 32.0f);
    targetPan_ = targetPan;
    if (verifyPending_ || !hwnd_ || !IsWindowVisible(hwnd_)) {
        zoom_ = targetZoom_;
        pan_ = targetPan_;
        rotAnimDeg_ = 0.0f;
        StopViewTween();
        return;
    }
    if (std::fabs(zoom_ - targetZoom_) < 0.0015f &&
        std::hypot(pan_.x - targetPan_.x, pan_.y - targetPan_.y) < 0.35f &&
        std::fabs(rotAnimDeg_) < 0.15f) {
        zoom_ = targetZoom_;
        pan_ = targetPan_;
        rotAnimDeg_ = 0.0f;
        StopViewTween();
        return;
    }
    lastTweenTick_ = GetTickCount64();
    if (!tweenActive_) {
        tweenActive_ = true;
        SetTimer(hwnd_, kViewTweenTimerId, 16, nullptr);
    }
}

void ViewerWindow::StopViewTween() noexcept {
    if (tweenActive_ && hwnd_) {
        KillTimer(hwnd_, kViewTweenTimerId);
    }
    tweenActive_ = false;
}

void ViewerWindow::TickViewTween() {
    if (!tweenActive_) return;
    ULONGLONG now = GetTickCount64();
    float dt = Clamp((now - lastTweenTick_) / 1000.0f, 0.004f, 0.050f);
    lastTweenTick_ = now;
    float alpha = 1.0f - std::exp(-dt * 26.0f);

    zoom_ = Lerp(zoom_, targetZoom_, alpha);
    pan_.x = Lerp(pan_.x, targetPan_.x, alpha);
    pan_.y = Lerp(pan_.y, targetPan_.y, alpha);
    rotAnimDeg_ = Lerp(rotAnimDeg_, 0.0f, alpha);

    if (std::fabs(zoom_ - targetZoom_) < 0.0015f &&
        std::hypot(pan_.x - targetPan_.x, pan_.y - targetPan_.y) < 0.35f &&
        std::fabs(rotAnimDeg_) < 0.15f) {
        zoom_ = targetZoom_;
        pan_ = targetPan_;
        rotAnimDeg_ = 0.0f;
        StopViewTween();
    }
    Render();
}

void ViewerWindow::FitToWindow(bool animate) {
    fitMode_ = true;
    float fz = ComputeFitZoom();
    if (animate && !verifyPending_) {
        StartViewTween(fz, { 0.0f, 0.0f });
    } else {
        zoom_ = targetZoom_ = fz;
        pan_ = targetPan_ = { 0.0f, 0.0f };
        if (std::fabs(rotAnimDeg_) < 0.15f) {
            rotAnimDeg_ = 0.0f;
            StopViewTween();
        }
    }
}

void ViewerWindow::ZoomToActual(bool animate) {
    fitMode_ = false;
    if (animate && !verifyPending_) {
        StartViewTween(1.0f, { 0.0f, 0.0f });
    } else {
        StopViewTween();
        rotAnimDeg_ = 0.0f;
        zoom_ = targetZoom_ = 1.0f;
        pan_ = targetPan_ = { 0.0f, 0.0f };
    }
    Render();
}

void ViewerWindow::ZoomAtPoint(float factor, PointF screenPt) {
    if (!currentImg_ || !currentImg_->Valid()) return;
    StopViewTween();
    rotAnimDeg_ = 0.0f;
    float oldZoom = zoom_;
    float newZoom = Clamp(oldZoom * factor, 0.05f, 32.0f);
    if (std::fabs(newZoom - oldZoom) < 1e-5f) return;

    RectF vp = GetViewportRect();
    float vcx = (vp.left + vp.right) * 0.5f;
    float vcy = (vp.top + vp.bottom) * 0.5f;
    if (compareMode_ && !editMode_ && !compareWipeMode_) {
        float midX = vcx;
        vcx = (screenPt.x < midX) ? ((vp.left + midX) * 0.5f) : ((midX + vp.right) * 0.5f);
    }
    float ratio = newZoom / oldZoom;

    pan_.x = (screenPt.x - vcx) - (screenPt.x - vcx - pan_.x) * ratio;
    pan_.y = (screenPt.y - vcy) - (screenPt.y - vcy - pan_.y) * ratio;
    zoom_ = targetZoom_ = newZoom;
    targetPan_ = pan_;
    fitMode_ = false;
    Render();
}

void ViewerWindow::Navigate(int delta) {
    if (scanner_.Count() <= 1) return;
    if (!ConfirmDiscardEdits()) return;
    scanner_.SetCurrentIndex(scanner_.CurrentIndex() + delta);
    LoadCurrentEntry();
}

void ViewerWindow::StepAnimFrame(int delta) {
    if (!currentImg_ || currentImg_->frames.size() <= 1) return;
    int n = static_cast<int>(currentImg_->frames.size());
    currentFrameIdx_ = ((currentFrameIdx_ + delta) % n + n) % n;
    UploadCurrentFrameGpu();
    Render();
}

void ViewerWindow::LayoutUI() {
    topButtons_.clear();
    editSliders_.clear();
    editButtons_.clear();
    animButtons_.clear();

    float dpi = GetWindowDpiScale(hwnd_);
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float topH = 48.0f * dpi;
    float btnSz = 34.0f * dpi;
    float y = (topH - btnSz) * 0.5f;
    float gap = 3.0f * dpi;
    float x = 10.0f * dpi;

    bool hasImg = currentImg_ && currentImg_->Valid();
    bool isRaster = hasImg && !currentImg_->isSvg;

    auto addTop = [&](int id, IconId ic, const wchar_t* label, const wchar_t* tip,
                      float customW = 0.0f, bool active = false, bool enabled = true, bool danger = false, bool accent = false) {
        float bw = customW > 0 ? customW : btnSz;
        topButtons_.push_back({ id, ic, label ? label : L"", tip ? tip : L"", { x, y, x + bw, y + btnSz }, active, enabled, false, danger, accent });
        x += bw + gap;
    };
    auto addSep = [&]() {
        topButtons_.push_back({ 0, IconId::None, L"", L"", { x, y, x + 8.0f * dpi, y + btnSz }, false, false, true });
        x += 8.0f * dpi + gap;
    };

    addTop(VC_OPEN, IconId::OpenFile, L"", L"打开图片 (Ctrl+O)");
    addSep();
    addTop(VC_ZOOM_OUT, IconId::ZoomOut, L"", L"缩小 (-)", 0, false, hasImg);
    addTop(VC_ZOOM_FIT, IconId::ZoomFit, L"", L"适应窗口 (0)", 0, fitMode_, hasImg);
    addTop(VC_ZOOM_100, IconId::ZoomActual, L"", L"实际大小 1:1 (1)", 0, !fitMode_ && std::fabs(zoom_ - 1.0f) < 0.01f, hasImg);
    addTop(VC_ZOOM_IN, IconId::ZoomIn, L"", L"放大 (+)", 0, false, hasImg);
    addSep();
    addTop(VC_ROT_L, IconId::RotateLeft, L"", L"向左旋转 90° (Q)", 0, false, isRaster);
    addTop(VC_ROT_R, IconId::RotateRight, L"", L"向右旋转 90° (E)", 0, false, isRaster);
    addTop(VC_FLIP_H, IconId::FlipH, L"", L"水平翻转 (H)", 0, editParams_.flipH, isRaster);
    addTop(VC_FLIP_V, IconId::FlipV, L"", L"垂直翻转 (V)", 0, editParams_.flipV, isRaster);
    addSep();
    addTop(VC_EDIT_TOGGLE, IconId::AdjustSliders, L"编辑", L"GPU 实时调色、滤镜、裁剪与缩放 (Ctrl+E)", 66.0f * dpi, editMode_, isRaster);
    addTop(VC_COMPARE_TOGGLE, compareWipeMode_ ? IconId::CompareWipe : IconId::CompareSplit, L"",
        L"双图对比 (C 开启；Tab 切换卷帘叠对/并排分屏；按住空格原位 A/B 闪切)", 0, compareMode_, hasImg);
    addTop(VC_OCR, IconId::OcrText, L"", L"OCR 提取图片文字 (O)", 0, ocrActive_, isRaster);
    addTop(VC_BG_CYCLE, IconId::Checkerboard, L"", L"切换透明背景 (棋盘格/深色/浅色) (B)", 0, false, hasImg);
    addSep();
    addTop(VC_SNIP_ANNOTATE, IconId::EditMode, L"", L"送入 LiteSnip 标注编辑器 (Ctrl+Shift+A)", 0, false, hasImg);
    addTop(VC_SNIP_PIN, IconId::PinScreen, L"", L"送入 LiteSnip 桌面置顶贴图 (Ctrl+Shift+P)", 0, false, hasImg);

    // Right-aligned chrome controls
    float rx = w - 10.0f * dpi;
    auto addRight = [&](int id, IconId ic, const wchar_t* tip, bool active, bool enabled, bool danger = false) {
        rx -= btnSz;
        topButtons_.push_back({ id, ic, L"", tip, { rx, y, rx + btnSz, y + btnSz }, active, enabled, false, danger, false });
        rx -= gap;
    };
    addRight(VC_DELETE, IconId::Delete, L"删除到回收站 (Delete)", false, scanner_.CurrentEntry() != nullptr, true);
    addRight(VC_COPY, IconId::Copy, L"复制图片到剪贴板 (Ctrl+C)", false, isRaster);
    addRight(VC_FULLSCREEN, IconId::FullscreenExpand, L"沉浸全屏 (F11)", fullscreen_, true);
    addRight(VC_SLIDESHOW, IconId::Slideshow, L"幻灯片自动放映 (F5)", slideshow_, scanner_.Count() > 1);
    addRight(VC_FILMSTRIP_TOGGLE, IconId::Filmstrip, L"显示/隐藏底部胶片缩略图条 (F)", showFilmstrip_, scanner_.Count() > 1);
    addRight(VC_INFO_TOGGLE, IconId::InfoCircle, L"图像 EXIF 信息与实时直方图 (I)", showInfoPanel_, hasImg);

    // Viewport, filmstrip & right drawer geometry
    RectF vp = GetViewportRect();
    float navSz = 42.0f * dpi;
    prevNavRect_ = { vp.left + 14.0f * dpi, (vp.top + vp.bottom - navSz) * 0.5f, vp.left + 14.0f * dpi + navSz, (vp.top + vp.bottom + navSz) * 0.5f };
    nextNavRect_ = { vp.right - 14.0f * dpi - navSz, (vp.top + vp.bottom - navSz) * 0.5f, vp.right - 14.0f * dpi, (vp.top + vp.bottom + navSz) * 0.5f };

    float statusH = fullscreen_ ? 0.0f : 26.0f * dpi;
    float filmH = (!fullscreen_ && showFilmstrip_ && scanner_.Count() > 1) ? 74.0f * dpi : 0.0f;
    filmstripRect_ = (filmH > 0) ? RectF{ 0.0f, h - statusH - filmH, vp.right, h - statusH } : RectF{};
    rightPanelRect_ = (editMode_ || showInfoPanel_) ? RectF{ vp.right, vp.top, w, h - statusH } : RectF{};

    // Build Edit Panel sliders & buttons when editMode_ is active (scrollable slider viewport, zero overlap!)
    editSliderClipRect_ = {};
    editMaxScrollY_ = 0.0f;
    if (editMode_ && !rightPanelRect_.Empty()) {
        float px0 = rightPanelRect_.left + 14.0f * dpi;
        float px1 = rightPanelRect_.right - 14.0f * dpi;
        float pw = px1 - px0;
        float ey = rightPanelRect_.top + 36.0f * dpi;

        // 7 Filter preset pills (2 rows)
        float pillW = (pw - 12.0f * dpi) / 4.0f;
        float pillH = 24.0f * dpi;
        for (int i = 0; i < 7; ++i) {
            int row = i / 4;
            int col = i % 4;
            float bx = px0 + col * (pillW + 4.0f * dpi);
            float by = ey + row * (pillH + 4.0f * dpi);
            auto pr = static_cast<PhotoFilterPreset>(i);
            editButtons_.push_back({ VC_PRESET_BASE + i, IconId::None, ImagePipeline::PresetDisplayName(pr), L"一键滤镜",
                { bx, by, bx + pillW, by + pillH }, editParams_.preset == pr, true });
        }
        ey += (pillH + 4.0f * dpi) * 2 + 10.0f * dpi;

        // Reserve bottom space for 2-row crop pills + 3 action rows so they are NEVER clipped or overlapped
        float bottomBlockH = 166.0f * dpi;
        float sliderAreaTop = ey;
        float sliderAreaBottom = std::max(sliderAreaTop + 36.0f * dpi, rightPanelRect_.bottom - bottomBlockH);
        editSliderClipRect_ = { rightPanelRect_.left + 2.0f, sliderAreaTop, rightPanelRect_.right - 2.0f, sliderAreaBottom };

        const int kSliderCount = 11;
        float slGap = 32.0f * dpi;
        float totalContentH = 22.0f * dpi + kSliderCount * slGap;
        editMaxScrollY_ = std::max(0.0f, totalContentH - (sliderAreaBottom - sliderAreaTop));
        editScrollY_ = Clamp(editScrollY_, 0.0f, editMaxScrollY_);

        float sy = sliderAreaTop + 20.0f * dpi - editScrollY_;
        auto addSl = [&](int id, const wchar_t* lbl, float minV, float maxV, float val, const wchar_t* suf = L"") {
            editSliders_.push_back({ id, lbl, { px0, sy, px1, sy + 11.0f * dpi }, minV, maxV, val, 0.0f, suf });
            sy += slGap;
        };
        addSl(SL_EXPOSURE, L"曝光", -2.0f, 2.0f, editParams_.exposure, L" EV");
        addSl(SL_BRIGHTNESS, L"亮度", -0.5f, 0.5f, editParams_.brightness);
        addSl(SL_CONTRAST, L"对比度", -1.0f, 1.0f, editParams_.contrast);
        addSl(SL_SATURATION, L"饱和度", -1.0f, 1.0f, editParams_.saturation);
        addSl(SL_TEMPERATURE, L"色温", -1.0f, 1.0f, editParams_.temperature);
        addSl(SL_TINT, L"色调", -1.0f, 1.0f, editParams_.tint);
        addSl(SL_HIGHLIGHTS, L"高光", -1.0f, 1.0f, editParams_.highlights);
        addSl(SL_SHADOWS, L"阴影", -1.0f, 1.0f, editParams_.shadows);
        addSl(SL_SHARPEN, L"锐化", 0.0f, 1.0f, editParams_.sharpen);
        addSl(SL_VIGNETTE, L"暗角", 0.0f, 1.0f, editParams_.vignette);
        addSl(SL_STRAIGHTEN, L"拉直角度", -45.0f, 45.0f, editParams_.straightenDeg, L"°");

        // Anchored bottom block: 2-row crop presets (free, 1:1, 4:3, 3:2, 16:9, clear) + 3 action rows
        float actY = rightPanelRect_.bottom - 156.0f * dpi;
        float c3w = (pw - 8.0f * dpi) / 3.0f;
        editButtons_.push_back({ VC_CROP_FREE, IconId::None, L"自由裁", L"启用自由裁剪框", { px0, actY, px0 + c3w, actY + 23.0f * dpi }, editParams_.hasCrop });
        editButtons_.push_back({ VC_CROP_1_1,  IconId::None, L"1:1",   L"1:1 正方形裁剪", { px0 + (c3w + 4 * dpi), actY, px0 + c3w * 2 + 4 * dpi, actY + 23.0f * dpi } });
        editButtons_.push_back({ VC_CROP_4_3,  IconId::None, L"4:3",   L"4:3 标准裁剪",   { px0 + (c3w + 4 * dpi) * 2, actY, px1, actY + 23.0f * dpi } });
        actY += 27.0f * dpi;
        editButtons_.push_back({ VC_CROP_3_2,  IconId::None, L"3:2",   L"3:2 相机画幅",   { px0, actY, px0 + c3w, actY + 23.0f * dpi } });
        editButtons_.push_back({ VC_CROP_16_9, IconId::None, L"16:9",  L"16:9 宽屏裁剪",  { px0 + (c3w + 4 * dpi), actY, px0 + c3w * 2 + 4 * dpi, actY + 23.0f * dpi } });
        editButtons_.push_back({ VC_CROP_CLEAR,IconId::None, L"清除裁", L"取消裁剪框",     { px0 + (c3w + 4 * dpi) * 2, actY, px1, actY + 23.0f * dpi } });
        actY += 29.0f * dpi;

        float halfW = (pw - 6.0f * dpi) * 0.5f;
        editButtons_.push_back({ VC_COMPARE_ORIG_HOLD, IconId::CompareSplit, L"对比原图", L"按住查看原图效果 (\\)", { px0, actY, px0 + halfW, actY + 26.0f * dpi }, compareOriginalHold_ });
        editButtons_.push_back({ VC_EDIT_RESET, IconId::Reset, L"重置全部", L"还原全部参数", { px0 + halfW + 6.0f * dpi, actY, px1, actY + 26.0f * dpi } });
        actY += 32.0f * dpi;
        editButtons_.push_back({ VC_EDIT_RESIZE_HALF, IconId::None, L"导出 50%", L"按裁剪后尺寸缩小为 50% 并另存", { px0, actY, px0 + halfW, actY + 26.0f * dpi } });
        editButtons_.push_back({ VC_EDIT_RESIZE_1080, IconId::None, L"导出1080p", L"按裁剪后长边缩放到 1920px 并另存", { px0 + halfW + 6.0f * dpi, actY, px1, actY + 26.0f * dpi } });
        actY += 32.0f * dpi;
        editButtons_.push_back({ VC_EDIT_SAVE_OVERWRITE, IconId::Save, L"覆盖保存", L"原子保存修改至原文件", { px0, actY, px0 + halfW, actY + 28.0f * dpi }, false, scanner_.CurrentEntry() != nullptr });
        editButtons_.push_back({ VC_EDIT_SAVE_COPY, IconId::Save, L"另存副本", L"另存为 PNG/JPG/BMP/TIFF", { px0 + halfW + 6.0f * dpi, actY, px1, actY + 28.0f * dpi }, false, true, false, false, true });
    }

    // Animation / multi-page mini player buttons
    if (currentImg_ && currentImg_->frames.size() > 1) {
        float bw = 28.0f * dpi;
        float barW = 248.0f * dpi;
        float barH = 38.0f * dpi;
        float bx = (vp.left + vp.right - barW) * 0.5f;
        float by = vp.bottom - barH - 12.0f * dpi;
        float cx = bx + 8.0f * dpi;
        float cy = by + (barH - bw) * 0.5f;
        animButtons_.push_back({ VC_ANIM_PREV, IconId::PrevArrow, L"", L"上一帧 (,)", { cx, cy, cx + bw, cy + bw } }); cx += bw + 4 * dpi;
        if (currentImg_->isAnimated) {
            animButtons_.push_back({ VC_ANIM_PLAY, animPlaying_ ? IconId::Pause : IconId::Play, L"", L"播放/暂停 (Space)", { cx, cy, cx + bw, cy + bw } }); cx += bw + 4 * dpi;
        }
        animButtons_.push_back({ VC_ANIM_NEXT, IconId::NextArrow, L"", L"下一帧 (.)", { cx, cy, cx + bw, cy + bw } }); cx += bw + 4 * dpi;
        if (currentImg_->isAnimated) {
            wchar_t sp[16]{};
            swprintf_s(sp, L"%.1fx", animSpeed_);
            animButtons_.push_back({ VC_ANIM_SPEED, IconId::None, sp, L"切换倍速", { cx, cy, cx + 38.0f * dpi, cy + bw } }); cx += 42 * dpi;
        }
        animButtons_.push_back({ VC_ANIM_EXPORT_FRAME, IconId::ExportFrame, L"", L"导出当前帧为 PNG", { bx + barW - bw - 8 * dpi, cy, bx + barW - 8 * dpi, cy + bw } });
    }
}

void ViewerWindow::RenderSingleImage(const RectF& vp, const ThemePalette& pal, float dpi) {
    auto* dc = d2d_.DC();
    if (!currentImg_ || !currentImg_->Valid()) {
        d2d_.DrawTextSimple(L"拖入图片/文件夹、按 Ctrl+O 打开，或按 Ctrl+V 粘贴剪贴板图片",
            vp, 15.0f * dpi, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        return;
    }

    int ow = 0, oh = 0;
    ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
    RectF imgRc = GetImageScreenRect(ow, oh);
    const bool rotatingAnim = (std::fabs(rotAnimDeg_) > 0.05f);
    D2D1::Matrix3x2F rotAnimMat = rotatingAnim
        ? D2D1::Matrix3x2F::Rotation(rotAnimDeg_, D2D1::Point2F((imgRc.left + imgRc.right) * 0.5f, (imgRc.top + imgRc.bottom) * 0.5f))
        : D2D1::Matrix3x2F::Identity();

    // Transparency backdrop behind image
    if (!rotatingAnim) {
        if (settings_.transparencyBg == 0) ui::DrawCheckerboard(d2d_, imgRc, 10.0f * dpi, pal.dark);
        else if (settings_.transparencyBg == 1) dc->FillRectangle(ToD2D(imgRc), d2d_.SolidBrush(ColorF::FromHex(0x101012)));
        else dc->FillRectangle(ToD2D(imgRc), d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF)));
    }

    if (currentImg_->isSvg && svgDoc_) {
        if (!rotatingAnim) dc->PushAxisAlignedClip(ToD2D(imgRc), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(zoom_, zoom_) * D2D1::Matrix3x2F::Translation(imgRc.left, imgRc.top) * rotAnimMat);
        dc->DrawSvgDocument(svgDoc_.Get());
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (!rotatingAnim) dc->PopAxisAlignedClip();
    } else if (currentBmp_) {
        auto oriMat = ImagePipeline::BuildOrientationMatrix(currentImg_->Width(), currentImg_->Height(), editParams_);
        auto viewMat = D2D1::Matrix3x2F::Scale(zoom_, zoom_) * D2D1::Matrix3x2F::Translation(imgRc.left, imgRc.top) * rotAnimMat;

        if (!rotatingAnim) dc->PushAxisAlignedClip(ToD2D(imgRc), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        dc->SetTransform(oriMat * viewMat);

        auto interp = (zoom_ >= 3.0f) ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_LINEAR;
        if (!compareOriginalHold_ && editParams_.HasColorChanges()) {
            if (colorChainDirty_ || !cachedColorChain_.output) {
                cachedColorChain_ = ImagePipeline::BuildColorChain(dc, currentBmp_.Get(), editParams_);
                colorChainDirty_ = false;
            }
            dc->DrawImage(cachedColorChain_.output.Get(), D2D1::Point2F(0, 0), interp, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        } else {
            dc->DrawBitmap(currentBmp_.Get(),
                D2D1::RectF(0, 0, static_cast<float>(currentImg_->Width()), static_cast<float>(currentImg_->Height())),
                1.0f, interp);
        }
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (!rotatingAnim) dc->PopAxisAlignedClip();

        // Pixel grid when zoomed >= 600%
        if (settings_.pixelGridWhenZoomed && zoom_ >= 6.0f) {
            dc->PushAxisAlignedClip(ToD2D(vp), D2D1_ANTIALIAS_MODE_ALIASED);
            auto* gbr = d2d_.SolidBrush(ColorF{ 0.5f, 0.5f, 0.5f, 0.25f });
            float x0 = std::max(vp.left, imgRc.left);
            float x1 = std::min(vp.right, imgRc.right);
            float y0 = std::max(vp.top, imgRc.top);
            float y1 = std::min(vp.bottom, imgRc.bottom);
            int ixStart = std::max(0, static_cast<int>(std::floor((x0 - imgRc.left) / zoom_)));
            int ixEnd = std::min(ow, static_cast<int>(std::ceil((x1 - imgRc.left) / zoom_)));
            int iyStart = std::max(0, static_cast<int>(std::floor((y0 - imgRc.top) / zoom_)));
            int iyEnd = std::min(oh, static_cast<int>(std::ceil((y1 - imgRc.top) / zoom_)));
            for (int ix = ixStart; ix <= ixEnd; ++ix) {
                float sx = imgRc.left + ix * zoom_;
                dc->DrawLine(D2D1::Point2F(sx, y0), D2D1::Point2F(sx, y1), gbr, 0.7f);
            }
            for (int iy = iyStart; iy <= iyEnd; ++iy) {
                float sy = imgRc.top + iy * zoom_;
                dc->DrawLine(D2D1::Point2F(x0, sy), D2D1::Point2F(x1, sy), gbr, 0.7f);
            }
            dc->PopAxisAlignedClip();
        }
    }

    // Crop box with Rule-of-Thirds guides in edit mode
    if (editMode_ && editParams_.hasCrop) {
        RectF cn = editParams_.cropNorm.Normalized();
        RectF cr{
            imgRc.left + cn.left * imgRc.Width(),
            imgRc.top + cn.top * imgRc.Height(),
            imgRc.left + cn.right * imgRc.Width(),
            imgRc.top + cn.bottom * imgRc.Height()
        };
        auto* dim = d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.52f });
        dc->FillRectangle(D2D1::RectF(imgRc.left, imgRc.top, imgRc.right, cr.top), dim);
        dc->FillRectangle(D2D1::RectF(imgRc.left, cr.bottom, imgRc.right, imgRc.bottom), dim);
        dc->FillRectangle(D2D1::RectF(imgRc.left, cr.top, cr.left, cr.bottom), dim);
        dc->FillRectangle(D2D1::RectF(cr.right, cr.top, imgRc.right, cr.bottom), dim);

        // Rule of thirds lines
        auto* grid = d2d_.SolidBrush(ColorF{ 1, 1, 1, 0.35f });
        for (int k = 1; k <= 2; ++k) {
            float gx = cr.left + cr.Width() * (k / 3.0f);
            float gy = cr.top + cr.Height() * (k / 3.0f);
            dc->DrawLine(D2D1::Point2F(gx, cr.top), D2D1::Point2F(gx, cr.bottom), grid, 1.0f);
            dc->DrawLine(D2D1::Point2F(cr.left, gy), D2D1::Point2F(cr.right, gy), grid, 1.0f);
        }
        dc->DrawRectangle(ToD2D(cr), d2d_.SolidBrush(pal.accent), 2.0f);
        PointF corners[4] = { { cr.left, cr.top }, { cr.right, cr.top }, { cr.right, cr.bottom }, { cr.left, cr.bottom } };
        for (const auto& c : corners) {
            dc->FillEllipse(D2D1::Ellipse(ToD2D(c), 5.5f * dpi, 5.5f * dpi), d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF)));
            dc->DrawEllipse(D2D1::Ellipse(ToD2D(c), 5.5f * dpi, 5.5f * dpi), d2d_.SolidBrush(pal.accent), 2.0f);
        }
    }

    // Interactive OCR word highlights
    if (ocrActive_ && ocrResult_.success) {
        for (const auto& ln : ocrResult_.lines) {
            for (const auto& wd : ln.words) {
                RectF wb{
                    imgRc.left + wd.bounds.left * zoom_,
                    imgRc.top + wd.bounds.top * zoom_,
                    imgRc.left + wd.bounds.right * zoom_,
                    imgRc.top + wd.bounds.bottom * zoom_
                };
                dc->FillRectangle(ToD2D(wb), d2d_.SolidBrush(ColorF::FromHex(0x4CC2FF, 0.24f)));
                dc->DrawRectangle(ToD2D(wb), d2d_.SolidBrush(ColorF::FromHex(0x4CC2FF, 0.9f)), 1.0f);
            }
        }
    }

    // Minimap navigator when zoomed beyond viewport
    if (imgRc.Width() > vp.Width() + 4.0f || imgRc.Height() > vp.Height() + 4.0f) {
        RenderMinimap(vp, imgRc, pal, dpi);
    } else {
        minimapRect_ = {};
    }
}

void ViewerWindow::RenderCompareImages(const RectF& vp, const ThemePalette& pal, float dpi) {
    auto* dc = d2d_.DC();

    ID2D1Bitmap1* bmpA = currentBmp_.Get();
    ID2D1SvgDocument* svgA = svgDoc_.Get();
    int wA = currentImg_ ? currentImg_->Width() : 0;
    int hA = currentImg_ ? currentImg_->Height() : 0;
    std::wstring titleA = L"A · " + (currentImg_ ? currentImg_->meta.fileName : std::wstring(L"当前图"));

    ID2D1Bitmap1* bmpB = compareBmp_.Get();
    ID2D1SvgDocument* svgB = compareSvgDoc_.Get();
    int wB = compareImg_ ? compareImg_->Width() : 0;
    int hB = compareImg_ ? compareImg_->Height() : 0;
    std::wstring titleB = L"B · " + (compareImg_ ? compareImg_->meta.fileName : std::wstring(L"对比图 (右键自选)"));

    if (compareFlipHold_) {
        std::swap(bmpA, bmpB);
        std::swap(svgA, svgB);
        std::swap(wA, wB);
        std::swap(hA, hB);
        std::swap(titleA, titleB);
    }

    auto interp = (zoom_ >= 3.0f) ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_LINEAR;

    if (compareWipeMode_) {
        float splitX = vp.left + vp.Width() * Clamp(wipeRatio_, 0.02f, 0.98f);
        float cx = (vp.left + vp.right) * 0.5f + pan_.x;
        float cy = (vp.top + vp.bottom) * 0.5f + pan_.y;
        int refW = (wA > 0) ? wA : wB;
        int refH = (hA > 0) ? hA : hB;
        RectF refDst{
            cx - refW * zoom_ * 0.5f, cy - refH * zoom_ * 0.5f,
            cx + refW * zoom_ * 0.5f, cy + refH * zoom_ * 0.5f
        };

        auto drawSuperimposed = [&](const RectF& clipRc, ID2D1Bitmap1* bmp, ID2D1SvgDocument* svg, int iw, int ih) {
            if (clipRc.Empty()) return;
            dc->PushAxisAlignedClip(ToD2D(clipRc), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (svg && iw > 0 && ih > 0) {
                float sx = refDst.Width() / std::max(1.0f, static_cast<float>(iw));
                float sy = refDst.Height() / std::max(1.0f, static_cast<float>(ih));
                dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(refDst.left, refDst.top));
                dc->DrawSvgDocument(svg);
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
            } else if (bmp) {
                dc->DrawBitmap(bmp, ToD2D(refDst), 1.0f, interp);
            }
            dc->PopAxisAlignedClip();
        };

        if (!refDst.Empty()) {
            if (settings_.transparencyBg == 0) ui::DrawCheckerboard(d2d_, refDst, 10.0f * dpi, pal.dark);
            else if (settings_.transparencyBg == 1) dc->FillRectangle(ToD2D(refDst), d2d_.SolidBrush(ColorF::FromHex(0x101012)));
            else dc->FillRectangle(ToD2D(refDst), d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF)));
        }

        drawSuperimposed({ vp.left, vp.top, splitX, vp.bottom }, bmpA, svgA, wA, hA);
        drawSuperimposed({ splitX, vp.top, vp.right, vp.bottom }, bmpB, svgB, wB, hB);

        // Wipe divider line + center draggable handle
        dc->DrawLine(D2D1::Point2F(splitX, vp.top), D2D1::Point2F(splitX, vp.bottom),
            d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.45f }), 4.0f);
        dc->DrawLine(D2D1::Point2F(splitX, vp.top), D2D1::Point2F(splitX, vp.bottom),
            d2d_.SolidBrush(pal.accent), 2.0f);

        float handleY = (vp.top + vp.bottom) * 0.5f;
        float hr = 16.0f * dpi;
        bool nearHandle = draggingWipe_ || (std::fabs(mousePos_.x - splitX) <= 18.0f * dpi && vp.Contains(mousePos_.x, mousePos_.y));
        D2D1_ELLIPSE knob = D2D1::Ellipse(D2D1::Point2F(splitX, handleY), hr, hr);
        dc->FillEllipse(knob, d2d_.SolidBrush(nearHandle ? pal.accent : ColorF::FromHex(0x181A20, 0.90f)));
        dc->DrawEllipse(knob, d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.92f)), 1.6f);
        RectF icRc{ splitX - 10.0f * dpi, handleY - 10.0f * dpi, splitX + 10.0f * dpi, handleY + 10.0f * dpi };
        DrawVectorIcon(d2d_, IconId::CompareWipe, icRc, ColorF::FromHex(0xFFFFFF));

        // Left / Right image badges
        RectF pillL{ vp.left + 12.0f * dpi, vp.top + 10.0f * dpi, std::min(vp.right - 12.0f * dpi, vp.left + 230.0f * dpi), vp.top + 36.0f * dpi };
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(pillL), 6.0f, 6.0f), d2d_.SolidBrush(ColorF::FromHex(0x141418, 0.80f)));
        d2d_.DrawTextSimple(titleA, pillL.Inflated(-8.0f * dpi, 0), 12.0f * dpi, ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_MEDIUM);

        RectF pillR{ std::max(vp.left + 12.0f * dpi, vp.right - 230.0f * dpi), vp.top + 10.0f * dpi, vp.right - 12.0f * dpi, vp.top + 36.0f * dpi };
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(pillR), 6.0f, 6.0f), d2d_.SolidBrush(ColorF::FromHex(0x141418, 0.80f)));
        d2d_.DrawTextSimple(titleB, pillR.Inflated(-8.0f * dpi, 0), 12.0f * dpi, ColorF::FromHex(0xFFFFFF),
            DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else {
        float midX = (vp.left + vp.right) * 0.5f;
        RectF leftVp{ vp.left, vp.top, midX - 2.0f, vp.bottom };
        RectF rightVp{ midX + 2.0f, vp.top, vp.right, vp.bottom };

        auto drawPane = [&](const RectF& pane, ID2D1Bitmap1* bmp, ID2D1SvgDocument* svg, int imgW, int imgH, const std::wstring& title) {
            dc->PushAxisAlignedClip(ToD2D(pane), D2D1_ANTIALIAS_MODE_ALIASED);
            if (svg && imgW > 0 && imgH > 0) {
                float cx = (pane.left + pane.right) * 0.5f + pan_.x;
                float cy = (pane.top + pane.bottom) * 0.5f + pan_.y;
                float dw = imgW * zoom_, dh = imgH * zoom_;
                dc->SetTransform(D2D1::Matrix3x2F::Scale(zoom_, zoom_) * D2D1::Matrix3x2F::Translation(cx - dw * 0.5f, cy - dh * 0.5f));
                dc->DrawSvgDocument(svg);
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
            } else if (bmp) {
                auto sz = bmp->GetSize();
                float cx = (pane.left + pane.right) * 0.5f + pan_.x;
                float cy = (pane.top + pane.bottom) * 0.5f + pan_.y;
                RectF dst{ cx - sz.width * zoom_ * 0.5f, cy - sz.height * zoom_ * 0.5f,
                           cx + sz.width * zoom_ * 0.5f, cy + sz.height * zoom_ * 0.5f };
                dc->DrawBitmap(bmp, ToD2D(dst), 1.0f, interp);
            }
            RectF pill{ pane.left + 12.0f * dpi, pane.top + 10.0f * dpi, std::min(pane.right - 12.0f * dpi, pane.left + 230.0f * dpi), pane.top + 36.0f * dpi };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(pill), 6.0f, 6.0f), d2d_.SolidBrush(ColorF::FromHex(0x141418, 0.80f)));
            d2d_.DrawTextSimple(title, pill.Inflated(-8.0f * dpi, 0), 12.0f * dpi, ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_MEDIUM);
            dc->PopAxisAlignedClip();
        };

        drawPane(leftVp, bmpA, svgA, wA, hA, titleA);
        drawPane(rightVp, bmpB, svgB, wB, hB, titleB);
        dc->DrawLine(D2D1::Point2F(midX, vp.top), D2D1::Point2F(midX, vp.bottom), d2d_.SolidBrush(pal.accent), 2.0f);
    }

    // Floating top-center compare mode switcher pill
    float pw = 286.0f * dpi;
    float ph = 28.0f * dpi;
    float px = (vp.left + vp.right - pw) * 0.5f;
    float py = vp.top + 10.0f * dpi;
    comparePillRect_ = { px, py, px + pw, py + ph };
    bool pillHov = comparePillRect_.Contains(mousePos_.x, mousePos_.y);
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(comparePillRect_), 14.0f * dpi, 14.0f * dpi),
        d2d_.SolidBrush(pillHov ? pal.accent.WithAlpha(0.92f) : ColorF::FromHex(0x181A22, 0.86f)));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(comparePillRect_), 14.0f * dpi, 14.0f * dpi),
        d2d_.SolidBrush(pal.borderStrong), 1.0f);
    const wchar_t* modeTxt = compareWipeMode_
        ? (compareFlipHold_ ? L"⇄ 卷帘叠对 [已闪切 B↔A] · Tab 切并排" : L"⇄ 卷帘叠对 · Tab 切并排 · 按住空格闪切")
        : (compareFlipHold_ ? L"◫ 并排分屏 [已闪切 B↔A] · Tab 切卷帘" : L"◫ 并排分屏 · Tab 切卷帘 · 按住空格闪切");
    d2d_.DrawTextSimple(modeTxt, comparePillRect_, 11.5f * dpi, ColorF::FromHex(0xFFFFFF),
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void ViewerWindow::RenderMinimap(const RectF& vp, const RectF& imgRc, const ThemePalette& pal, float dpi) {
    if (!currentBmp_ || !currentImg_) { minimapRect_ = {}; return; }
    auto* dc = d2d_.DC();
    float maxSide = 148.0f * dpi;
    float aspect = imgRc.Width() / std::max(1.0f, imgRc.Height());
    float mw = (aspect >= 1.0f) ? maxSide : maxSide * aspect;
    float mh = (aspect >= 1.0f) ? maxSide / aspect : maxSide;
    mw = std::max(44.0f * dpi, mw);
    mh = std::max(44.0f * dpi, mh);

    float pad = 14.0f * dpi;
    minimapRect_ = { vp.right - mw - pad, vp.bottom - mh - pad, vp.right - pad, vp.bottom - pad };
    ui::DrawCard(d2d_, minimapRect_.Inflated(4.0f, 4.0f), 8.0f * dpi, pal, true);

    int ow = 0, oh = 0;
    ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
    auto oriMat = ImagePipeline::BuildOrientationMatrix(currentImg_->Width(), currentImg_->Height(), editParams_);
    auto miniMat = D2D1::Matrix3x2F::Scale(mw / std::max(1.0f, static_cast<float>(ow)), mh / std::max(1.0f, static_cast<float>(oh))) *
                   D2D1::Matrix3x2F::Translation(minimapRect_.left, minimapRect_.top);
    dc->PushAxisAlignedClip(ToD2D(minimapRect_), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc->SetTransform(oriMat * miniMat);
    dc->DrawBitmap(currentBmp_.Get(),
        D2D1::RectF(0, 0, static_cast<float>(currentImg_->Width()), static_cast<float>(currentImg_->Height())),
        0.92f, D2D1_INTERPOLATION_MODE_LINEAR);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->PopAxisAlignedClip();

    // Visible viewport rectangle projected into minimap
    float u0 = Clamp((vp.left - imgRc.left) / imgRc.Width(), 0.0f, 1.0f);
    float v0 = Clamp((vp.top - imgRc.top) / imgRc.Height(), 0.0f, 1.0f);
    float u1 = Clamp((vp.right - imgRc.left) / imgRc.Width(), 0.0f, 1.0f);
    float v1 = Clamp((vp.bottom - imgRc.top) / imgRc.Height(), 0.0f, 1.0f);
    RectF vis{ minimapRect_.left + u0 * mw, minimapRect_.top + v0 * mh,
               minimapRect_.left + u1 * mw, minimapRect_.top + v1 * mh };
    dc->FillRectangle(ToD2D(vis), d2d_.SolidBrush(pal.accent.WithAlpha(0.18f)));
    dc->DrawRectangle(ToD2D(vis), d2d_.SolidBrush(pal.accent), 1.8f);
}

void ViewerWindow::RenderEditPanel(const RectF& panelRc, const ThemePalette& pal, float dpi) {
    auto* dc = d2d_.DC();
    dc->FillRectangle(ToD2D(panelRc), d2d_.SolidBrush(pal.panelBg));
    dc->DrawLine(D2D1::Point2F(panelRc.left, panelRc.top), D2D1::Point2F(panelRc.left, panelRc.bottom),
        d2d_.SolidBrush(pal.border), 1.0f);

    d2d_.DrawTextSimple(L"GPU 实时调色与裁剪",
        { panelRc.left + 14.0f * dpi, panelRc.top + 10.0f * dpi, panelRc.right - 14.0f * dpi, panelRc.top + 34.0f * dpi },
        14.5f * dpi, pal.textPrimary, DWRITE_FONT_WEIGHT_SEMI_BOLD);

    if (!editSliderClipRect_.Empty()) {
        dc->PushAxisAlignedClip(ToD2D(editSliderClipRect_), D2D1_ANTIALIAS_MODE_ALIASED);
        for (int i = 0; i < static_cast<int>(editSliders_.size()); ++i) {
            ui::DrawSlider(d2d_, editSliders_[i], pal, dpi, i == hoveredSliderIdx_, i == activeSliderIdx_);
        }
        if (editMaxScrollY_ > 1.0f) {
            float barH = editSliderClipRect_.Height();
            float thumbH = std::max(24.0f * dpi, barH * (barH / (barH + editMaxScrollY_)));
            float t = editScrollY_ / editMaxScrollY_;
            float ty = editSliderClipRect_.top + t * (barH - thumbH);
            RectF sb{ panelRc.right - 5.0f * dpi, ty, panelRc.right - 2.0f * dpi, ty + thumbH };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(sb), 1.5f * dpi, 1.5f * dpi),
                d2d_.SolidBrush(pal.borderStrong));
        }
        dc->PopAxisAlignedClip();
    }

    for (int i = 0; i < static_cast<int>(editButtons_.size()); ++i) {
        if (!editButtons_[i].active && !editButtons_[i].accentTint && i != hoveredEditBtn_ && i != pressedEditBtn_) {
            auto rr = D2D1::RoundedRect(ToD2D(editButtons_[i].rect), 6.0f * dpi, 6.0f * dpi);
            dc->FillRoundedRectangle(rr, d2d_.SolidBrush(pal.surfaceBg));
            dc->DrawRoundedRectangle(rr, d2d_.SolidBrush(pal.border), 1.0f);
        }
        ui::DrawButton(d2d_, editButtons_[i], pal, dpi, i == hoveredEditBtn_, i == pressedEditBtn_);
    }
}

void ViewerWindow::RenderAnimBar(const RectF& vp, const ThemePalette& pal, float dpi) {
    if (!currentImg_ || currentImg_->frames.size() <= 1 || animButtons_.empty()) return;
    float barW = 248.0f * dpi;
    float barH = 38.0f * dpi;
    float bx = (vp.left + vp.right - barW) * 0.5f;
    float by = vp.bottom - barH - 12.0f * dpi;
    RectF card{ bx, by, bx + barW, by + barH };
    ui::DrawCard(d2d_, card, 10.0f * dpi, pal, true);

    for (int i = 0; i < static_cast<int>(animButtons_.size()); ++i) {
        ui::DrawButton(d2d_, animButtons_[i], pal, dpi, i == hoveredAnimBtn_, false);
    }

    wchar_t fbuf[32]{};
    swprintf_s(fbuf, L"%d / %zu", currentFrameIdx_ + 1, currentImg_->frames.size());
    d2d_.DrawTextSimple(fbuf, { bx + 150.0f * dpi, by, bx + barW - 40.0f * dpi, by + barH },
        11.5f * dpi, pal.textSecondary, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void ViewerWindow::Render() {
    EnsureDeviceResources();
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    auto pal = GetThemePalette(IsSystemDarkMode());
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float dpi = GetWindowDpiScale(hwnd_);
    RectF vp = GetViewportRect();

    dc->Clear(ToD2D(fullscreen_ ? ColorF::FromHex(0x0B0B0D) : pal.canvasBg));

    // Main canvas
    dc->PushAxisAlignedClip(ToD2D(vp), D2D1_ANTIALIAS_MODE_ALIASED);
    if (compareMode_ && !editMode_) {
        RenderCompareImages(vp, pal, dpi);
    } else {
        RenderSingleImage(vp, pal, dpi);
    }

    // Hover edge Prev/Next circles
    if (scanner_.Count() > 1 && vp.Contains(mousePos_.x, mousePos_.y)) {
        auto drawNav = [&](const RectF& r, IconId ic) {
            bool nearEdge = std::fabs(mousePos_.x - (r.left + r.right) * 0.5f) < 96.0f * dpi;
            if (!nearEdge) return;
            bool hov = r.Contains(mousePos_.x, mousePos_.y);
            D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F((r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f), r.Width() * 0.5f, r.Height() * 0.5f);
            dc->FillEllipse(el, d2d_.SolidBrush(hov ? pal.surfaceHover : pal.surfaceBg.WithAlpha(0.75f)));
            dc->DrawEllipse(el, d2d_.SolidBrush(pal.borderStrong), 1.0f);
            DrawVectorIcon(d2d_, ic, r.Inflated(-10.0f * dpi, -10.0f * dpi), pal.textPrimary);
        };
        drawNav(prevNavRect_, IconId::PrevArrow);
        drawNav(nextNavRect_, IconId::NextArrow);
    }

    RenderAnimBar(vp, pal, dpi);
    dc->PopAxisAlignedClip();

    // Top toolbar
    if (!fullscreen_ || uiVisibleInFs_) {
        float topH = 48.0f * dpi;
        dc->FillRectangle(D2D1::RectF(0, 0, w, topH), d2d_.SolidBrush(pal.panelBg.WithAlpha(fullscreen_ ? 0.88f : 1.0f)));
        dc->DrawLine(D2D1::Point2F(0, topH), D2D1::Point2F(w, topH), d2d_.SolidBrush(pal.border), 1.0f);
        for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i) {
            ui::DrawButton(d2d_, topButtons_[i], pal, dpi, i == hoveredTopBtn_, i == pressedTopBtn_);
        }
    }

    // Bottom filmstrip
    if (!filmstripRect_.Empty()) {
        filmstrip_.Render(d2d_, filmstripRect_, scanner_, pal, dpi, hoveredFilmIdx_);
    }

    // Right drawer (Edit OR EXIF Info)
    if (!rightPanelRect_.Empty()) {
        if (editMode_) {
            RenderEditPanel(rightPanelRect_, pal, dpi);
        } else if (showInfoPanel_ && currentImg_) {
            InfoPanel::Render(d2d_, rightPanelRect_, currentImg_->meta, currentHist_, pal, dpi);
        }
    }

    // Status bar
    if (!fullscreen_) {
        float statusH = 26.0f * dpi;
        RectF stRc{ 0, h - statusH, w, h };
        dc->FillRectangle(ToD2D(stRc), d2d_.SolidBrush(pal.panelBg));
        dc->DrawLine(D2D1::Point2F(0, stRc.top), D2D1::Point2F(w, stRc.top), d2d_.SolidBrush(pal.border), 1.0f);

        auto mem = GetProcessMemoryStats();
        wchar_t leftTxt[256]{};
        if (currentImg_ && currentImg_->Valid()) {
            swprintf_s(leftTxt, L"  %d / %d   |   %ls   |   %d × %d   |   %ls   |   缩放 %.0f%%",
                scanner_.CurrentIndex() + 1, std::max(1, scanner_.Count()),
                currentImg_->meta.formatName.c_str(),
                currentImg_->Width(), currentImg_->Height(),
                FormatFileSize(currentImg_->meta.fileSize).c_str(),
                zoom_ * 100.0f);
        } else {
            wcscpy_s(leftTxt, L"  就绪 — LitePhotos 极速原生看图");
        }
        d2d_.DrawTextSimple(leftTxt, { 0, stRc.top, w - 240.0f * dpi, stRc.bottom }, 11.5f * dpi, pal.textSecondary);

        wchar_t rightTxt[128]{};
        swprintf_s(rightTxt, L"内存 %.1f MB  ", mem.privateBytes / (1024.0 * 1024.0));
        d2d_.DrawTextSimple(rightTxt, { w - 240.0f * dpi, stRc.top, w, stRc.bottom }, 11.5f * dpi, pal.textSecondary,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // Tooltip
    if (hoveredTopBtn_ >= 0 && hoveredTopBtn_ < static_cast<int>(topButtons_.size()) && !topButtons_[hoveredTopBtn_].tooltip.empty()) {
        const auto& b = topButtons_[hoveredTopBtn_];
        ui::DrawTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom }, { 0, 0, w, h }, pal, dpi);
    }

    if (toast_.Active()) {
        ui::DrawToast(d2d_, toast_, vp, pal, dpi);
    }

    if (!d2d_.EndDraw(true)) {
        EnsureDeviceResources();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void ViewerWindow::OpenFileDialog() {
    if (!ConfirmDiscardEdits()) return;
    std::wstring buf(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"所有支持的图片\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.ico;*.heic;*.heif;*.avif;*.jxl;*.svg;*.tga;*.ppm;*.pgm;*.pbm;*.dng;*.cr2;*.cr3;*.nef;*.arw;*.raf\0所有文件\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        LoadPath(buf.c_str());
    }
}

void ViewerWindow::SaveEdited(bool saveAsCopy, int resizeW, int resizeH) {
    if (!currentImg_ || currentImg_->isSvg || currentImg_->frames.empty()) return;
    PixelBuffer baked;
    if (!ImagePipeline::BakeEditedImage(d2d_, currentImg_->frames[currentFrameIdx_].pixels, editParams_, baked, resizeW, resizeH)) {
        toast_.Show(L"图像烘焙失败", 2000, true);
        SetTimer(hwnd_, kToastTimerId, 2100, nullptr);
        Render();
        return;
    }

    std::wstring dstPath;
    if (!saveAsCopy && scanner_.CurrentEntry()) {
        dstPath = scanner_.CurrentEntry()->path;
        // Guard against unsupported format overwrite (e.g. .webp without WIC WebP encoder)
        if (ImageCodec::GetExtensionLower(dstPath) == L".webp" && !ImageCodec::IsWebpEncodeSupported()) {
            toast_.Show(L"当前系统不支持 WebP 编码，请使用「另存副本」保存为 PNG/JPG", 3000, true);
            SetTimer(hwnd_, kToastTimerId, 3100, nullptr);
            Render();
            return;
        }
        if (!verifyPending_) {
            std::wstring warn = L"确认覆盖原文件 \"" + currentImg_->meta.fileName +
                L"\"？\n\n覆盖保存将使用编辑后的像素原子替换原图，不会保留原文件的 EXIF 元数据与 ICC 色彩配置；如需保留原图请改用「另存副本」。";
            int ans = MessageBoxW(hwnd_, warn.c_str(), L"LitePhotos 覆盖保存确认",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (ans != IDYES) return;
        }
    } else {
        std::wstring buf(4096, L'\0');
        std::wstring stem = currentImg_->meta.fileName;
        auto dot = stem.find_last_of(L'.');
        if (dot != std::wstring::npos) stem = stem.substr(0, dot);
        std::wstring defName = stem + L"_edited";
        wcsncpy_s(buf.data(), buf.size(), defName.c_str(), _TRUNCATE);

        bool hasWebp = ImageCodec::IsWebpEncodeSupported();
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = hasWebp
            ? L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0WebP 图像 (*.webp)\0*.webp\0BMP 图像 (*.bmp)\0*.bmp\0TIFF 图像 (*.tiff)\0*.tiff\0"
            : L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0BMP 图像 (*.bmp)\0*.bmp\0TIFF 图像 (*.tiff)\0*.tiff\0";
        ofn.lpstrFile = buf.data();
        ofn.nMaxFile = static_cast<DWORD>(buf.size());
        ofn.lpstrDefExt = L"";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (!GetSaveFileNameW(&ofn)) return;
        static const wchar_t* kExtsWebp[] = { L"png", L"jpg", L"webp", L"bmp", L"tiff" };
        static const wchar_t* kExtsNoWebp[] = { L"png", L"jpg", L"bmp", L"tiff" };
        size_t maxF = hasWebp ? 5 : 4;
        size_t fi = (ofn.nFilterIndex >= 1 && ofn.nFilterIndex <= maxF) ? (ofn.nFilterIndex - 1) : 0;
        dstPath = EnsureFileExtension(buf.c_str(), hasWebp ? kExtsWebp[fi] : kExtsNoWebp[fi]);
    }

    if (ImageCodec::SaveImageFile(baked, dstPath, ImageSaveFormat::Auto, settings_.jpegSaveQuality)) {
        toast_.Show(L"保存成功: " + dstPath.substr(dstPath.find_last_of(L"\\/") + 1));
        if (!saveAsCopy) {
            scanner_.ClearCache();
            filmstrip_.InvalidatePath(dstPath);
            LoadCurrentEntry();
        } else {
            editsSavedAsCopy_ = true;
        }
    } else {
        toast_.Show(L"保存失败", 2200, true);
    }
    SetTimer(hwnd_, kToastTimerId, 2300, nullptr);
    Render();
}

void ViewerWindow::ExportCurrentFramePng() {
    if (!currentImg_ || currentImg_->frames.empty()) return;
    std::wstring buf(4096, L'\0');
    wchar_t defName[64]{};
    swprintf_s(defName, L"frame_%03d.png", currentFrameIdx_ + 1);
    wcsncpy_s(buf.data(), buf.size(), defName, _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"PNG 图像 (*.png)\0*.png\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        std::wstring dst = EnsureFileExtension(buf.c_str(), L"png");
        if (ImageCodec::SaveImageFile(currentImg_->frames[currentFrameIdx_].pixels, dst, ImageSaveFormat::Png)) {
            toast_.Show(L"已导出当前帧");
            SetTimer(hwnd_, kToastTimerId, 2000, nullptr);
            Render();
        }
    }
}

void ViewerWindow::DeleteCurrentToRecycleBin() {
    const auto* e = scanner_.CurrentEntry();
    if (!e) return;
    std::wstring dblNull = e->path;
    dblNull.push_back(L'\0');
    dblNull.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = hwnd_;
    op.wFunc = FO_DELETE;
    op.pFrom = dblNull.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        int idx = scanner_.CurrentIndex();
        scanner_.RemoveEntryAt(idx);
        toast_.Show(L"已移入回收站");
        SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
        if (!scanner_.Empty()) {
            LoadCurrentEntry();
        } else {
            currentImg_.reset();
            currentBmp_.Reset();
            svgDoc_.Reset();
            SetWindowTextW(hwnd_, L"LitePhotos — 极速原生看图");
            LayoutUI();
            Render();
        }
    }
}

void ViewerWindow::SetAsDesktopWallpaper() {
    const auto* e = scanner_.CurrentEntry();
    if (!e) return;
    if (SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(e->path.c_str()),
        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE)) {
        toast_.Show(L"已设为桌面壁纸");
    } else {
        toast_.Show(L"设置壁纸失败", 2000, true);
    }
    SetTimer(hwnd_, kToastTimerId, 2100, nullptr);
    Render();
}

void ViewerWindow::ToggleFullscreen() {
    fullscreen_ = !fullscreen_;
    if (fullscreen_) {
        savedStyle_ = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
        GetWindowPlacement(hwnd_, &savedPlacement_);
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(mon, &mi);
        SetWindowLongPtrW(hwnd_, GWL_STYLE, savedStyle_ & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(hwnd_, HWND_TOP,
            mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        uiVisibleInFs_ = false;
    } else {
        KillTimer(hwnd_, kFsHideTimerId);
        SetWindowLongPtrW(hwnd_, GWL_STYLE, savedStyle_);
        SetWindowPlacement(hwnd_, &savedPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        uiVisibleInFs_ = true;
    }
    LayoutUI();
    if (fitMode_) FitToWindow();
    Render();
}

void ViewerWindow::ToggleSlideshow() {
    if (scanner_.Count() <= 1) return;
    slideshow_ = !slideshow_;
    if (slideshow_) {
        SetTimer(hwnd_, kSlideTimerId, static_cast<UINT>(settings_.slideshowIntervalMs), nullptr);
        toast_.Show(L"幻灯片放映已开启 (Esc 停止)", 1800);
    } else {
        KillTimer(hwnd_, kSlideTimerId);
        toast_.Show(L"幻灯片放映已停止", 1500);
    }
    SetTimer(hwnd_, kToastTimerId, 1900, nullptr);
    LayoutUI();
    Render();
}

void ViewerWindow::CancelOcrWorker() {
    ocrCancel_.store(true);
    if (ocrThread_.joinable()) ocrThread_.join();
    ocrCancel_.store(false);
}

void ViewerWindow::RunOcr(bool forceReRun) {
    if (!currentImg_ || currentImg_->isSvg || currentImg_->frames.empty()) return;
    if (ocrActive_ && !forceReRun) {
        CancelOcrWorker();
        ocrActive_ = false;
        LayoutUI();
        Render();
        return;
    }
    CancelOcrWorker();
    toast_.Show(L"正在隔离进程执行 [" + OcrEngine::TierShortName(ocrTier_) + L"] 识别...", 15000);
    InvalidateRect(hwnd_, nullptr, FALSE);

    // Match displayed geometry (rotation/flip/straighten) so OCR word boxes align 100% with the viewport!
    PixelBuffer ocrInput;
    bool hasGeom = ((editParams_.rotationQuarter % 4) != 0 || editParams_.flipH || editParams_.flipV ||
                    std::fabs(editParams_.straightenDeg) > 0.05f);
    if (hasGeom) {
        EditParams geomOnly{};
        geomOnly.rotationQuarter = editParams_.rotationQuarter;
        geomOnly.flipH = editParams_.flipH;
        geomOnly.flipV = editParams_.flipV;
        geomOnly.straightenDeg = editParams_.straightenDeg;
        if (!ImagePipeline::BakeEditedImage(d2d_, currentImg_->frames[currentFrameIdx_].pixels, geomOnly, ocrInput)) {
            ocrInput = currentImg_->frames[currentFrameIdx_].pixels;
        }
    } else {
        ocrInput = currentImg_->frames[currentFrameIdx_].pixels;
    }

    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    opts.tier = ocrTier_;
    if (opts.preferredLang.empty() && !settings_.ocrLang.empty()) opts.preferredLang = settings_.ocrLang;

    uint64_t seq = ++ocrJobSeq_;
    HWND target = hwnd_;
    ocrThread_ = std::thread([this, img = std::move(ocrInput), opts, seq, target]() {
        OcrResult res = OcrEngine::RecognizeIsolated(img, opts, &ocrCancel_);
        if (ocrCancel_.load()) return;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            pendingOcrResult_ = std::move(res);
            pendingOcrSeq_ = seq;
        }
        PostMessageW(target, WM_APP_VIEW_OCR_DONE, 0, 0);
    });
}

void ViewerWindow::ApplyCropAspect(float aspect) {
    if (!currentImg_ || !currentImg_->Valid()) return;
    editParams_.hasCrop = true;
    editsSavedAsCopy_ = false;
    if (aspect <= 0.0f) {
        editParams_.cropNorm = { 0.08f, 0.08f, 0.92f, 0.92f };
    } else {
        int ow = 0, oh = 0;
        ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
        float imgAspect = static_cast<float>(ow) / static_cast<float>(std::max(1, oh));
        float rw = 0.84f, rh = 0.84f;
        if (aspect > imgAspect) rh = rw * (imgAspect / aspect);
        else rw = rh * (aspect / imgAspect);
        editParams_.cropNorm = { 0.5f - rw * 0.5f, 0.5f - rh * 0.5f, 0.5f + rw * 0.5f, 0.5f + rh * 0.5f };
    }
    LayoutUI();
    Render();
}

void ViewerWindow::LaunchSiblingLiteSnip(bool pinMode) {
    if (!currentImg_ || !currentImg_->Valid()) return;
    std::wstring snipExe = GetExeDir() + L"\\LiteSnip.exe";
    if (GetFileAttributesW(snipExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        toast_.Show(L"未找到同目录下的 LiteSnip.exe", 2200, true);
        SetTimer(hwnd_, kToastTimerId, 2300, nullptr);
        Render();
        return;
    }

    std::wstring targetPath;
    const auto* entry = scanner_.CurrentEntry();
    bool canUseDirectFile = (!currentImg_->isSvg && !editParams_.HasAnyChanges() &&
                             entry != nullptr && currentImg_->frames.size() == 1);
    if (canUseDirectFile) {
        targetPath = entry->path;
    } else {
        PixelBuffer handoffPb;
        if (currentImg_->isSvg && svgDoc_) {
            int rw = Clamp(static_cast<int>(std::lround(currentImg_->Width() * std::max(1.0f, zoom_))), 64, 4096);
            int rh = Clamp(static_cast<int>(std::lround(currentImg_->Height() * std::max(1.0f, zoom_))), 64, 4096);
            d2d_.RenderOffscreen(rw, rh, [&](ID2D1DeviceContext5* dc) {
                dc->Clear(D2D1::ColorF(0, 0.0f));
                float sx = static_cast<float>(rw) / std::max(1, currentImg_->Width());
                float sy = static_cast<float>(rh) / std::max(1, currentImg_->Height());
                dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy));
                dc->DrawSvgDocument(svgDoc_.Get());
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
            }, handoffPb);
        } else if (!currentImg_->frames.empty()) {
            if (editParams_.HasAnyChanges()) {
                ImagePipeline::BakeEditedImage(d2d_, currentImg_->frames[currentFrameIdx_].pixels, editParams_, handoffPb);
            } else {
                handoffPb = currentImg_->frames[currentFrameIdx_].pixels;
            }
        }

        if (handoffPb.Valid()) {
            wchar_t tmpDir[MAX_PATH]{};
            DWORD n = GetTempPathW(MAX_PATH, tmpDir);
            std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(tmpDir, n) : GetLocalAppDataDir();
            if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
            targetPath = dir + L"\\LitePhotos_Snip_" + std::to_wstring(GetTickCount64()) + L".png";
            if (!ImageCodec::SaveImageFile(handoffPb, targetPath, ImageSaveFormat::Png)) {
                targetPath.clear();
            }
        }
    }

    if (targetPath.empty()) {
        toast_.Show(L"无法准备联动图像缓存", 2000, true);
        SetTimer(hwnd_, kToastTimerId, 2100, nullptr);
        Render();
        return;
    }

    std::wstring cmd = L"\"" + snipExe + L"\" " + (pinMode ? L"--pin \"" : L"--edit \"") + targetPath + L"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(snipExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        toast_.Show(pinMode ? L"已送入 LiteSnip 桌面置顶贴图" : L"已送入 LiteSnip 标注编辑器", 1800);
    } else {
        toast_.Show(L"启动 LiteSnip 失败", 2000, true);
    }
    SetTimer(hwnd_, kToastTimerId, 1900, nullptr);
    Render();
}

void ViewerWindow::HandleCommand(int cmd) {
    if (cmd >= VC_PRESET_BASE && cmd < VC_PRESET_BASE + 7) {
        editParams_.preset = static_cast<PhotoFilterPreset>(cmd - VC_PRESET_BASE);
        editsSavedAsCopy_ = false;
        InvalidateColorChain();
        LayoutUI();
        Render();
        return;
    }

    switch (cmd) {
    case VC_OPEN: OpenFileDialog(); return;
    case VC_ZOOM_IN: ZoomAtPoint(1.25f, { (GetViewportRect().left + GetViewportRect().right) * 0.5f, (GetViewportRect().top + GetViewportRect().bottom) * 0.5f }); return;
    case VC_ZOOM_OUT: ZoomAtPoint(1.0f / 1.25f, { (GetViewportRect().left + GetViewportRect().right) * 0.5f, (GetViewportRect().top + GetViewportRect().bottom) * 0.5f }); return;
    case VC_ZOOM_FIT: FitToWindow(true); LayoutUI(); Render(); return;
    case VC_ZOOM_100: ZoomToActual(true); LayoutUI(); return;
    case VC_ROT_L:
        editParams_.rotationQuarter = (editParams_.rotationQuarter + 3) % 4;
        editsSavedAsCopy_ = false;
        ocrActive_ = false;
        if (!verifyPending_) rotAnimDeg_ = Clamp(rotAnimDeg_ + 90.0f, -180.0f, 180.0f);
        if (fitMode_) FitToWindow(true);
        else StartViewTween(zoom_, pan_);
        Render();
        return;
    case VC_ROT_R:
        editParams_.rotationQuarter = (editParams_.rotationQuarter + 1) % 4;
        editsSavedAsCopy_ = false;
        ocrActive_ = false;
        if (!verifyPending_) rotAnimDeg_ = Clamp(rotAnimDeg_ - 90.0f, -180.0f, 180.0f);
        if (fitMode_) FitToWindow(true);
        else StartViewTween(zoom_, pan_);
        Render();
        return;
    case VC_SNIP_ANNOTATE: LaunchSiblingLiteSnip(false); return;
    case VC_SNIP_PIN:      LaunchSiblingLiteSnip(true);  return;
    case VC_FLIP_H: editParams_.flipH = !editParams_.flipH; editsSavedAsCopy_ = false; ocrActive_ = false; LayoutUI(); Render(); return;
    case VC_FLIP_V: editParams_.flipV = !editParams_.flipV; editsSavedAsCopy_ = false; ocrActive_ = false; LayoutUI(); Render(); return;
    case VC_EDIT_TOGGLE:
        editMode_ = !editMode_;
        if (editMode_) { showInfoPanel_ = false; compareMode_ = false; }
        LayoutUI();
        if (fitMode_) FitToWindow();
        Render();
        return;
    case VC_COMPARE_TOGGLE:
        compareMode_ = !compareMode_;
        if (compareMode_) {
            editMode_ = false;
            LoadCompareSecondImage(compareCustomPath_);
            if (!compareImg_) {
                PickCompareImageDialog();
                if (!compareImg_) compareMode_ = false;
            }
        } else {
            compareBmp_.Reset();
            compareSvgDoc_.Reset();
            compareImg_.reset();
            compareCustomPath_.clear();
            compareFlipHold_ = false;
            draggingWipe_ = false;
        }
        LayoutUI();
        if (fitMode_) FitToWindow(true);
        Render();
        return;
    case VC_COMPARE_MODE_SWITCH:
        if (compareMode_) {
            compareWipeMode_ = !compareWipeMode_;
            LayoutUI();
            if (fitMode_) FitToWindow(true);
            Render();
        }
        return;
    case VC_OCR: RunOcr(); return;
    case VC_BG_CYCLE:
        settings_.transparencyBg = (settings_.transparencyBg + 1) % 3;
        SettingsStore::SavePhotos(settings_);
        Render();
        return;
    case VC_FILMSTRIP_TOGGLE:
        showFilmstrip_ = !showFilmstrip_;
        settings_.showFilmstrip = showFilmstrip_;
        SettingsStore::SavePhotos(settings_);
        LayoutUI();
        if (fitMode_) FitToWindow();
        Render();
        return;
    case VC_INFO_TOGGLE:
        showInfoPanel_ = !showInfoPanel_;
        if (showInfoPanel_) {
            editMode_ = false;
            if (currentImg_ && !currentImg_->isSvg && !currentImg_->frames.empty() && !currentHist_.valid) {
                currentHist_ = ImageCodec::ComputeHistogram(currentImg_->frames[currentFrameIdx_].pixels);
            }
        }
        settings_.showInfoPanel = showInfoPanel_;
        SettingsStore::SavePhotos(settings_);
        LayoutUI();
        if (fitMode_) FitToWindow();
        Render();
        return;
    case VC_SLIDESHOW: ToggleSlideshow(); return;
    case VC_FULLSCREEN: ToggleFullscreen(); return;
    case VC_COPY:
        if (currentImg_ && !currentImg_->isSvg && !currentImg_->frames.empty()) {
            PixelBuffer out;
            bool ok = editParams_.HasAnyChanges()
                ? ImagePipeline::BakeEditedImage(d2d_, currentImg_->frames[currentFrameIdx_].pixels, editParams_, out)
                : (out = currentImg_->frames[currentFrameIdx_].pixels, true);
            if (ok && ClipboardUtil::CopyImage(out, hwnd_)) {
                toast_.Show(L"已复制图像到剪贴板");
                SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
                Render();
            }
        }
        return;
    case VC_DELETE: DeleteCurrentToRecycleBin(); return;

    case VC_CROP_FREE: ApplyCropAspect(0.0f); return;
    case VC_CROP_1_1: ApplyCropAspect(1.0f); return;
    case VC_CROP_4_3: ApplyCropAspect(4.0f / 3.0f); return;
    case VC_CROP_3_2: ApplyCropAspect(1.5f); return;
    case VC_CROP_16_9: ApplyCropAspect(16.0f / 9.0f); return;
    case VC_CROP_CLEAR: editParams_.hasCrop = false; editsSavedAsCopy_ = false; LayoutUI(); Render(); return;
    case VC_EDIT_RESET: editParams_.ResetAll(); editsSavedAsCopy_ = false; InvalidateColorChain(); LayoutUI(); if (fitMode_) FitToWindow(); Render(); return;
    case VC_EDIT_SAVE_OVERWRITE: SaveEdited(false); return;
    case VC_EDIT_SAVE_COPY: SaveEdited(true); return;
    case VC_EDIT_RESIZE_HALF:
        if (currentImg_) {
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            RectF cn = editParams_.hasCrop ? editParams_.cropNorm.Normalized() : RectF{ 0, 0, 1, 1 };
            int cw = std::max(1, static_cast<int>(std::lround(cn.Width() * ow)));
            int ch = std::max(1, static_cast<int>(std::lround(cn.Height() * oh)));
            SaveEdited(true, std::max(1, cw / 2), std::max(1, ch / 2));
        }
        return;
    case VC_EDIT_RESIZE_1080:
        if (currentImg_) {
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            RectF cn = editParams_.hasCrop ? editParams_.cropNorm.Normalized() : RectF{ 0, 0, 1, 1 };
            int cw = std::max(1, static_cast<int>(std::lround(cn.Width() * ow)));
            int ch = std::max(1, static_cast<int>(std::lround(cn.Height() * oh)));
            double s = 1920.0 / static_cast<double>(std::max(1, std::max(cw, ch)));
            if (s < 1.0) SaveEdited(true, std::max(1, static_cast<int>(std::lround(cw * s))), std::max(1, static_cast<int>(std::lround(ch * s))));
            else SaveEdited(true);
        }
        return;

    case VC_ANIM_PREV: animPlaying_ = false; UpdateAnimTimer(); StepAnimFrame(-1); LayoutUI(); return;
    case VC_ANIM_NEXT: animPlaying_ = false; UpdateAnimTimer(); StepAnimFrame(1); LayoutUI(); return;
    case VC_ANIM_PLAY: animPlaying_ = !animPlaying_; UpdateAnimTimer(); LayoutUI(); Render(); return;
    case VC_ANIM_SPEED:
        if (animSpeed_ < 0.8f) animSpeed_ = 1.0f;
        else if (animSpeed_ < 1.5f) animSpeed_ = 2.0f;
        else animSpeed_ = 0.5f;
        UpdateAnimTimer();
        LayoutUI();
        Render();
        return;
    case VC_ANIM_EXPORT_FRAME: ExportCurrentFramePng(); return;
    default: break;
    }
}

void ViewerWindow::ShowContextMenu(POINT ptScreen) {
    EnableDarkModeForAppMenus(IsSystemDarkMode());
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, VC_OPEN, L"打开图片... (Ctrl+O)");
    AppendMenuW(menu, MF_STRING, VC_CTX_PASTE_CLIP, L"粘贴剪贴板图片 (Ctrl+V)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, VC_COPY, L"复制图像 (Ctrl+C)");
    AppendMenuW(menu, MF_STRING, VC_SNIP_ANNOTATE, L"送入 LiteSnip 标注编辑器... (Ctrl+Shift+A)");
    AppendMenuW(menu, MF_STRING, VC_SNIP_PIN, L"送入 LiteSnip 桌面置顶贴图 (Ctrl+Shift+P)");
    if (scanner_.CurrentEntry()) {
        AppendMenuW(menu, MF_STRING, VC_CTX_COPY_PATH, L"复制文件路径 (Ctrl+Shift+C)");
        AppendMenuW(menu, MF_STRING, VC_CTX_OPEN_EXPLORER, L"在资源管理器中显示");
        AppendMenuW(menu, MF_STRING, VC_CTX_SET_WALLPAPER, L"设为桌面壁纸");
        AppendMenuW(menu, MF_STRING, VC_CTX_PROPERTIES, L"文件属性...");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, VC_OCR, L"OCR 识别文字 (O)");
    HMENU ocrSub = CreatePopupMenu();
    AppendMenuW(ocrSub, MF_STRING | (ocrTier_ == OcrTier::Auto ? MF_CHECKED : 0), VC_CTX_OCR_TIER_AUTO, L"Auto (D→B→A 优先高精度自动回退)");
    AppendMenuW(ocrSub, MF_STRING | (ocrTier_ == OcrTier::TierD_VisionApi ? MF_CHECKED : 0), VC_CTX_OCR_TIER_D, L"使用 Tier D: 视觉大模型 API");
    AppendMenuW(ocrSub, MF_STRING | (ocrTier_ == OcrTier::TierB_OnnxPPOCR ? MF_CHECKED : 0), VC_CTX_OCR_TIER_B, L"使用 Tier B: PP-OCRv4 离线高精度");
    AppendMenuW(ocrSub, MF_STRING | (ocrTier_ == OcrTier::TierA_WinNative ? MF_CHECKED : 0), VC_CTX_OCR_TIER_A, L"使用 Tier A: Windows 原生快识");
    AppendMenuW(ocrSub, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(ocrSub, MF_STRING, VC_CTX_OCR_OPEN_INI, L"配置 OCR / API (settings.ini)...");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(ocrSub), L"OCR 识别引擎 (D / B / A)");
    if (ocrActive_ && !ocrResult_.fullText.empty()) {
        AppendMenuW(menu, MF_STRING, VC_CTX_OCR_COPY_ALL, L"复制全部 OCR 识别文字");
    }
    AppendMenuW(menu, MF_STRING | (editMode_ ? MF_CHECKED : 0), VC_EDIT_TOGGLE, L"GPU 编辑与裁剪面板");
    AppendMenuW(menu, MF_STRING | (compareMode_ ? MF_CHECKED : 0), VC_COMPARE_TOGGLE, L"双图对比模式 (C)");
    if (compareMode_) {
        AppendMenuW(menu, MF_STRING | (compareWipeMode_ ? MF_CHECKED : 0), VC_COMPARE_MODE_SWITCH, L"卷帘分割线叠对 (Tab 切换并排分屏)");
    }
    AppendMenuW(menu, MF_STRING, VC_CTX_COMPARE_PICK, L"选择对比的第二张图片...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU sortMenu = CreatePopupMenu();
    AppendMenuW(sortMenu, MF_STRING | (scanner_.CurrentOrder() == SortOrder::NameNatural ? MF_CHECKED : 0), VC_CTX_SORT_NAME, L"按名称 (自然排序)");
    AppendMenuW(sortMenu, MF_STRING | (scanner_.CurrentOrder() == SortOrder::ModifiedDesc ? MF_CHECKED : 0), VC_CTX_SORT_DATE, L"按修改日期 (最新优先)");
    AppendMenuW(sortMenu, MF_STRING | (scanner_.CurrentOrder() == SortOrder::SizeDesc ? MF_CHECKED : 0), VC_CTX_SORT_SIZE, L"按文件大小 (从大到小)");
    AppendMenuW(sortMenu, MF_STRING | (scanner_.CurrentOrder() == SortOrder::TypeAsc ? MF_CHECKED : 0), VC_CTX_SORT_TYPE, L"按文件类型");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sortMenu), L"目录排序方式");

    AppendMenuW(menu, MF_STRING | (settings_.wheelZooms ? MF_CHECKED : 0), VC_CTX_WHEEL_TOGGLE, L"鼠标滚轮用于缩放 (取消则为切图)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, VC_DELETE, L"删除到回收站 (Delete)");

    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, ptScreen.x, ptScreen.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case VC_CTX_PASTE_CLIP: LoadFromClipboard(); break;
    case VC_CTX_COPY_PATH:
        if (auto* e = scanner_.CurrentEntry()) {
            ClipboardUtil::CopyText(e->path, hwnd_);
            toast_.Show(L"已复制文件路径");
            SetTimer(hwnd_, kToastTimerId, 1600, nullptr);
            Render();
        }
        break;
    case VC_CTX_OPEN_EXPLORER:
        if (auto* e = scanner_.CurrentEntry()) {
            std::wstring arg = L"/select,\"" + e->path + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    case VC_CTX_SET_WALLPAPER: SetAsDesktopWallpaper(); break;
    case VC_CTX_PROPERTIES:
        if (auto* e = scanner_.CurrentEntry()) {
            SHELLEXECUTEINFOW sei{ sizeof(sei) };
            sei.fMask = SEE_MASK_INVOKEIDLIST;
            sei.hwnd = hwnd_;
            sei.lpVerb = L"properties";
            sei.lpFile = e->path.c_str();
            ShellExecuteExW(&sei);
        }
        break;
    case VC_CTX_WHEEL_TOGGLE:
        settings_.wheelZooms = !settings_.wheelZooms;
        SettingsStore::SavePhotos(settings_);
        toast_.Show(settings_.wheelZooms ? L"滚轮行为：缩放图片" : L"滚轮行为：切换上/下一张");
        SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
        Render();
        break;
    case VC_CTX_SORT_NAME: scanner_.Resort(SortOrder::NameNatural); Render(); break;
    case VC_CTX_SORT_DATE: scanner_.Resort(SortOrder::ModifiedDesc); Render(); break;
    case VC_CTX_SORT_SIZE: scanner_.Resort(SortOrder::SizeDesc); Render(); break;
    case VC_CTX_SORT_TYPE: scanner_.Resort(SortOrder::TypeAsc); Render(); break;
    case VC_CTX_OCR_COPY_ALL:
        ClipboardUtil::CopyText(ocrResult_.fullText, hwnd_);
        toast_.Show(L"已复制全部识别文字");
        SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
        Render();
        break;
    case VC_CTX_OCR_TIER_AUTO: ocrTier_ = OcrTier::Auto; RunOcr(true); break;
    case VC_CTX_OCR_TIER_A:    ocrTier_ = OcrTier::TierA_WinNative; RunOcr(true); break;
    case VC_CTX_OCR_TIER_B:    ocrTier_ = OcrTier::TierB_OnnxPPOCR; RunOcr(true); break;
    case VC_CTX_OCR_TIER_D:    ocrTier_ = OcrTier::TierD_VisionApi; RunOcr(true); break;
    case VC_CTX_OCR_OPEN_INI: {
        std::wstring snipExe = GetExeDir() + L"\\LiteSnip.exe";
        if (GetFileAttributesW(snipExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
            std::wstring cmdStr = L"\"" + snipExe + L"\" --settings --tab-ocr";
            STARTUPINFOW si{ sizeof(si) };
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(snipExe.c_str(), cmdStr.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                break;
            }
        }
        SettingsStore::EnsureOcrIniTemplate();
        ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + SettingsStore::GetIniPath() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        break;
    }
    case VC_CTX_COMPARE_PICK:
        PickCompareImageDialog();
        break;
    default:
        if (cmd > 0) HandleCommand(cmd);
        break;
    }
}

LRESULT CALLBACK ViewerWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ViewerWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<ViewerWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<ViewerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT ViewerWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    float dpi = GetWindowDpiScale(hwnd_);

    switch (msg) {
    case WM_SIZE: {
        if (wp == SIZE_MINIMIZED) {
            TrimProcessMemory();
            return 0;
        }
        UINT nw = LOWORD(lp), nh = HIWORD(lp);
        if (nw > 0 && nh > 0) {
            d2d_.Resize(nw, nh);
            LayoutUI();
            if (fitMode_) FitToWindow();
            Render();
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Render();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_FILMSTRIP_THUMB_READY:
        if (!filmstripRect_.Empty()) Render();
        return 0;

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        std::wstring path = QueryDropFirstFile(hDrop);
        DragFinish(hDrop);
        if (!path.empty() && ConfirmDiscardEdits()) {
            LoadPath(path);
        }
        return 0;
    }

    case WM_APP_VIEW_OCR_DONE: {
        bool valid = false;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            if (pendingOcrSeq_ == ocrJobSeq_) {
                ocrResult_ = std::move(pendingOcrResult_);
                valid = true;
            }
        }
        if (valid) {
            if (ocrResult_.success && !ocrResult_.fullText.empty()) {
                ocrActive_ = true;
                ClipboardUtil::CopyText(ocrResult_.fullText, hwnd_);
                std::wstring tip = ocrResult_.engineName + L" 完成 (" + std::to_wstring(ocrResult_.elapsedMs) +
                    L" ms)，已复制 " + std::to_wstring(ocrResult_.fullText.size()) + L" 字 (点击词块可单独复制)";
                if (!ocrResult_.fallbackNote.empty()) tip += L" | " + ocrResult_.fallbackNote;
                toast_.Show(std::move(tip), 3200);
            } else {
                ocrActive_ = false;
                std::wstring err = !ocrResult_.errorMessage.empty()
                    ? (ocrResult_.engineName + L" 失败: " + ocrResult_.errorMessage)
                    : L"未识别到文字 (可右键切换 D / B / A 引擎)";
                toast_.Show(std::move(err), 3200, true);
            }
            SetTimer(hwnd_, kToastTimerId, 3300, nullptr);
            LayoutUI();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        compareOriginalHold_ = false;
        compareFlipHold_ = false;
        draggingWipe_ = false;
        activeSliderIdx_ = -1;
        draggingCrop_ = false;
        cropDragCorner_ = -1;
        draggingMinimap_ = false;
        panning_ = false;
        pressedTopBtn_ = -1;
        pressedEditBtn_ = -1;
        return 0;

    case WM_DPICHANGED: {
        const auto* rc = reinterpret_cast<const RECT*>(lp);
        if (rc) {
            SetWindowPos(hwnd_, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        LayoutUI();
        if (fitMode_) FitToWindow();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_SETTINGCHANGE:
        RefreshThemeCache();
        ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_MOUSEMOVE: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        mousePos_ = { mx, my };
        lastMouseMoveTick_ = GetTickCount64();

        if (fullscreen_) {
            bool wantUi = (my <= 56.0f * dpi);
            if (wantUi != uiVisibleInFs_) {
                uiVisibleInFs_ = wantUi;
                LayoutUI();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            if (uiVisibleInFs_) SetTimer(hwnd_, kFsHideTimerId, 2400, nullptr);
        }

        // Update active edit slider
        if (activeSliderIdx_ >= 0 && activeSliderIdx_ < static_cast<int>(editSliders_.size())) {
            auto& sl = editSliders_[activeSliderIdx_];
            float t = Clamp((mx - sl.trackRect.left) / std::max(1.0f, sl.trackRect.Width()), 0.0f, 1.0f);
            sl.value = Lerp(sl.minVal, sl.maxVal, t);
            switch (sl.id) {
            case SL_EXPOSURE:    editParams_.exposure = sl.value; break;
            case SL_BRIGHTNESS:  editParams_.brightness = sl.value; break;
            case SL_CONTRAST:    editParams_.contrast = sl.value; break;
            case SL_SATURATION:  editParams_.saturation = sl.value; break;
            case SL_TEMPERATURE: editParams_.temperature = sl.value; break;
            case SL_TINT:        editParams_.tint = sl.value; break;
            case SL_HIGHLIGHTS:  editParams_.highlights = sl.value; break;
            case SL_SHADOWS:     editParams_.shadows = sl.value; break;
            case SL_SHARPEN:     editParams_.sharpen = sl.value; break;
            case SL_VIGNETTE:    editParams_.vignette = sl.value; break;
            case SL_STRAIGHTEN:  editParams_.straightenDeg = sl.value; break;
            }
            editsSavedAsCopy_ = false;
            InvalidateColorChain();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Dragging crop box corners/body
        if (draggingCrop_ && currentImg_ && currentImg_->Valid()) {
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            RectF imgRc = GetImageScreenRect(ow, oh);
            float u = Clamp((mx - imgRc.left) / std::max(1.0f, imgRc.Width()), 0.0f, 1.0f);
            float v = Clamp((my - imgRc.top) / std::max(1.0f, imgRc.Height()), 0.0f, 1.0f);
            RectF cn = editParams_.cropNorm;
            if (cropDragCorner_ == 0) { cn.left = std::min(u, cn.right - 0.05f); cn.top = std::min(v, cn.bottom - 0.05f); }
            else if (cropDragCorner_ == 1) { cn.right = std::max(u, cn.left + 0.05f); cn.top = std::min(v, cn.bottom - 0.05f); }
            else if (cropDragCorner_ == 2) { cn.right = std::max(u, cn.left + 0.05f); cn.bottom = std::max(v, cn.top + 0.05f); }
            else if (cropDragCorner_ == 3) { cn.left = std::min(u, cn.right - 0.05f); cn.bottom = std::max(v, cn.top + 0.05f); }
            else if (cropDragCorner_ == 4) {
                float du = (mx - cropDragStart_.x) / std::max(1.0f, imgRc.Width());
                float dv = (my - cropDragStart_.y) / std::max(1.0f, imgRc.Height());
                float cw = cropDragOrig_.Width(), ch = cropDragOrig_.Height();
                cn.left = Clamp(cropDragOrig_.left + du, 0.0f, 1.0f - cw);
                cn.top = Clamp(cropDragOrig_.top + dv, 0.0f, 1.0f - ch);
                cn.right = cn.left + cw;
                cn.bottom = cn.top + ch;
            }
            editParams_.cropNorm = cn;
            editsSavedAsCopy_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Dragging compare wipe divider
        if (draggingWipe_ && compareMode_ && compareWipeMode_) {
            RectF vp = GetViewportRect();
            wipeRatio_ = Clamp((mx - vp.left) / std::max(1.0f, vp.Width()), 0.02f, 0.98f);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Dragging minimap navigator
        if (draggingMinimap_ && !minimapRect_.Empty() && currentImg_) {
            StopViewTween();
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            float u = Clamp((mx - minimapRect_.left) / minimapRect_.Width(), 0.0f, 1.0f);
            float v = Clamp((my - minimapRect_.top) / minimapRect_.Height(), 0.0f, 1.0f);
            pan_.x = (0.5f - u) * ow * zoom_;
            pan_.y = (0.5f - v) * oh * zoom_;
            targetPan_ = pan_;
            fitMode_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Panning zoomed image
        if (panning_) {
            StopViewTween();
            pan_.x += mx - lastDragPt_.x;
            pan_.y += my - lastDragPt_.y;
            targetPan_ = pan_;
            lastDragPt_ = { static_cast<LONG>(mx), static_cast<LONG>(my) };
            fitMode_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Hover hit tests (zero redundant redraws when cursor moves over blank viewport!)
        int ht = -1, he = -1, hs = -1, ha = -1, hf = -1;
        for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i)
            if (!topButtons_[i].isSeparator && topButtons_[i].rect.Contains(mx, my)) { ht = i; break; }
        for (int i = 0; i < static_cast<int>(editButtons_.size()); ++i)
            if (editButtons_[i].rect.Contains(mx, my)) { he = i; break; }
        if (editMode_ && editSliderClipRect_.Contains(mx, my)) {
            for (int i = 0; i < static_cast<int>(editSliders_.size()); ++i)
                if (editSliders_[i].trackRect.Inflated(8.0f * dpi, 10.0f * dpi).Contains(mx, my)) { hs = i; break; }
        }
        for (int i = 0; i < static_cast<int>(animButtons_.size()); ++i)
            if (animButtons_[i].rect.Contains(mx, my)) { ha = i; break; }
        if (!filmstripRect_.Empty())
            hf = filmstrip_.HitTest({ mx, my }, filmstripRect_, scanner_.Count(), dpi);

        int navMask = 0;
        if (scanner_.Count() > 1 && GetViewportRect().Contains(mx, my)) {
            if (std::fabs(mx - (prevNavRect_.left + prevNavRect_.right) * 0.5f) < 96.0f * dpi) {
                navMask |= 1;
                if (prevNavRect_.Contains(mx, my)) navMask |= 2;
            }
            if (std::fabs(mx - (nextNavRect_.left + nextNavRect_.right) * 0.5f) < 96.0f * dpi) {
                navMask |= 4;
                if (nextNavRect_.Contains(mx, my)) navMask |= 8;
            }
        }

        if (compareMode_ && !editMode_ && GetViewportRect().Contains(mx, my)) {
            if (comparePillRect_.Contains(mx, my)) navMask |= 16;
            if (compareWipeMode_) {
                RectF vp = GetViewportRect();
                float splitX = vp.left + vp.Width() * Clamp(wipeRatio_, 0.02f, 0.98f);
                if (std::fabs(mx - splitX) <= 18.0f * dpi) navMask |= 32;
            }
        }

        bool dirty = (ht != hoveredTopBtn_ || he != hoveredEditBtn_ || hs != hoveredSliderIdx_ ||
                      ha != hoveredAnimBtn_ || hf != hoveredFilmIdx_ || navMask != edgeNavVisualState_);
        hoveredTopBtn_ = ht;
        hoveredEditBtn_ = he;
        hoveredSliderIdx_ = hs;
        hoveredAnimBtn_ = ha;
        hoveredFilmIdx_ = hf;
        edgeNavVisualState_ = navMask;
        if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        SetFocus(hwnd_);

        // Top bar
        for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i) {
            if (!topButtons_[i].isSeparator && topButtons_[i].enabled && topButtons_[i].rect.Contains(mx, my)) {
                pressedTopBtn_ = i;
                Render();
                return 0;
            }
        }

        // Edit drawer buttons & sliders
        if (editMode_ && rightPanelRect_.Contains(mx, my)) {
            for (int i = 0; i < static_cast<int>(editButtons_.size()); ++i) {
                if (editButtons_[i].enabled && editButtons_[i].rect.Contains(mx, my)) {
                    if (editButtons_[i].id == VC_COMPARE_ORIG_HOLD) {
                        compareOriginalHold_ = true;
                        SetCapture(hwnd_);
                        Render();
                        return 0;
                    }
                    pressedEditBtn_ = i;
                    Render();
                    return 0;
                }
            }
            if (editSliderClipRect_.Contains(mx, my)) {
                for (int i = 0; i < static_cast<int>(editSliders_.size()); ++i) {
                    if (editSliders_[i].trackRect.Inflated(8.0f * dpi, 10.0f * dpi).Contains(mx, my)) {
                        activeSliderIdx_ = i;
                        SetCapture(hwnd_);
                        SendMessageW(hwnd_, WM_MOUSEMOVE, wp, lp);
                        return 0;
                    }
                }
            }
            return 0;
        }

        // Filmstrip click
        if (!filmstripRect_.Empty() && filmstripRect_.Contains(mx, my)) {
            int idx = filmstrip_.HitTest({ mx, my }, filmstripRect_, scanner_.Count(), dpi);
            if (idx >= 0 && idx != scanner_.CurrentIndex() && ConfirmDiscardEdits()) {
                scanner_.SetCurrentIndex(idx);
                LoadCurrentEntry();
            }
            return 0;
        }

        // Anim bar buttons
        for (const auto& ab : animButtons_) {
            if (ab.rect.Contains(mx, my)) {
                HandleCommand(ab.id);
                return 0;
            }
        }

        // Edge navigation arrows
        if (scanner_.Count() > 1) {
            if (prevNavRect_.Contains(mx, my)) { Navigate(-1); return 0; }
            if (nextNavRect_.Contains(mx, my)) { Navigate(1); return 0; }
        }

        // Minimap drag
        if (!minimapRect_.Empty() && minimapRect_.Contains(mx, my)) {
            draggingMinimap_ = true;
            SetCapture(hwnd_);
            SendMessageW(hwnd_, WM_MOUSEMOVE, wp, lp);
            return 0;
        }

        // OCR word click
        if (ocrActive_ && ocrResult_.success && currentImg_) {
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            RectF imgRc = GetImageScreenRect(ow, oh);
            for (const auto& ln : ocrResult_.lines) {
                for (const auto& wd : ln.words) {
                    RectF wb{ imgRc.left + wd.bounds.left * zoom_, imgRc.top + wd.bounds.top * zoom_,
                              imgRc.left + wd.bounds.right * zoom_, imgRc.top + wd.bounds.bottom * zoom_ };
                    if (wb.Contains(mx, my)) {
                        ClipboardUtil::CopyText(wd.text, hwnd_);
                        toast_.Show(L"已复制文字: " + wd.text, 1600);
                        SetTimer(hwnd_, kToastTimerId, 1700, nullptr);
                        Render();
                        return 0;
                    }
                }
            }
        }

        // Crop box handles
        if (editMode_ && editParams_.hasCrop && currentImg_) {
            int ow = 0, oh = 0;
            ImagePipeline::GetOrientedSize(currentImg_->Width(), currentImg_->Height(), editParams_, ow, oh);
            RectF imgRc = GetImageScreenRect(ow, oh);
            RectF cn = editParams_.cropNorm.Normalized();
            RectF cr{ imgRc.left + cn.left * imgRc.Width(), imgRc.top + cn.top * imgRc.Height(),
                      imgRc.left + cn.right * imgRc.Width(), imgRc.top + cn.bottom * imgRc.Height() };
            PointF corners[4] = { { cr.left, cr.top }, { cr.right, cr.top }, { cr.right, cr.bottom }, { cr.left, cr.bottom } };
            for (int c = 0; c < 4; ++c) {
                if (std::hypot(mx - corners[c].x, my - corners[c].y) <= 12.0f * dpi) {
                    draggingCrop_ = true;
                    cropDragCorner_ = c;
                    SetCapture(hwnd_);
                    return 0;
                }
            }
            if (cr.Contains(mx, my)) {
                draggingCrop_ = true;
                cropDragCorner_ = 4;
                cropDragStart_ = { mx, my };
                cropDragOrig_ = cn;
                SetCapture(hwnd_);
                return 0;
            }
        }

        // Compare mode top switcher pill & wipe slider grab
        if (compareMode_ && !editMode_ && GetViewportRect().Contains(mx, my)) {
            if (comparePillRect_.Contains(mx, my)) {
                HandleCommand(VC_COMPARE_MODE_SWITCH);
                return 0;
            }
            if (compareWipeMode_) {
                RectF vp = GetViewportRect();
                float splitX = vp.left + vp.Width() * Clamp(wipeRatio_, 0.02f, 0.98f);
                if (std::fabs(mx - splitX) <= 18.0f * dpi) {
                    draggingWipe_ = true;
                    SetCapture(hwnd_);
                    return 0;
                }
            }
        }

        // Default canvas pan
        if (GetViewportRect().Contains(mx, my)) {
            panning_ = true;
            lastDragPt_ = { static_cast<LONG>(mx), static_cast<LONG>(my) };
            SetCapture(hwnd_);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));

        if (compareOriginalHold_) {
            compareOriginalHold_ = false;
            ReleaseCapture();
            Render();
            return 0;
        }
        if (activeSliderIdx_ >= 0) { activeSliderIdx_ = -1; ReleaseCapture(); Render(); return 0; }
        if (draggingWipe_) { draggingWipe_ = false; ReleaseCapture(); Render(); return 0; }
        if (draggingCrop_) { draggingCrop_ = false; cropDragCorner_ = -1; ReleaseCapture(); Render(); return 0; }
        if (draggingMinimap_) { draggingMinimap_ = false; ReleaseCapture(); return 0; }
        if (panning_) { panning_ = false; ReleaseCapture(); return 0; }

        if (pressedTopBtn_ >= 0) {
            int cmd = -1;
            if (pressedTopBtn_ < static_cast<int>(topButtons_.size()) && topButtons_[pressedTopBtn_].rect.Contains(mx, my))
                cmd = topButtons_[pressedTopBtn_].id;
            pressedTopBtn_ = -1;
            if (cmd > 0) HandleCommand(cmd);
            else Render();
            return 0;
        }
        if (pressedEditBtn_ >= 0) {
            int cmd = -1;
            if (pressedEditBtn_ < static_cast<int>(editButtons_.size()) && editButtons_[pressedEditBtn_].rect.Contains(mx, my))
                cmd = editButtons_[pressedEditBtn_].id;
            pressedEditBtn_ = -1;
            if (cmd > 0) HandleCommand(cmd);
            else Render();
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        // Double click slider to reset it to 0
        if (editMode_ && editSliderClipRect_.Contains(mx, my)) {
            for (auto& sl : editSliders_) {
                if (sl.trackRect.Inflated(8.0f * dpi, 10.0f * dpi).Contains(mx, my)) {
                    sl.value = sl.defaultVal;
                    switch (sl.id) {
                    case SL_EXPOSURE: editParams_.exposure = 0; break;
                    case SL_BRIGHTNESS: editParams_.brightness = 0; break;
                    case SL_CONTRAST: editParams_.contrast = 0; break;
                    case SL_SATURATION: editParams_.saturation = 0; break;
                    case SL_TEMPERATURE: editParams_.temperature = 0; break;
                    case SL_TINT: editParams_.tint = 0; break;
                    case SL_HIGHLIGHTS: editParams_.highlights = 0; break;
                    case SL_SHADOWS: editParams_.shadows = 0; break;
                    case SL_SHARPEN: editParams_.sharpen = 0; break;
                    case SL_VIGNETTE: editParams_.vignette = 0; break;
                    case SL_STRAIGHTEN: editParams_.straightenDeg = 0; break;
                    }
                    editsSavedAsCopy_ = false;
                    InvalidateColorChain();
                    Render();
                    return 0;
                }
            }
        }
        // Double click canvas toggles Fit <-> 100% smoothly
        if (GetViewportRect().Contains(mx, my)) {
            if (fitMode_) ZoomToActual(true);
            else { FitToWindow(true); LayoutUI(); Render(); }
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{};
        GetCursorPos(&pt);
        ShowContextMenu(pt);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        POINT pt{ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
        ScreenToClient(hwnd_, &pt);
        PointF cpos{ static_cast<float>(pt.x), static_cast<float>(pt.y) };

        if (editMode_ && !editSliderClipRect_.Empty() && editSliderClipRect_.Contains(cpos.x, cpos.y) && editMaxScrollY_ > 0.0f) {
            editScrollY_ = Clamp(editScrollY_ + (delta > 0 ? -36.0f * dpi : 36.0f * dpi), 0.0f, editMaxScrollY_);
            LayoutUI();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        if (!filmstripRect_.Empty() && filmstripRect_.Contains(cpos.x, cpos.y)) {
            filmstrip_.ScrollBy(delta > 0 ? -120.0f * dpi : 120.0f * dpi, scanner_.Count(), filmstripRect_.Width(), dpi);
            Render();
            return 0;
        }
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (settings_.wheelZooms || ctrl) {
            ZoomAtPoint(delta > 0 ? 1.18f : (1.0f / 1.18f), cpos);
        } else {
            Navigate(delta > 0 ? -1 : 1);
        }
        return 0;
    }

    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_ESCAPE) {
            if (slideshow_) { ToggleSlideshow(); return 0; }
            if (fullscreen_) { ToggleFullscreen(); return 0; }
            if (ocrActive_) { ocrActive_ = false; LayoutUI(); Render(); return 0; }
            if (editMode_) { HandleCommand(VC_EDIT_TOGGLE); return 0; }
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == VK_LEFT || wp == VK_PRIOR) { Navigate(-1); return 0; }
        if (wp == VK_RIGHT || wp == VK_NEXT) { Navigate(1); return 0; }
        if (wp == VK_HOME && scanner_.Count() > 0 && ConfirmDiscardEdits()) { scanner_.SetCurrentIndex(0); LoadCurrentEntry(); return 0; }
        if (wp == VK_END && scanner_.Count() > 0 && ConfirmDiscardEdits()) { scanner_.SetCurrentIndex(scanner_.Count() - 1); LoadCurrentEntry(); return 0; }
        if (wp == VK_F11) { ToggleFullscreen(); return 0; }
        if (wp == VK_F5) { ToggleSlideshow(); return 0; }
        if (wp == VK_DELETE) { DeleteCurrentToRecycleBin(); return 0; }
        if (wp == VK_TAB && compareMode_ && !editMode_) {
            HandleCommand(VC_COMPARE_MODE_SWITCH);
            return 0;
        }
        if (wp == VK_SPACE) {
            if (compareMode_ && !editMode_ && !(currentImg_ && currentImg_->isAnimated)) {
                if (!compareFlipHold_) {
                    compareFlipHold_ = true;
                    Render();
                }
                return 0;
            }
            if (currentImg_ && currentImg_->isAnimated) HandleCommand(VC_ANIM_PLAY);
            else Navigate(1);
            return 0;
        }
        if (wp == VK_OEM_COMMA) { HandleCommand(VC_ANIM_PREV); return 0; }
        if (wp == VK_OEM_PERIOD) { HandleCommand(VC_ANIM_NEXT); return 0; }
        if (wp == VK_OEM_PLUS || wp == VK_ADD) { HandleCommand(VC_ZOOM_IN); return 0; }
        if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) { HandleCommand(VC_ZOOM_OUT); return 0; }
        if (wp == '0') { HandleCommand(VC_ZOOM_FIT); return 0; }
        if (wp == '1') { HandleCommand(VC_ZOOM_100); return 0; }
        if (wp == VK_OEM_5 && editMode_) { compareOriginalHold_ = true; Render(); return 0; } // '\'

        if (ctrl) {
            if (shift && wp == 'A') { LaunchSiblingLiteSnip(false); return 0; }
            if (shift && wp == 'P') { LaunchSiblingLiteSnip(true);  return 0; }
            if (wp == 'O') { OpenFileDialog(); return 0; }
            if (wp == 'V') { LoadFromClipboard(); return 0; }
            if (wp == 'C' && shift && scanner_.CurrentEntry()) {
                ClipboardUtil::CopyText(scanner_.CurrentEntry()->path, hwnd_);
                toast_.Show(L"已复制文件路径");
                SetTimer(hwnd_, kToastTimerId, 1600, nullptr);
                Render();
                return 0;
            }
            if (wp == 'C') { HandleCommand(VC_COPY); return 0; }
            if (wp == 'S') { SaveEdited(true); return 0; }
            if (wp == 'E') { HandleCommand(VC_EDIT_TOGGLE); return 0; }
        } else {
            switch (wp) {
            case 'Q': HandleCommand(VC_ROT_L); return 0;
            case 'E': HandleCommand(VC_ROT_R); return 0;
            case 'H': HandleCommand(VC_FLIP_H); return 0;
            case 'V': HandleCommand(VC_FLIP_V); return 0;
            case 'I': HandleCommand(VC_INFO_TOGGLE); return 0;
            case 'F': HandleCommand(VC_FILMSTRIP_TOGGLE); return 0;
            case 'B': HandleCommand(VC_BG_CYCLE); return 0;
            case 'C': HandleCommand(VC_COMPARE_TOGGLE); return 0;
            case 'O': HandleCommand(VC_OCR); return 0;
            default: break;
            }
        }
        break;
    }

    case WM_KEYUP:
        if (wp == VK_OEM_5 && compareOriginalHold_) {
            compareOriginalHold_ = false;
            Render();
            return 0;
        }
        if (wp == VK_SPACE && compareFlipHold_) {
            compareFlipHold_ = false;
            Render();
            return 0;
        }
        break;

    case WM_KILLFOCUS:
        if (compareFlipHold_ || compareOriginalHold_) {
            compareFlipHold_ = false;
            compareOriginalHold_ = false;
            Render();
        }
        return 0;

    case WM_TIMER:
        if (wp == kViewTweenTimerId) {
            TickViewTween();
        } else if (wp == kAnimTimerId) {
            StepAnimFrame(1);
            UpdateAnimTimer();
        } else if (wp == kSlideTimerId) {
            Navigate(1);
        } else if (wp == kToastTimerId) {
            KillTimer(hwnd_, kToastTimerId);
            Render();
        } else if (wp == kFsHideTimerId) {
            KillTimer(hwnd_, kFsHideTimerId);
            if (fullscreen_ && mousePos_.y > 56.0f * dpi) {
                uiVisibleInFs_ = false;
                LayoutUI();
                Render();
            }
        } else if (wp == kVerifyTimerId) {
            KillTimer(hwnd_, kVerifyTimerId);
            if (verifyPending_ && !verifyOutPng_.empty()) {
                PixelBuffer snap;
                d2d_.SetNextFrameCaptureTarget(&snap);
                Render();
                if (snap.Valid()) {
                    ImageCodec::SaveImageFile(snap, verifyOutPng_, ImageSaveFormat::Png);
                }
            }
            verifyPending_ = false;
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
        return 0;

    case WM_CLOSE:
        if (!ConfirmDiscardEdits()) return 0;
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        CancelOcrWorker();
        StopViewTween();
        KillTimer(hwnd_, kAnimTimerId);
        KillTimer(hwnd_, kSlideTimerId);
        KillTimer(hwnd_, kToastTimerId);
        KillTimer(hwnd_, kFsHideTimerId);
        filmstrip_.Shutdown();
        scanner_.Shutdown();
        InvalidateColorChain();
        currentBmp_.Reset();
        compareBmp_.Reset();
        svgDoc_.Reset();
        compareSvgDoc_.Reset();
        currentImg_.reset();
        compareImg_.reset();
        d2d_.Shutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
