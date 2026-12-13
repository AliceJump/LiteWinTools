#include "snip/EditorWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/ImageCodec.h"
#include "core/Settings.h"
#include "core/MemoryGuard.h"
#include <commdlg.h>
#include <shellapi.h>
#include <cmath>

namespace lite {

namespace {
constexpr wchar_t kEditorClass[] = L"LiteSnip_EditorWindow";
constexpr UINT_PTR kToastTimerId = 100;
constexpr UINT_PTR kVerifyTimerId = 101;
constexpr UINT WM_APP_ED_OCR_DONE = WM_APP + 43;
constexpr UINT WM_APP_ED_COMMIT_TEXT = WM_APP + 44;
constexpr UINT WM_APP_ED_CANCEL_TEXT = WM_APP + 45;
int g_editorCount = 0;

enum EdCmd {
    ED_NEW_CAPTURE = 1,
    ED_OPEN_FILE,
    ED_TOOL_SELECT,
    ED_TOOL_RECT,
    ED_TOOL_ELLIPSE,
    ED_TOOL_LINE,
    ED_TOOL_ARROW,
    ED_TOOL_PEN,
    ED_TOOL_HIGHLIGHT,
    ED_TOOL_MOSAIC,
    ED_TOOL_MOSAIC_BRUSH,
    ED_TOOL_BLUR,
    ED_TOOL_REDACT,
    ED_TOOL_TEXT,
    ED_TOOL_STEP,
    ED_UNDO,
    ED_REDO,
    ED_CROP,
    ED_ROTATE_R,
    ED_FLIP_H,
    ED_BEAUTIFY,
    ED_OCR,
    ED_PIN,
    ED_COPY,
    ED_QUICKSAVE,
    ED_SAVEAS,
    // Sub-bar commands
    ED_WIDTH_S,
    ED_WIDTH_M,
    ED_WIDTH_L,
    ED_OCR_COPY_ALL,
    ED_OCR_REDACT_TOGGLE,
    ED_OCR_TIER_A,
    ED_OCR_TIER_B,
    ED_OCR_TIER_D,
    ED_OCR_SWITCH_LANG,
    ED_OCR_CLOSE,
    ED_CROP_APPLY,
    ED_CROP_CANCEL
};
} // namespace

int EditorWindow::ActiveCount() noexcept {
    return g_editorCount;
}

bool EditorWindow::Create(HINSTANCE hInst, PixelBuffer image, std::wstring title, Callbacks cb,
                          const std::wstring& verifyOutPng, UINT verifyCloseMs) {
    auto* w = new EditorWindow();
    if (!w->Init(hInst, std::move(image), std::move(title), std::move(cb))) {
        delete w;
        return false;
    }
    if (verifyCloseMs > 0 && w->hwnd_) {
        w->verifyOutPng_ = verifyOutPng;
        w->verifyPending_ = true;
        SetTimer(w->hwnd_, kVerifyTimerId, std::max<UINT>(300, verifyCloseMs), nullptr);
    }
    return true;
}

bool EditorWindow::Init(HINSTANCE hInst, PixelBuffer image, std::wstring title, Callbacks cb) {
    HICON hIconLg = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hIcon = hIconLg ? hIconLg : LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = hIconSm ? hIconSm : wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kEditorClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    hInst_ = hInst;
    callbacks_ = std::move(cb);
    sourcePixels_ = std::move(image);
    if (sourcePixels_.Valid() && !sourcePixels_.premultiplied) {
        sourcePixels_.ConvertToPremultiplied();
    }

    auto settings = SettingsStore::LoadSnip();
    auto ocrCfg = SettingsStore::LoadOcr();
    beautifyShadow_ = settings.beautifyShadow;
    activeColor_ = ColorF::FromHex(settings.lastAnnoColorHex, 1.0f);
    strokeWidth_ = Clamp(settings.lastStrokeWidth, 1.0f, 24.0f);
    fontSize_ = Clamp(settings.lastFontSize, 10.0f, 72.0f);
    ocrLang_ = !ocrCfg.lang.empty() ? ocrCfg.lang : (!settings.ocrLang.empty() ? settings.ocrLang : L"zh-Hans-CN");
    ocrTier_ = ocrCfg.defaultTier;

    paletteColors_ = {
        ColorF::FromHex(0xFF3B30), // Red
        ColorF::FromHex(0xFF9500), // Orange
        ColorF::FromHex(0xFFCC00), // Yellow
        ColorF::FromHex(0x34C759), // Green
        ColorF::FromHex(0x00C7BE), // Teal
        ColorF::FromHex(0x0A84FF), // Blue
        ColorF::FromHex(0xAF52DE), // Purple
        ColorF::FromHex(0xFFFFFF), // White
        ColorF::FromHex(0x1C1C1E)  // Black
    };

    float dpi = GetWindowDpiScale(nullptr);
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int winW = Clamp(sourcePixels_.Valid() ? sourcePixels_.width + DipToPx(120, dpi) : DipToPx(1060, dpi),
                     DipToPx(940, dpi), static_cast<int>(screenW * 0.88));
    int winH = Clamp(sourcePixels_.Valid() ? sourcePixels_.height + DipToPx(180, dpi) : DipToPx(680, dpi),
                     DipToPx(580, dpi), static_cast<int>(screenH * 0.88));

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        kEditorClass, title.empty() ? L"LiteSnip 编辑器" : title.c_str(),
        WS_OVERLAPPEDWINDOW,
        (screenW - winW) / 2, (screenH - winH) / 2, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    if (hIconLg) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconLg));
    if (hIconSm) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSm));

    ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);
    if (!d2d_.Initialize(hwnd_)) {
        DestroyWindow(hwnd_);
        return false;
    }

    ++g_editorCount;
    RebuildSourceBitmap();
    LayoutUI();
    FitCanvas();

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    Render();
    return true;
}

void EditorWindow::RebuildSourceBitmap() {
    sourceBitmap_.Reset();
    if (sourcePixels_.Valid() && d2d_.IsValid()) {
        sourceBitmap_ = d2d_.CreateBitmapFromPixels(sourcePixels_);
        bitmapGen_ = d2d_.DeviceGeneration();
    }
}

void EditorWindow::EnsureDeviceResources() {
    if (d2d_.IsValid() && bitmapGen_ != d2d_.DeviceGeneration()) {
        RebuildSourceBitmap();
    }
}

void EditorWindow::PushImageUndoState() {
    if (!sourcePixels_.Valid()) return;
    imgUndoStack_.push_back({ sourcePixels_, annotations_.Items() });
    if (imgUndoStack_.size() > 8) {
        imgUndoStack_.erase(imgUndoStack_.begin());
    }
    imgRedoStack_.clear();
}

void EditorWindow::FitCanvas() {
    if (!sourcePixels_.Valid() || d2d_.Width() == 0 || d2d_.Height() == 0) return;
    float dpi = GetWindowDpiScale(hwnd_);
    float topBarH = 92.0f * dpi;
    float statusH = 28.0f * dpi;
    float availW = std::max(64.0f, static_cast<float>(d2d_.Width()) - 48.0f * dpi);
    float availH = std::max(64.0f, static_cast<float>(d2d_.Height()) - topBarH - statusH - 40.0f * dpi);

    float sx = availW / static_cast<float>(sourcePixels_.width);
    float sy = availH / static_cast<float>(sourcePixels_.height);
    zoom_ = std::min({ 1.0f, sx, sy });
    zoom_ = Clamp(zoom_, 0.05f, 8.0f);
    pan_ = { 0.0f, 0.0f };
}

void EditorWindow::LayoutUI() {
    topButtons_.clear();
    colorSwatches_.clear();
    float dpi = GetWindowDpiScale(hwnd_);
    float w = static_cast<float>(d2d_.Width());
    float padX = 10.0f * dpi;
    float row1Y = 8.0f * dpi;
    float btnH = 34.0f * dpi;
    float btnW = 34.0f * dpi;
    float gap = 3.0f * dpi;
    float x = padX;

    auto addBtn = [&](int id, IconId icon, const wchar_t* label, const wchar_t* tip,
                      float customW = 0.0f, bool active = false, bool enabled = true, bool accent = false) {
        float bw = customW > 0 ? customW : btnW;
        topButtons_.push_back({ id, icon, label ? label : L"", tip ? tip : L"", { x, row1Y, x + bw, row1Y + btnH }, active, enabled, false, false, accent });
        x += bw + gap;
    };
    auto addSep = [&]() {
        topButtons_.push_back({ 0, IconId::None, L"", L"", { x, row1Y, x + 8.0f * dpi, row1Y + btnH }, false, false, true });
        x += 8.0f * dpi + gap;
    };

    if (callbacks_.onNewCapture) {
        addBtn(ED_NEW_CAPTURE, IconId::RegionSelect, L"新建", L"新建区域截图 (Ctrl+N)", 68.0f * dpi, false, true, true);
    }
    addBtn(ED_OPEN_FILE, IconId::OpenFile, L"", L"打开图片 (Ctrl+O)");
    addSep();

    addBtn(ED_TOOL_SELECT, IconId::CursorSelect, L"", L"选择/移动标注 (V)", 0, activeTool_ == AnnotationTool::Select);
    addBtn(ED_TOOL_RECT, IconId::RectShape, L"", L"矩形 (1)", 0, activeTool_ == AnnotationTool::Rect);
    addBtn(ED_TOOL_ELLIPSE, IconId::EllipseShape, L"", L"椭圆 (2)", 0, activeTool_ == AnnotationTool::Ellipse);
    addBtn(ED_TOOL_ARROW, IconId::ArrowTool, L"", L"箭头 (3)", 0, activeTool_ == AnnotationTool::Arrow);
    addBtn(ED_TOOL_LINE, IconId::LineTool, L"", L"直线 (4)", 0, activeTool_ == AnnotationTool::Line);
    addBtn(ED_TOOL_PEN, IconId::PenTool, L"", L"自由画笔 (5)", 0, activeTool_ == AnnotationTool::Pen);
    addBtn(ED_TOOL_HIGHLIGHT, IconId::HighlighterTool, L"", L"荧光笔 (6)", 0, activeTool_ == AnnotationTool::Highlighter);
    addBtn(ED_TOOL_MOSAIC, IconId::MosaicTool, L"", L"矩形马赛克打码 (7)", 0, activeTool_ == AnnotationTool::Mosaic);
    addBtn(ED_TOOL_MOSAIC_BRUSH, IconId::MosaicBrush, L"", L"涂抹打码画笔 (M，Shift+滚轮或 [ ] 调粗细)", 0, activeTool_ == AnnotationTool::MosaicBrush);
    addBtn(ED_TOOL_BLUR, IconId::BlurTool, L"", L"高斯模糊打码 (8)", 0, activeTool_ == AnnotationTool::Blur);
    addBtn(ED_TOOL_REDACT, IconId::RedactBlack, L"", L"涂黑隐私遮盖 (9)", 0, activeTool_ == AnnotationTool::Redact);
    addBtn(ED_TOOL_TEXT, IconId::TextTool, L"", L"文字标注 (T)", 0, activeTool_ == AnnotationTool::Text);
    addBtn(ED_TOOL_STEP, IconId::StepNumber, L"", L"步骤序号 ①②③ (N)", 0, activeTool_ == AnnotationTool::Step);
    addSep();

    addBtn(ED_UNDO, IconId::Undo, L"", L"撤销 (Ctrl+Z)", 0, false, CanUndoAny());
    addBtn(ED_REDO, IconId::Redo, L"", L"重做 (Ctrl+Y)", 0, false, CanRedoAny());

    // Right-aligned output buttons on Row 1 (plenty of breathing room, zero overlap!)
    float rx = w - padX;
    auto addRight = [&](int id, IconId icon, const wchar_t* label, const wchar_t* tip, float bw, bool accent = false) {
        rx -= bw;
        topButtons_.push_back({ id, icon, label ? label : L"", tip ? tip : L"", { rx, row1Y, rx + bw, row1Y + btnH }, false, sourcePixels_.Valid(), false, false, accent });
        rx -= gap;
    };
    addRight(ED_SAVEAS, IconId::Save, L"另存", L"另存为... (Ctrl+S)", 64.0f * dpi, false);
    addRight(ED_QUICKSAVE, IconId::Folder, L"快存", L"一键保存到截图目录 (Ctrl+Shift+S)", 64.0f * dpi, false);
    addRight(ED_COPY, IconId::Copy, L"复制", L"复制到剪贴板 (Ctrl+C)", 66.0f * dpi, true);

    // Row 2: Style sub-bar (left) + Image/OCR/Pin actions (right), OR Crop / OCR action bar
    float row2Y = 50.0f * dpi;
    float subH = 30.0f * dpi;
    float sx = padX;

    if (cropMode_) {
        topButtons_.push_back({ ED_CROP_APPLY, IconId::Check, L"应用裁剪 (Enter)", L"确认裁剪", { sx, row2Y, sx + 132.0f * dpi, row2Y + subH }, false, true, false, false, true });
        sx += 138.0f * dpi;
        topButtons_.push_back({ ED_CROP_CANCEL, IconId::Close, L"取消裁剪 (Esc)", L"退出裁剪", { sx, row2Y, sx + 120.0f * dpi, row2Y + subH } });
    } else if (ocrActive_) {
        topButtons_.push_back({ ED_OCR_COPY_ALL, IconId::Copy, L"复制全部文字", L"复制所有识别结果", { sx, row2Y, sx + 112.0f * dpi, row2Y + subH }, false, !ocrResult_.fullText.empty(), false, false, true });
        sx += 118.0f * dpi;
        topButtons_.push_back({ ED_OCR_REDACT_TOGGLE, IconId::RedactBlack, ocrRedactMode_ ? L"点击词涂黑: 开" : L"点击词涂黑: 关", L"开启后点击识别出的任意文字块直接涂黑脱敏", { sx, row2Y, sx + 124.0f * dpi, row2Y + subH }, ocrRedactMode_, true });
        sx += 130.0f * dpi;
        topButtons_.push_back({ ED_OCR_TIER_D, IconId::None, L"D视觉", L"使用 Tier D 视觉大模型 API", { sx, row2Y, sx + 52.0f * dpi, row2Y + subH }, ocrResult_.tierUsed == OcrTier::TierD_VisionApi });
        sx += 56.0f * dpi;
        topButtons_.push_back({ ED_OCR_TIER_B, IconId::None, L"B离线", L"使用 Tier B PP-OCRv4 离线模型", { sx, row2Y, sx + 52.0f * dpi, row2Y + subH }, ocrResult_.tierUsed == OcrTier::TierB_OnnxPPOCR });
        sx += 56.0f * dpi;
        topButtons_.push_back({ ED_OCR_TIER_A, IconId::None, L"A快识", L"使用 Tier A Windows 原生识别", { sx, row2Y, sx + 52.0f * dpi, row2Y + subH }, ocrResult_.tierUsed == OcrTier::TierA_WinNative });
        sx += 58.0f * dpi;
        std::wstring langBtn = (ocrLang_ == L"zh-Hans-CN") ? L"中/英" : L"EN";
        topButtons_.push_back({ ED_OCR_SWITCH_LANG, IconId::OcrText, langBtn, L"切换 Tier A 识别语言并重新识别", { sx, row2Y, sx + 66.0f * dpi, row2Y + subH } });
        sx += 72.0f * dpi;
        topButtons_.push_back({ ED_OCR_CLOSE, IconId::Close, L"退出", L"关闭文字浮层", { sx, row2Y, sx + 62.0f * dpi, row2Y + subH } });
    } else {
        // Color swatches + stroke width presets on left of Row 2
        float swSz = 26.0f * dpi;
        for (size_t i = 0; i < paletteColors_.size(); ++i) {
            colorSwatches_.push_back({ sx, row2Y + (subH - swSz) * 0.5f, sx + swSz, row2Y + (subH + swSz) * 0.5f });
            sx += swSz + 3.0f * dpi;
        }
        sx += 10.0f * dpi;
        topButtons_.push_back({ ED_WIDTH_S, IconId::None, L"细", L"细线宽 (2px)", { sx, row2Y, sx + 32.0f * dpi, row2Y + subH }, strokeWidth_ <= 2.5f });
        sx += 36.0f * dpi;
        topButtons_.push_back({ ED_WIDTH_M, IconId::None, L"中", L"中等线宽 (4px)", { sx, row2Y, sx + 32.0f * dpi, row2Y + subH }, strokeWidth_ > 2.5f && strokeWidth_ <= 5.0f });
        sx += 36.0f * dpi;
        topButtons_.push_back({ ED_WIDTH_L, IconId::None, L"粗", L"粗线宽 (7px)", { sx, row2Y, sx + 32.0f * dpi, row2Y + subH }, strokeWidth_ > 5.0f });

        // Image transform, Beautify, OCR, Pin right-aligned on Row 2
        float rx2 = w - padX;
        auto addR2 = [&](int id, IconId ic, const wchar_t* lbl, const wchar_t* tip, float bw, bool active = false) {
            rx2 -= bw;
            topButtons_.push_back({ id, ic, lbl ? lbl : L"", tip ? tip : L"", { rx2, row2Y, rx2 + bw, row2Y + subH }, active, sourcePixels_.Valid() });
            rx2 -= 4.0f * dpi;
        };
        if (callbacks_.onPinImage) addR2(ED_PIN, IconId::PinScreen, L"贴图", L"贴图置顶到桌面 (P)", 62.0f * dpi);
        addR2(ED_OCR, IconId::OcrText, L"OCR", L"OCR 文字识别与脱敏 (O)", 64.0f * dpi, ocrActive_);
        addR2(ED_BEAUTIFY, IconId::BeautifyShadow, L"美化", L"圆角阴影美化导出", 62.0f * dpi, beautifyShadow_);
        addR2(ED_FLIP_H, IconId::FlipH, L"", L"水平翻转", 32.0f * dpi);
        addR2(ED_ROTATE_R, IconId::RotateRight, L"", L"顺时针旋转 90°", 32.0f * dpi);
        addR2(ED_CROP, IconId::CropTool, L"裁剪", L"二次裁剪", 62.0f * dpi, cropMode_);
    }
}

PointF EditorWindow::ScreenToImage(PointF pt) const {
    float dpi = GetWindowDpiScale(hwnd_);
    float topBarH = 88.0f * dpi;
    float statusH = 28.0f * dpi;
    float cx = static_cast<float>(d2d_.Width()) * 0.5f + pan_.x;
    float cy = topBarH + (static_cast<float>(d2d_.Height()) - topBarH - statusH) * 0.5f + pan_.y;
    float iw = static_cast<float>(sourcePixels_.width);
    float ih = static_cast<float>(sourcePixels_.height);
    return { (pt.x - cx) / zoom_ + iw * 0.5f, (pt.y - cy) / zoom_ + ih * 0.5f };
}

PointF EditorWindow::ImageToScreen(PointF pt) const {
    float dpi = GetWindowDpiScale(hwnd_);
    float topBarH = 88.0f * dpi;
    float statusH = 28.0f * dpi;
    float cx = static_cast<float>(d2d_.Width()) * 0.5f + pan_.x;
    float cy = topBarH + (static_cast<float>(d2d_.Height()) - topBarH - statusH) * 0.5f + pan_.y;
    float iw = static_cast<float>(sourcePixels_.width);
    float ih = static_cast<float>(sourcePixels_.height);
    return { cx + (pt.x - iw * 0.5f) * zoom_, cy + (pt.y - ih * 0.5f) * zoom_ };
}

void EditorWindow::Render() {
    EnsureDeviceResources();
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    auto pal = GetThemePalette(IsSystemDarkMode());
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float dpi = GetWindowDpiScale(hwnd_);
    float topBarH = 88.0f * dpi;
    float statusH = 28.0f * dpi;

    dc->Clear(ToD2D(pal.canvasBg));

    // Canvas viewport clip
    RectF canvasRc{ 0, topBarH, w, h - statusH };
    dc->PushAxisAlignedClip(ToD2D(canvasRc), D2D1_ANTIALIAS_MODE_ALIASED);

    if (sourceBitmap_ && sourcePixels_.Valid()) {
        PointF tl = ImageToScreen({ 0, 0 });
        PointF br = ImageToScreen({ static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height) });
        RectF imgScreenRc{ tl.x, tl.y, br.x, br.y };

        if (beautifyShadow_) {
            float pad = 22.0f * zoom_;
            RectF card{ imgScreenRc.left - pad, imgScreenRc.top - pad, imgScreenRc.right + pad, imgScreenRc.bottom + pad };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(card), 12.0f * zoom_, 12.0f * zoom_),
                d2d_.SolidBrush(ColorF::FromHex(0x1E2E4A, 1.0f)));
        }

        // Subtle shadow behind image
        RectF sh = imgScreenRc.Inflated(1.0f, 1.0f);
        dc->DrawRectangle(ToD2D(sh), d2d_.SolidBrush(pal.borderStrong), 1.0f);
        ui::DrawCheckerboard(d2d_, imgScreenRc, 10.0f * dpi, pal.dark);

        // Set transform: image coordinates -> screen coordinates
        dc->SetTransform(D2D1::Matrix3x2F::Scale(zoom_, zoom_) * D2D1::Matrix3x2F::Translation(tl.x, tl.y));
        auto interp = (zoom_ >= 2.0f) ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_LINEAR;
        dc->DrawBitmap(sourceBitmap_.Get(),
            D2D1::RectF(0, 0, static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height)),
            1.0f, interp);

        // Render committed annotations + active draft
        const auto& items = annotations_.Items();
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            AnnotationStore::RenderItem(d2d_, items[i], sourcePixels_, sourceBitmap_.Get(), i == selectedIdx_);
        }
        if (drawing_) {
            AnnotationStore::RenderItem(d2d_, draftItem_, sourcePixels_, sourceBitmap_.Get(), false);
        }

        // Interactive OCR word overlays
        if (ocrActive_ && ocrResult_.success) {
            int wordCounter = 0;
            for (const auto& ln : ocrResult_.lines) {
                for (const auto& wd : ln.words) {
                    bool hov = (wordCounter == hoveredOcrWord_);
                    bool canRedact = ocrRedactMode_ && ocrResult_.hasAccurateBounds;
                    ColorF fill = canRedact
                        ? (hov ? ColorF::FromHex(0xFF453A, 0.55f) : ColorF::FromHex(0xFF453A, 0.22f))
                        : (hov ? ColorF::FromHex(0x4CC2FF, 0.45f) : ColorF::FromHex(0x4CC2FF, 0.18f));
                    ColorF stroke = canRedact ? ColorF::FromHex(0xFF453A, 0.9f) : ColorF::FromHex(0x4CC2FF, 0.85f);
                    dc->FillRectangle(ToD2D(wd.bounds), d2d_.SolidBrush(fill));
                    dc->DrawRectangle(ToD2D(wd.bounds), d2d_.SolidBrush(stroke), 1.0f / std::max(0.25f, zoom_));
                    ++wordCounter;
                }
            }
        }

        // Secondary crop overlay
        if (cropMode_) {
            RectF cr = cropRect_.Normalized();
            float iw = static_cast<float>(sourcePixels_.width);
            float ih = static_cast<float>(sourcePixels_.height);
            auto* dim = d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.55f });
            dc->FillRectangle(D2D1::RectF(0, 0, iw, cr.top), dim);
            dc->FillRectangle(D2D1::RectF(0, cr.bottom, iw, ih), dim);
            dc->FillRectangle(D2D1::RectF(0, cr.top, cr.left, cr.bottom), dim);
            dc->FillRectangle(D2D1::RectF(cr.right, cr.top, iw, cr.bottom), dim);
            dc->DrawRectangle(ToD2D(cr), d2d_.SolidBrush(pal.accent), 2.0f / std::max(0.25f, zoom_));
        }

        dc->SetTransform(D2D1::Matrix3x2F::Identity());

        // Live cursor brush/font radius preview on canvas
        if (canvasRc.Contains(mousePos_.x, mousePos_.y) && !cropMode_ && !ocrActive_ && !textEditHwnd_ &&
            activeTool_ != AnnotationTool::Select && activeTool_ != AnnotationTool::None) {
            float radImg = std::max(2.0f, strokeWidth_ * 0.5f);
            if (activeTool_ == AnnotationTool::MosaicBrush) radImg = std::max(10.0f, strokeWidth_ * 3.2f);
            else if (activeTool_ == AnnotationTool::Highlighter) radImg = std::max(7.0f, strokeWidth_ * 2.25f);
            else if (activeTool_ == AnnotationTool::Text) radImg = fontSize_ * 0.5f;
            else if (activeTool_ == AnnotationTool::Step) radImg = std::max(14.0f, strokeWidth_ * 4.5f);
            float radScr = std::max(3.0f, radImg * zoom_);
            dc->DrawEllipse(D2D1::Ellipse(ToD2D(mousePos_), radScr + 1.0f, radScr + 1.0f),
                d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.52f }), 1.2f);
            dc->DrawEllipse(D2D1::Ellipse(ToD2D(mousePos_), radScr, radScr),
                d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.86f)), 1.2f);
        }
    } else {
        d2d_.DrawTextSimple(L"拖入图片、按 Ctrl+V 粘贴剪贴板图片，或点击左上角“新建”开始截图",
            canvasRc, 15.0f * dpi, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
    }

    dc->PopAxisAlignedClip();

    // Top dual toolbar background
    dc->FillRectangle(D2D1::RectF(0, 0, w, topBarH), d2d_.SolidBrush(pal.panelBg));
    dc->DrawLine(D2D1::Point2F(0, topBarH), D2D1::Point2F(w, topBarH), d2d_.SolidBrush(pal.border), 1.0f);

    for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i) {
        ui::DrawButton(d2d_, topButtons_[i], pal, dpi, i == hoveredBtn_, i == pressedBtn_);
    }

    for (size_t i = 0; i < colorSwatches_.size(); ++i) {
        bool sel = std::fabs(paletteColors_[i].r - activeColor_.r) < 0.02f &&
                   std::fabs(paletteColors_[i].g - activeColor_.g) < 0.02f &&
                   std::fabs(paletteColors_[i].b - activeColor_.b) < 0.02f;
        ui::DrawColorSwatch(d2d_, colorSwatches_[i], paletteColors_[i], sel, pal, dpi);
    }

    // Bottom status bar with live resolution, zoom & lightweight memory stats
    RectF statusRc{ 0, h - statusH, w, h };
    dc->FillRectangle(ToD2D(statusRc), d2d_.SolidBrush(pal.panelBg));
    dc->DrawLine(D2D1::Point2F(0, statusRc.top), D2D1::Point2F(w, statusRc.top), d2d_.SolidBrush(pal.border), 1.0f);

    auto mem = GetProcessMemoryStats();
    wchar_t stBuf[256]{};
    if (activeTool_ == AnnotationTool::Text) {
        swprintf_s(stBuf, L"  %dx%d px   |   缩放 %.0f%%   |   字号 %.0f px (Shift+滚轮 / [ ])   |   标注 %zu   |   内存 %.1f MB",
            sourcePixels_.width, sourcePixels_.height, zoom_ * 100.0f, fontSize_,
            annotations_.Items().size(),
            mem.privateBytes / (1024.0 * 1024.0));
    } else {
        swprintf_s(stBuf, L"  %dx%d px   |   缩放 %.0f%%   |   粗细 %.0f px (Shift+滚轮 / [ ])   |   标注 %zu   |   内存 %.1f MB",
            sourcePixels_.width, sourcePixels_.height, zoom_ * 100.0f, strokeWidth_,
            annotations_.Items().size(),
            mem.privateBytes / (1024.0 * 1024.0));
    }
    d2d_.DrawTextSimple(stBuf, statusRc, 12.0f * dpi, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Hover tooltip
    if (hoveredBtn_ >= 0 && hoveredBtn_ < static_cast<int>(topButtons_.size()) && !topButtons_[hoveredBtn_].tooltip.empty()) {
        const auto& b = topButtons_[hoveredBtn_];
        ui::DrawTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom }, { 0, 0, w, h }, pal, dpi);
    }

    if (toast_.Active()) {
        ui::DrawToast(d2d_, toast_, { 0, topBarH, w, h - statusH }, pal, dpi);
    }

    if (!d2d_.EndDraw(true)) {
        sourceBitmap_.Reset();
        EnsureDeviceResources();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

bool EditorWindow::BakeFinalImage(PixelBuffer& out) {
    if (!sourcePixels_.Valid()) return false;
    CommitTextInput();
    RectF full{ 0, 0, static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height) };
    return AnnotationStore::BakeComposite(d2d_, sourcePixels_, full, annotations_.Items(), {}, beautifyShadow_, out);
}

void EditorWindow::CopyToClipboard() {
    PixelBuffer finalImg;
    if (BakeFinalImage(finalImg) && ClipboardUtil::CopyImage(finalImg, hwnd_)) {
        toast_.Show(L"已复制到剪贴板 (PNG + DIB)");
    } else {
        toast_.Show(L"复制失败", 2000, true);
    }
    SetTimer(hwnd_, kToastTimerId, 2200, nullptr);
    Render();
}

void EditorWindow::QuickSave() {
    PixelBuffer finalImg;
    if (!BakeFinalImage(finalImg)) return;
    auto s = SettingsStore::LoadSnip();
    CreateDirectoryW(s.saveDir.c_str(), nullptr);
    std::wstring fmtExt = s.defaultFormat;
    if (_wcsicmp(fmtExt.c_str(), L"webp") == 0 && !ImageCodec::IsWebpEncodeSupported()) fmtExt = L"png";
    std::wstring path = MakeUniqueFilePath(s.saveDir, L"LiteSnip", fmtExt);
    if (ImageCodec::SaveImageFile(finalImg, path, ImageSaveFormat::Auto, s.jpegQuality)) {
        toast_.Show(L"已快速保存: " + path.substr(path.find_last_of(L"\\/") + 1));
    } else {
        toast_.Show(L"快速保存失败", 2200, true);
    }
    SetTimer(hwnd_, kToastTimerId, 2400, nullptr);
    Render();
}

void EditorWindow::SaveAsDialog() {
    PixelBuffer finalImg;
    if (!BakeFinalImage(finalImg)) return;
    std::wstring fileBuf(4096, L'\0');
    auto defName = L"LiteSnip_" + FormatCurrentTimestampForFilename() + L".png";
    wcsncpy_s(fileBuf.data(), fileBuf.size(), defName.c_str(), _TRUNCATE);

    auto s = SettingsStore::LoadSnip();
    bool hasWebp = ImageCodec::IsWebpEncodeSupported();
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = hasWebp
        ? L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0WebP 图像 (*.webp)\0*.webp\0BMP 图像 (*.bmp)\0*.bmp\0TIFF 图像 (*.tiff)\0*.tiff\0"
        : L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0BMP 图像 (*.bmp)\0*.bmp\0TIFF 图像 (*.tiff)\0*.tiff\0";
    ofn.lpstrFile = fileBuf.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
    ofn.lpstrInitialDir = s.saveDir.c_str();
    ofn.lpstrDefExt = nullptr;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        static const wchar_t* kExtsWebp[] = { L"png", L"jpg", L"webp", L"bmp", L"tiff" };
        static const wchar_t* kExtsNoWebp[] = { L"png", L"jpg", L"bmp", L"tiff" };
        size_t maxF = hasWebp ? 5 : 4;
        size_t fi = (ofn.nFilterIndex >= 1 && ofn.nFilterIndex <= maxF) ? (ofn.nFilterIndex - 1) : 0;
        std::wstring dst = EnsureFileExtension(fileBuf.c_str(), hasWebp ? kExtsWebp[fi] : kExtsNoWebp[fi]);
        if (ImageCodec::SaveImageFile(finalImg, dst, ImageSaveFormat::Auto, s.jpegQuality)) {
            toast_.Show(L"保存成功");
        } else {
            toast_.Show(L"保存失败", 2200, true);
        }
        SetTimer(hwnd_, kToastTimerId, 2200, nullptr);
        Render();
    }
}

void EditorWindow::OpenFileDialog() {
    std::wstring fileBuf(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"图片文件\0*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif;*.tif;*.tiff;*.heic;*.ico;*.tga;*.ppm;*.pgm;*.pbm\0所有文件\0*.*\0";
    ofn.lpstrFile = fileBuf.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        DecodedImage img;
        if (ImageCodec::LoadImageFile(fileBuf.c_str(), img, 0, false) && !img.frames.empty()) {
            CancelOcrWorker();
            sourcePixels_ = std::move(img.frames[0].pixels);
            annotations_.Clear();
            imgUndoStack_.clear();
            imgRedoStack_.clear();
            ocrActive_ = false;
            cropMode_ = false;
            RebuildSourceBitmap();
            FitCanvas();
            LayoutUI();
            SetWindowTextW(hwnd_, (L"LiteSnip 编辑器 - " + img.meta.fileName).c_str());
            Render();
        }
    }
}

void EditorWindow::CancelOcrWorker() {
    ocrCancel_.store(true);
    if (ocrThread_.joinable()) ocrThread_.join();
    ocrCancel_.store(false);
}

void EditorWindow::RunOcr() {
    if (!sourcePixels_.Valid()) return;
    CancelOcrWorker();
    toast_.Show(L"正在隔离进程执行 [" + OcrEngine::TierShortName(ocrTier_) + L"] 识别...", 15000);
    InvalidateRect(hwnd_, nullptr, FALSE);

    PixelBuffer baked;
    RectF full{ 0, 0, static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height) };
    AnnotationStore::BakeComposite(d2d_, sourcePixels_, full, annotations_.Items(), {}, false, baked);
    PixelBuffer inputCopy = baked.Valid() ? std::move(baked) : sourcePixels_;

    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    opts.tier = ocrTier_;
    opts.preferredLang = ocrLang_;
    uint64_t seq = ++ocrJobSeq_;
    HWND target = hwnd_;

    ocrThread_ = std::thread([this, img = std::move(inputCopy), opts, seq, target]() {
        OcrResult res = OcrEngine::RecognizeIsolated(img, opts, &ocrCancel_);
        if (ocrCancel_.load()) return;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            pendingOcrResult_ = std::move(res);
            pendingOcrSeq_ = seq;
        }
        PostMessageW(target, WM_APP_ED_OCR_DONE, 0, 0);
    });
}

void EditorWindow::ApplyCrop() {
    if (!cropMode_ || !sourcePixels_.Valid()) return;
    RectF cr = cropRect_.Normalized();
    if (cr.Width() < 4 || cr.Height() < 4) {
        cropMode_ = false;
        LayoutUI();
        Render();
        return;
    }
    PixelBuffer baked;
    if (AnnotationStore::BakeComposite(d2d_, sourcePixels_, cr, annotations_.Items(), {}, false, baked)) {
        PushImageUndoState();
        baked.ConvertToPremultiplied();
        sourcePixels_ = std::move(baked);
        annotations_.Clear();
        ocrActive_ = false;
        RebuildSourceBitmap();
        FitCanvas();
    }
    cropMode_ = false;
    LayoutUI();
    Render();
}

void EditorWindow::RotateImage(bool clockwise) {
    if (!sourcePixels_.Valid()) return;
    PixelBuffer baked;
    RectF full{ 0, 0, static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height) };
    if (!AnnotationStore::BakeComposite(d2d_, sourcePixels_, full, annotations_.Items(), {}, false, baked)) return;
    PushImageUndoState();
    baked.ConvertToPremultiplied();

    PixelBuffer rot;
    rot.Allocate(baked.height, baked.width, true);
    for (int y = 0; y < baked.height; ++y) {
        for (int x = 0; x < baked.width; ++x) {
            int nx = clockwise ? (baked.height - 1 - y) : y;
            int ny = clockwise ? x : (baked.width - 1 - x);
            std::memcpy(rot.Row(ny) + nx * 4, baked.Row(y) + x * 4, 4);
        }
    }
    sourcePixels_ = std::move(rot);
    annotations_.Clear();
    ocrActive_ = false;
    RebuildSourceBitmap();
    FitCanvas();
    LayoutUI();
    Render();
}

void EditorWindow::FlipImage(bool horizontal) {
    if (!sourcePixels_.Valid()) return;
    PixelBuffer baked;
    RectF full{ 0, 0, static_cast<float>(sourcePixels_.width), static_cast<float>(sourcePixels_.height) };
    if (!AnnotationStore::BakeComposite(d2d_, sourcePixels_, full, annotations_.Items(), {}, false, baked)) return;
    PushImageUndoState();
    baked.ConvertToPremultiplied();

    PixelBuffer out;
    out.Allocate(baked.width, baked.height, true);
    for (int y = 0; y < baked.height; ++y) {
        int dy = horizontal ? y : (baked.height - 1 - y);
        for (int x = 0; x < baked.width; ++x) {
            int dx = horizontal ? (baked.width - 1 - x) : x;
            std::memcpy(out.Row(dy) + dx * 4, baked.Row(y) + x * 4, 4);
        }
    }
    sourcePixels_ = std::move(out);
    annotations_.Clear();
    ocrActive_ = false;
    RebuildSourceBitmap();
    LayoutUI();
    Render();
}

LRESULT CALLBACK EditorWindow::TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_KEYDOWN) {
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_RETURN && !shift && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_APP_ED_COMMIT_TEXT, 0, 0);
            return 0;
        }
        if (wp == VK_ESCAPE && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_APP_ED_CANCEL_TEXT, 0, 0);
            return 0;
        }
    }
    return CallWindowProcW(self ? self->origTextEditProc_ : DefWindowProcW, hwnd, msg, wp, lp);
}

void EditorWindow::BeginTextInput(PointF imgPt) {
    CommitTextInput();
    textImgPos_ = imgPt;
    float fontSizeImg = Clamp(fontSize_, 10.0f, 72.0f);
    float fontSizeScreen = Clamp(fontSizeImg * zoom_, 12.0f, 72.0f);
    textEditFont_ = CreateFontW(-static_cast<int>(std::lround(fontSizeScreen)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    float lum = 0.299f * activeColor_.r + 0.587f * activeColor_.g + 0.114f * activeColor_.b;
    textEditBg_ = CreateSolidBrush(lum > 0.45f ? RGB(24, 26, 32) : RGB(250, 250, 252));

    PointF scr = ImageToScreen(imgPt);
    int ew = static_cast<int>(std::lround(std::max(220.0f, fontSizeScreen * 10.0f)));
    int eh = static_cast<int>(std::lround(fontSizeScreen * 1.75f));
    textEditHwnd_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        static_cast<int>(std::lround(scr.x)) - 4,
        static_cast<int>(std::lround(scr.y)) - 3,
        ew, eh, hwnd_, nullptr, hInst_, nullptr);
    if (textEditHwnd_) {
        SendMessageW(textEditHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(textEditFont_), TRUE);
        SetWindowLongPtrW(textEditHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        origTextEditProc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(textEditHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TextEditSubclassProc)));
        SetFocus(textEditHwnd_);
    }
}

void EditorWindow::CancelTextInput() {
    if (textEditHwnd_) {
        if (origTextEditProc_) {
            SetWindowLongPtrW(textEditHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(origTextEditProc_));
            origTextEditProc_ = nullptr;
        }
        DestroyWindow(textEditHwnd_);
        textEditHwnd_ = nullptr;
        if (hwnd_ && IsWindow(hwnd_)) SetFocus(hwnd_);
    }
    if (textEditFont_) { DeleteObject(textEditFont_); textEditFont_ = nullptr; }
    if (textEditBg_) { DeleteObject(textEditBg_); textEditBg_ = nullptr; }
}

void EditorWindow::CommitTextInput() {
    if (!textEditHwnd_) return;
    int len = GetWindowTextLengthW(textEditHwnd_);
    std::wstring text;
    if (len > 0) {
        text.resize(static_cast<size_t>(len) + 1);
        GetWindowTextW(textEditHwnd_, text.data(), len + 1);
        text.resize(static_cast<size_t>(len));
    }
    CancelTextInput();
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
    if (!text.empty()) {
        AnnotationItem it{};
        it.type = AnnotationTool::Text;
        it.p0 = textImgPos_;
        it.color = activeColor_;
        it.fontSize = Clamp(fontSize_, 10.0f, 72.0f);
        it.text = std::move(text);
        PointF sz = d2d_.MeasureText(it.text, it.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1600.0f);
        it.measuredW = sz.x;
        it.measuredH = sz.y;
        annotations_.Add(std::move(it));
        LayoutUI();
    }
}

void EditorWindow::PersistStyleSettings() {
    auto s = SettingsStore::LoadSnip();
    s.lastAnnoColorHex = activeColor_.ToHexRGB();
    s.lastStrokeWidth = strokeWidth_;
    s.lastFontSize = fontSize_;
    SettingsStore::SaveSnip(s);
}

void EditorWindow::AdjustActiveToolSize(int steps) {
    if (steps == 0) return;
    if (activeTool_ == AnnotationTool::Text) {
        fontSize_ = Clamp(fontSize_ + steps * 2.0f, 10.0f, 72.0f);
        toast_.Show(L"文字字号 " + std::to_wstring(static_cast<int>(std::lround(fontSize_))) + L" px", 950);
    } else {
        strokeWidth_ = Clamp(strokeWidth_ + steps * 1.0f, 1.0f, 24.0f);
        toast_.Show(L"笔触粗细 " + std::to_wstring(static_cast<int>(std::lround(strokeWidth_))) + L" px", 950);
    }
    PersistStyleSettings();
    LayoutUI();
    SetTimer(hwnd_, kToastTimerId, 1050, nullptr);
    Render();
}

void EditorWindow::HandleToolCommand(int id) {
    CommitTextInput();
    switch (id) {
    case ED_NEW_CAPTURE:
        if (callbacks_.onNewCapture) callbacks_.onNewCapture();
        return;
    case ED_OPEN_FILE: OpenFileDialog(); return;
    case ED_TOOL_SELECT: activeTool_ = AnnotationTool::Select; cropMode_ = false; break;
    case ED_TOOL_RECT: activeTool_ = AnnotationTool::Rect; cropMode_ = false; break;
    case ED_TOOL_ELLIPSE: activeTool_ = AnnotationTool::Ellipse; cropMode_ = false; break;
    case ED_TOOL_LINE: activeTool_ = AnnotationTool::Line; cropMode_ = false; break;
    case ED_TOOL_ARROW: activeTool_ = AnnotationTool::Arrow; cropMode_ = false; break;
    case ED_TOOL_PEN: activeTool_ = AnnotationTool::Pen; cropMode_ = false; break;
    case ED_TOOL_HIGHLIGHT: activeTool_ = AnnotationTool::Highlighter; cropMode_ = false; break;
    case ED_TOOL_MOSAIC: activeTool_ = AnnotationTool::Mosaic; cropMode_ = false; break;
    case ED_TOOL_MOSAIC_BRUSH: activeTool_ = AnnotationTool::MosaicBrush; cropMode_ = false; break;
    case ED_TOOL_BLUR: activeTool_ = AnnotationTool::Blur; cropMode_ = false; break;
    case ED_TOOL_REDACT: activeTool_ = AnnotationTool::Redact; cropMode_ = false; break;
    case ED_TOOL_TEXT: activeTool_ = AnnotationTool::Text; cropMode_ = false; break;
    case ED_TOOL_STEP: activeTool_ = AnnotationTool::Step; cropMode_ = false; break;
    case ED_UNDO:
        if (!annotations_.Undo() && !imgUndoStack_.empty()) {
            imgRedoStack_.push_back({ sourcePixels_, annotations_.Items() });
            auto prev = std::move(imgUndoStack_.back());
            imgUndoStack_.pop_back();
            sourcePixels_ = std::move(prev.pixels);
            annotations_.Clear();
            annotations_.Items() = std::move(prev.items);
            ocrActive_ = false;
            RebuildSourceBitmap();
            FitCanvas();
        }
        selectedIdx_ = -1;
        break;
    case ED_REDO:
        if (!annotations_.Redo() && !imgRedoStack_.empty()) {
            imgUndoStack_.push_back({ sourcePixels_, annotations_.Items() });
            auto next = std::move(imgRedoStack_.back());
            imgRedoStack_.pop_back();
            sourcePixels_ = std::move(next.pixels);
            annotations_.Clear();
            annotations_.Items() = std::move(next.items);
            ocrActive_ = false;
            RebuildSourceBitmap();
            FitCanvas();
        }
        selectedIdx_ = -1;
        break;
    case ED_CROP:
        cropMode_ = !cropMode_;
        ocrActive_ = false;
        if (cropMode_ && sourcePixels_.Valid()) {
            cropRect_ = { sourcePixels_.width * 0.1f, sourcePixels_.height * 0.1f,
                          sourcePixels_.width * 0.9f, sourcePixels_.height * 0.9f };
        }
        break;
    case ED_CROP_APPLY: ApplyCrop(); return;
    case ED_CROP_CANCEL: cropMode_ = false; break;
    case ED_ROTATE_R: RotateImage(true); return;
    case ED_FLIP_H: FlipImage(true); return;
    case ED_BEAUTIFY: beautifyShadow_ = !beautifyShadow_; break;
    case ED_OCR:
        if (ocrActive_) { ocrActive_ = false; }
        else { RunOcr(); return; }
        break;
    case ED_OCR_COPY_ALL:
        if (!ocrResult_.fullText.empty()) {
            ClipboardUtil::CopyText(ocrResult_.fullText, hwnd_);
            toast_.Show(L"已复制全部识别文字");
            SetTimer(hwnd_, kToastTimerId, 2000, nullptr);
        }
        break;
    case ED_OCR_REDACT_TOGGLE:
        if (!ocrResult_.hasAccurateBounds) {
            ocrRedactMode_ = false;
            toast_.Show(L"D·视觉API仅提供估算行框，请切换 [B离线] 或 [A快识] 后再点击词涂黑", 2800, true);
            SetTimer(hwnd_, kToastTimerId, 2900, nullptr);
        } else {
            ocrRedactMode_ = !ocrRedactMode_;
        }
        break;
    case ED_OCR_TIER_A:
        ocrTier_ = OcrTier::TierA_WinNative;
        RunOcr();
        return;
    case ED_OCR_TIER_B:
        ocrTier_ = OcrTier::TierB_OnnxPPOCR;
        RunOcr();
        return;
    case ED_OCR_TIER_D:
        ocrTier_ = OcrTier::TierD_VisionApi;
        RunOcr();
        return;
    case ED_OCR_SWITCH_LANG:
        ocrLang_ = (ocrLang_ == L"zh-Hans-CN") ? L"en-US" : L"zh-Hans-CN";
        RunOcr();
        return;
    case ED_OCR_CLOSE:
        ocrActive_ = false;
        break;
    case ED_PIN:
        if (callbacks_.onPinImage && sourcePixels_.Valid()) {
            PixelBuffer baked;
            if (BakeFinalImage(baked)) {
                RECT wr{};
                GetWindowRect(hwnd_, &wr);
                callbacks_.onPinImage(std::move(baked), { wr.left + 40, wr.top + 40 });
            }
        }
        return;
    case ED_COPY: CopyToClipboard(); return;
    case ED_QUICKSAVE: QuickSave(); return;
    case ED_SAVEAS: SaveAsDialog(); return;
    case ED_WIDTH_S: strokeWidth_ = 2.0f; PersistStyleSettings(); break;
    case ED_WIDTH_M: strokeWidth_ = 4.0f; PersistStyleSettings(); break;
    case ED_WIDTH_L: strokeWidth_ = 7.0f; PersistStyleSettings(); break;
    default: break;
    }
    LayoutUI();
    Render();
}

LRESULT CALLBACK EditorWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    EditorWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<EditorWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT EditorWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    float dpi = GetWindowDpiScale(hwnd_);
    float topBarH = 88.0f * dpi;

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

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        std::wstring path = QueryDropFirstFile(hDrop);
        if (!path.empty()) {
            DecodedImage img;
            if (ImageCodec::LoadImageFile(path, img, 0, false) && !img.frames.empty()) {
                CancelOcrWorker();
                sourcePixels_ = std::move(img.frames[0].pixels);
                annotations_.Clear();
                imgUndoStack_.clear();
                imgRedoStack_.clear();
                ocrActive_ = false;
                cropMode_ = false;
                RebuildSourceBitmap();
                FitCanvas();
                LayoutUI();
                SetWindowTextW(hwnd_, (L"LiteSnip 编辑器 - " + img.meta.fileName).c_str());
                Render();
            }
        }
        DragFinish(hDrop);
        return 0;
    }

    case WM_MOUSEMOVE: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        mousePos_ = { mx, my };

        if (panning_) {
            pan_.x += mx - lastMouse_.x;
            pan_.y += my - lastMouse_.y;
            lastMouse_ = { static_cast<LONG>(mx), static_cast<LONG>(my) };
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        if (draggingCrop_) {
            PointF ip = ScreenToImage({ mx, my });
            cropRect_.right = Clamp(ip.x, 0.0f, static_cast<float>(sourcePixels_.width));
            cropRect_.bottom = Clamp(ip.y, 0.0f, static_cast<float>(sourcePixels_.height));
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        if (draggingSelected_ && selectedIdx_ >= 0 && selectedIdx_ < static_cast<int>(annotations_.Items().size())) {
            PointF ip = ScreenToImage({ mx, my });
            if (!dragSnapshotPushed_) {
                annotations_.PushUndoSnapshot();
                dragSnapshotPushed_ = true;
                LayoutUI();
            }
            annotations_.Items()[selectedIdx_].Translate(ip.x - lastDragImgPt_.x, ip.y - lastDragImgPt_.y);
            lastDragImgPt_ = ip;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        if (drawing_) {
            PointF ip = ScreenToImage({ mx, my });
            if (draftItem_.type == AnnotationTool::Pen ||
                draftItem_.type == AnnotationTool::Highlighter ||
                draftItem_.type == AnnotationTool::MosaicBrush) {
                if ((GetKeyState(VK_SHIFT) & 0x8000) &&
                    (draftItem_.type == AnnotationTool::Highlighter || draftItem_.type == AnnotationTool::MosaicBrush)) {
                    ip.y = draftItem_.p0.y;
                }
                if (draftItem_.points.empty() ||
                    std::hypot(ip.x - draftItem_.points.back().x, ip.y - draftItem_.points.back().y) >= 2.0f) {
                    draftItem_.points.push_back(ip);
                }
            } else {
                draftItem_.p1 = ip;
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        // Hover toolbar buttons
        int hit = -1;
        for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i) {
            if (!topButtons_[i].isSeparator && topButtons_[i].rect.Contains(mx, my)) { hit = i; break; }
        }
        bool dirty = (hit != hoveredBtn_);
        hoveredBtn_ = hit;

        // Hover OCR words
        if (ocrActive_ && my > topBarH) {
            PointF ip = ScreenToImage({ mx, my });
            int found = -1, idx = 0;
            for (const auto& ln : ocrResult_.lines) {
                for (const auto& wd : ln.words) {
                    if (wd.bounds.Contains(ip.x, ip.y)) { found = idx; break; }
                    ++idx;
                }
                if (found >= 0) break;
            }
            if (found != hoveredOcrWord_) {
                hoveredOcrWord_ = found;
                dirty = true;
            }
        }
        if (my > topBarH && !cropMode_ && !ocrActive_ && !textEditHwnd_ &&
            activeTool_ != AnnotationTool::Select && activeTool_ != AnnotationTool::None) {
            dirty = true;
        }
        if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        SetFocus(hwnd_);

        // Toolbar hit test
        if (my <= topBarH) {
            for (int i = 0; i < static_cast<int>(topButtons_.size()); ++i) {
                if (!topButtons_[i].isSeparator && topButtons_[i].enabled && topButtons_[i].rect.Contains(mx, my)) {
                    pressedBtn_ = i;
                    Render();
                    return 0;
                }
            }
            for (size_t i = 0; i < colorSwatches_.size(); ++i) {
                if (colorSwatches_[i].Contains(mx, my)) {
                    activeColor_ = paletteColors_[i];
                    PersistStyleSettings();
                    Render();
                    return 0;
                }
            }
            return 0;
        }

        if (!sourcePixels_.Valid()) return 0;

        if (spaceDown_) {
            panning_ = true;
            lastMouse_ = { static_cast<LONG>(mx), static_cast<LONG>(my) };
            SetCapture(hwnd_);
            return 0;
        }

        PointF ip = ScreenToImage({ mx, my });

        if (cropMode_) {
            draggingCrop_ = true;
            cropRect_.left = Clamp(ip.x, 0.0f, static_cast<float>(sourcePixels_.width));
            cropRect_.top = Clamp(ip.y, 0.0f, static_cast<float>(sourcePixels_.height));
            cropRect_.right = cropRect_.left;
            cropRect_.bottom = cropRect_.top;
            SetCapture(hwnd_);
            Render();
            return 0;
        }

        // Click OCR word to copy or redact
        if (ocrActive_ && ocrResult_.success) {
            for (const auto& ln : ocrResult_.lines) {
                for (const auto& wd : ln.words) {
                    if (wd.bounds.Contains(ip.x, ip.y)) {
                        if (ocrRedactMode_ && ocrResult_.hasAccurateBounds) {
                            AnnotationItem red{};
                            red.type = AnnotationTool::Redact;
                            red.p0 = { wd.bounds.left - 2.0f, wd.bounds.top - 2.0f };
                            red.p1 = { wd.bounds.right + 2.0f, wd.bounds.bottom + 2.0f };
                            annotations_.Add(std::move(red));
                            toast_.Show(L"已涂黑脱敏: " + wd.text, 1600);
                        } else {
                            ClipboardUtil::CopyText(wd.text, hwnd_);
                            toast_.Show(L"已复制: " + wd.text, 1600);
                        }
                        SetTimer(hwnd_, kToastTimerId, 1700, nullptr);
                        LayoutUI();
                        Render();
                        return 0;
                    }
                }
            }
            return 0;
        }

        CommitTextInput();

        if (activeTool_ == AnnotationTool::Select) {
            selectedIdx_ = annotations_.HitTest(ip, 8.0f / std::max(0.25f, zoom_));
            if (selectedIdx_ >= 0) {
                draggingSelected_ = true;
                dragSnapshotPushed_ = false;
                lastDragImgPt_ = ip;
                SetCapture(hwnd_);
            }
            Render();
            return 0;
        }

        if (activeTool_ == AnnotationTool::Text) {
            BeginTextInput(ip);
            Render();
            return 0;
        }

        if (activeTool_ == AnnotationTool::Step) {
            AnnotationItem st{};
            st.type = AnnotationTool::Step;
            st.p0 = ip;
            st.color = activeColor_;
            st.strokeWidth = strokeWidth_;
            st.stepNumber = annotations_.NextStepNumber();
            annotations_.Add(std::move(st));
            LayoutUI();
            Render();
            return 0;
        }

        drawing_ = true;
        selectedIdx_ = -1;
        draftItem_ = AnnotationItem{};
        draftItem_.type = activeTool_;
        draftItem_.p0 = ip;
        draftItem_.p1 = ip;
        draftItem_.color = activeColor_;
        draftItem_.strokeWidth = strokeWidth_;
        if (activeTool_ == AnnotationTool::Pen ||
            activeTool_ == AnnotationTool::Highlighter ||
            activeTool_ == AnnotationTool::MosaicBrush) {
            draftItem_.points.push_back(ip);
        }
        SetCapture(hwnd_);
        Render();
        return 0;
    }

    case WM_LBUTTONUP: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));

        if (pressedBtn_ >= 0) {
            int cmd = -1;
            if (pressedBtn_ < static_cast<int>(topButtons_.size()) && topButtons_[pressedBtn_].rect.Contains(mx, my)) {
                cmd = topButtons_[pressedBtn_].id;
            }
            pressedBtn_ = -1;
            if (cmd > 0) HandleToolCommand(cmd);
            else Render();
            return 0;
        }
        if (panning_) { panning_ = false; ReleaseCapture(); return 0; }
        if (draggingCrop_) { draggingCrop_ = false; ReleaseCapture(); Render(); return 0; }
        if (draggingSelected_) { draggingSelected_ = false; ReleaseCapture(); return 0; }
        if (drawing_) {
            drawing_ = false;
            ReleaseCapture();
            bool valid = false;
            if (draftItem_.type == AnnotationTool::MosaicBrush) {
                valid = !draftItem_.points.empty();
            } else if (draftItem_.type == AnnotationTool::Pen || draftItem_.type == AnnotationTool::Highlighter) {
                valid = (draftItem_.points.size() >= 2);
            } else {
                valid = (std::hypot(draftItem_.p1.x - draftItem_.p0.x, draftItem_.p1.y - draftItem_.p0.y) >= 3.0f);
            }
            if (valid) {
                annotations_.Add(std::move(draftItem_));
                LayoutUI();
            }
            Render();
            return 0;
        }
        return 0;
    }

    case WM_MBUTTONDOWN:
        panning_ = true;
        lastMouse_ = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
        SetCapture(hwnd_);
        return 0;

    case WM_MBUTTONUP:
        if (panning_) { panning_ = false; ReleaseCapture(); }
        return 0;

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            AdjustActiveToolSize(delta > 0 ? 1 : -1);
            return 0;
        }
        float factor = (delta > 0) ? 1.15f : (1.0f / 1.15f);
        zoom_ = Clamp(zoom_ * factor, 0.08f, 12.0f);
        Render();
        return 0;
    }

    case WM_APP_ED_OCR_DONE: {
        bool valid = false;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            if (pendingOcrSeq_ == ocrJobSeq_) {
                ocrResult_ = std::move(pendingOcrResult_);
                valid = true;
            }
        }
        if (valid) {
            if (!ocrResult_.hasAccurateBounds) ocrRedactMode_ = false;
            if (ocrResult_.success) {
                ocrActive_ = true;
                if (ocrResult_.fullText.empty()) {
                    std::wstring tip = ocrResult_.engineName + L": 未检测到文字，可点上方 D视觉 / B离线 / A快识 切换";
                    if (!ocrResult_.fallbackNote.empty()) tip += L" (" + ocrResult_.fallbackNote + L")";
                    toast_.Show(std::move(tip), 2800);
                } else {
                    std::wstring tip = ocrResult_.engineName + L" 完成 (" + std::to_wstring(ocrResult_.elapsedMs) +
                        L" ms)，点词可复制或点上方切换 D/B/A 引擎";
                    if (!ocrResult_.fallbackNote.empty()) tip += L" | " + ocrResult_.fallbackNote;
                    toast_.Show(std::move(tip), 3200);
                }
            } else {
                ocrActive_ = true; // keep A/B/D switcher visible so user can switch tier
                toast_.Show(ocrResult_.engineName + L" 失败: " + ocrResult_.errorMessage, 3400, true);
            }
            LayoutUI();
            SetTimer(hwnd_, kToastTimerId, 3400, nullptr);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_APP_ED_COMMIT_TEXT:
        CommitTextInput();
        Render();
        return 0;

    case WM_APP_ED_CANCEL_TEXT:
        CancelTextInput();
        Render();
        return 0;

    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lp) == textEditHwnd_ && textEditBg_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            float lum = 0.299f * activeColor_.r + 0.587f * activeColor_.g + 0.114f * activeColor_.b;
            SetTextColor(hdc, RGB(
                static_cast<BYTE>(Clamp(static_cast<int>(std::lround(activeColor_.r * 255.0f)), 0, 255)),
                static_cast<BYTE>(Clamp(static_cast<int>(std::lround(activeColor_.g * 255.0f)), 0, 255)),
                static_cast<BYTE>(Clamp(static_cast<int>(std::lround(activeColor_.b * 255.0f)), 0, 255))));
            SetBkColor(hdc, lum > 0.45f ? RGB(24, 26, 32) : RGB(250, 250, 252));
            return reinterpret_cast<LRESULT>(textEditBg_);
        }
        break;

    case WM_CAPTURECHANGED:
        panning_ = false;
        draggingCrop_ = false;
        draggingSelected_ = false;
        dragSnapshotPushed_ = false;
        drawing_ = false;
        pressedBtn_ = -1;
        return 0;

    case WM_DPICHANGED: {
        const auto* rc = reinterpret_cast<const RECT*>(lp);
        if (rc) {
            SetWindowPos(hwnd_, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        LayoutUI();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_SETTINGCHANGE:
        RefreshThemeCache();
        ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN: {
        if (textEditHwnd_) {
            if (wp == VK_ESCAPE) { CancelTextInput(); Render(); return 0; }
            return 0;
        }
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_SPACE) { spaceDown_ = true; return 0; }
        if (wp == VK_ESCAPE) {
            if (cropMode_) { cropMode_ = false; LayoutUI(); Render(); return 0; }
            if (ocrActive_) { ocrActive_ = false; LayoutUI(); Render(); return 0; }
            if (selectedIdx_ >= 0) { selectedIdx_ = -1; Render(); return 0; }
        }
        if (wp == VK_RETURN && cropMode_) { ApplyCrop(); return 0; }
        if (wp == VK_DELETE && selectedIdx_ >= 0) {
            annotations_.DeleteAt(selectedIdx_);
            selectedIdx_ = -1;
            LayoutUI();
            Render();
            return 0;
        }
        if (ctrl && wp == 'Z') { HandleToolCommand(ED_UNDO); return 0; }
        if (ctrl && wp == 'Y') { HandleToolCommand(ED_REDO); return 0; }
        if (ctrl && wp == 'C') { CopyToClipboard(); return 0; }
        if (ctrl && shift && wp == 'S') { QuickSave(); return 0; }
        if (ctrl && wp == 'S') { SaveAsDialog(); return 0; }
        if (ctrl && wp == 'O') { OpenFileDialog(); return 0; }
        if (ctrl && wp == 'N') { HandleToolCommand(ED_NEW_CAPTURE); return 0; }
        if (ctrl && wp == 'V') {
            PixelBuffer pasted;
            if (ClipboardUtil::GetImage(pasted, hwnd_)) {
                CancelOcrWorker();
                PushImageUndoState();
                sourcePixels_ = std::move(pasted);
                annotations_.Clear();
                ocrActive_ = false;
                RebuildSourceBitmap();
                FitCanvas();
                LayoutUI();
                toast_.Show(L"已粘贴剪贴板图片");
                SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
                Render();
            }
            return 0;
        }
        if (ctrl && wp == '0') { FitCanvas(); Render(); return 0; }
        if (!ctrl) {
            switch (wp) {
            case 'V': HandleToolCommand(ED_TOOL_SELECT); return 0;
            case '1': HandleToolCommand(ED_TOOL_RECT); return 0;
            case '2': HandleToolCommand(ED_TOOL_ELLIPSE); return 0;
            case '3': HandleToolCommand(ED_TOOL_ARROW); return 0;
            case '4': HandleToolCommand(ED_TOOL_LINE); return 0;
            case '5': HandleToolCommand(ED_TOOL_PEN); return 0;
            case '6': HandleToolCommand(ED_TOOL_HIGHLIGHT); return 0;
            case '7': HandleToolCommand(ED_TOOL_MOSAIC); return 0;
            case 'M': HandleToolCommand(ED_TOOL_MOSAIC_BRUSH); return 0;
            case '8': HandleToolCommand(ED_TOOL_BLUR); return 0;
            case '9': HandleToolCommand(ED_TOOL_REDACT); return 0;
            case 'T': HandleToolCommand(ED_TOOL_TEXT); return 0;
            case 'N': HandleToolCommand(ED_TOOL_STEP); return 0;
            case 'O': HandleToolCommand(ED_OCR); return 0;
            case 'P': HandleToolCommand(ED_PIN); return 0;
            case VK_OEM_4: AdjustActiveToolSize(-1); return 0;
            case VK_OEM_6: AdjustActiveToolSize(1); return 0;
            default: break;
            }
        }
        break;
    }

    case WM_KEYUP:
        if (wp == VK_SPACE) spaceDown_ = false;
        return 0;

    case WM_TIMER:
        if (wp == kToastTimerId) {
            KillTimer(hwnd_, kToastTimerId);
            InvalidateRect(hwnd_, nullptr, FALSE);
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
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY: {
        CancelOcrWorker();
        CancelTextInput();
        sourceBitmap_.Reset();
        d2d_.Shutdown();
        sourcePixels_.Clear();
        annotations_.Clear();
        imgUndoStack_.clear();
        imgRedoStack_.clear();
        --g_editorCount;
        auto cb = std::move(callbacks_.onClosed);
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        delete this;
        if (cb) cb();
        return 0;
    }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
