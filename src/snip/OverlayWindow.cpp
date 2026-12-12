#include "snip/OverlayWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/ImageCodec.h"
#include "core/Settings.h"
#include <commdlg.h>
#include <cmath>

namespace lite {

namespace {
constexpr wchar_t kOverlayClass[] = L"LiteSnip_OverlayWindow";
constexpr UINT_PTR kToastTimer = 201;
constexpr UINT WM_APP_COMMIT_TEXT = WM_APP + 41;
constexpr UINT WM_APP_CANCEL_TEXT = WM_APP + 42;

enum OvCmd {
    OV_MODE_RECT = 1,
    OV_MODE_WINDOW,
    OV_MODE_LASSO,
    OV_MODE_OCR,
    OV_MODE_FULLSCREEN,
    OV_MODE_DELAY3,
    OV_MODE_RECORD,
    OV_TOGGLE_INSTANT_COPY,
    OV_CANCEL,

    OV_TOOL_RECT = 100,
    OV_TOOL_ELLIPSE,
    OV_TOOL_ARROW,
    OV_TOOL_LINE,
    OV_TOOL_PEN,
    OV_TOOL_HIGHLIGHT,
    OV_TOOL_MOSAIC,
    OV_TOOL_BLUR,
    OV_TOOL_REDACT,
    OV_TOOL_TEXT,
    OV_TOOL_STEP,
    OV_UNDO,
    OV_REDO,
    OV_OCR,
    OV_PIN,
    OV_EDIT,
    OV_RECORD_SEL,
    OV_QUICKSAVE,
    OV_SAVEAS,
    OV_COPY_OK
};
} // namespace

bool OverlayWindow::RunModal(HINSTANCE hInst, CaptureMode initialMode, OverlayResult& outResult) {
    OverlayWindow ov;
    if (!ov.Init(hInst, initialMode)) {
        outResult.action = OverlayResult::Action::Cancelled;
        return false;
    }

    MSG msg{};
    while (!ov.done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ov.CancelInlineText();
    outResult = std::move(ov.result_);
    if (ov.hwnd_ && IsWindow(ov.hwnd_)) {
        DestroyWindow(ov.hwnd_);
    }
    ov.desktopBitmap_.Reset();
    ov.d2d_.Shutdown();
    ov.desktopPixels_.Clear();
    return outResult.action != OverlayResult::Action::Cancelled;
}

bool OverlayWindow::Init(HINSTANCE hInst, CaptureMode initialMode) {
    hInst_ = hInst;
    const bool startFullscreen = (initialMode == CaptureMode::Fullscreen);
    mode_ = startFullscreen ? CaptureMode::Rect : initialMode;
    instantCopyOnRelease_ = SettingsStore::LoadSnip().instantCopyOnRelease;
    if (!ScreenCapture::CaptureVirtualDesktop(desktopPixels_, virtualBounds_)) {
        return false;
    }
    windows_ = ScreenCapture::EnumVisibleWindows(nullptr);

    paletteColors_ = {
        ColorF::FromHex(0xFF3B30),
        ColorF::FromHex(0xFF9500),
        ColorF::FromHex(0xFFCC00),
        ColorF::FromHex(0x34C759),
        ColorF::FromHex(0x0A84FF),
        ColorF::FromHex(0xAF52DE),
        ColorF::FromHex(0xFFFFFF),
        ColorF::FromHex(0x1C1C1E)
    };

    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = kOverlayClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    int vw = virtualBounds_.right - virtualBounds_.left;
    int vh = virtualBounds_.bottom - virtualBounds_.top;
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kOverlayClass, L"LiteSnip Capture",
        WS_POPUP,
        virtualBounds_.left, virtualBounds_.top, vw, vh,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    if (!d2d_.Initialize(hwnd_, static_cast<uint32_t>(vw), static_cast<uint32_t>(vh))) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        return false;
    }
    desktopBitmap_ = d2d_.CreateBitmapFromPixels(desktopPixels_);
    bitmapGen_ = d2d_.DeviceGeneration();

    POINT pt{};
    GetCursorPos(&pt);
    cursorPos_ = { static_cast<float>(pt.x - virtualBounds_.left), static_cast<float>(pt.y - virtualBounds_.top) };
    if (startFullscreen) {
        selection_ = { 0.0f, 0.0f, static_cast<float>(desktopPixels_.width), static_cast<float>(desktopPixels_.height) };
        hasSelection_ = true;
    } else {
        UpdateHoveredWindow(cursorPos_);
    }
    LayoutModeBar();
    if (hasSelection_) {
        LayoutActionBar();
    }

    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    Render();
    return true;
}

void OverlayWindow::EnsureDeviceResources() {
    if (d2d_.IsValid() && bitmapGen_ != d2d_.DeviceGeneration()) {
        desktopBitmap_ = d2d_.CreateBitmapFromPixels(desktopPixels_);
        bitmapGen_ = d2d_.DeviceGeneration();
    }
}

RectF OverlayWindow::GetMonitorClientRect(PointF clientPt) const {
    POINT sp{
        static_cast<LONG>(std::lround(clientPt.x)) + virtualBounds_.left,
        static_cast<LONG>(std::lround(clientPt.y)) + virtualBounds_.top
    };
    HMONITOR mon = MonitorFromPoint(sp, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {
            static_cast<float>(mi.rcMonitor.left - virtualBounds_.left),
            static_cast<float>(mi.rcMonitor.top - virtualBounds_.top),
            static_cast<float>(mi.rcMonitor.right - virtualBounds_.left),
            static_cast<float>(mi.rcMonitor.bottom - virtualBounds_.top)
        };
    }
    return { 0.0f, 0.0f, static_cast<float>(d2d_.Width()), static_cast<float>(d2d_.Height()) };
}

float OverlayWindow::GetMonitorDpi(PointF clientPt) const {
    POINT sp{
        static_cast<LONG>(std::lround(clientPt.x)) + virtualBounds_.left,
        static_cast<LONG>(std::lround(clientPt.y)) + virtualBounds_.top
    };
    HMONITOR mon = MonitorFromPoint(sp, MONITOR_DEFAULTTONEAREST);
    if (mon) {
        HMODULE shcore = GetModuleHandleW(L"shcore.dll");
        if (!shcore) shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (shcore) {
            using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
            auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"));
            UINT dx = 96, dy = 96;
            if (fn && SUCCEEDED(fn(mon, 0 /*MDT_EFFECTIVE_DPI*/, &dx, &dy)) && dx > 0) {
                return static_cast<float>(dx) / 96.0f;
            }
        }
    }
    return GetWindowDpiScale(hwnd_);
}

void OverlayWindow::LayoutModeBar() {
    modeButtons_.clear();
    // Position centered at top of the monitor where the cursor currently is
    RectF monRc = GetMonitorClientRect(cursorPos_);
    float dpi = GetMonitorDpi(cursorPos_);

    float btnSz = 34.0f * dpi;
    float gap = 4.0f * dpi;
    float pad = 6.0f * dpi;
    int count = 9;
    float barW = pad * 2 + count * btnSz + count * gap + 8.0f * dpi;
    float barH = btnSz + pad * 2;
    float bx = monRc.left + (monRc.Width() - barW) * 0.5f;
    float by = monRc.top + 14.0f * dpi;
    modeBarRect_ = { bx, by, bx + barW, by + barH };

    float x = bx + pad;
    float y = by + pad;
    auto add = [&](int id, IconId ic, const wchar_t* tip, bool active, bool danger = false) {
        modeButtons_.push_back({ id, ic, L"", tip, { x, y, x + btnSz, y + btnSz }, active, true, false, danger, false });
        x += btnSz + gap;
    };

    add(OV_MODE_RECT, IconId::RegionSelect, L"矩形选区 (支持自动识别窗口)", mode_ == CaptureMode::Rect);
    add(OV_MODE_WINDOW, IconId::WindowSelect, L"窗口选区 (单击捕获窗口)", mode_ == CaptureMode::Window);
    add(OV_MODE_LASSO, IconId::LassoSelect, L"自由形状套索截图", mode_ == CaptureMode::Lasso);
    add(OV_MODE_OCR, IconId::OcrText, L"OCR 框选提字 (Win+Shift+T / Alt+O)", mode_ == CaptureMode::Ocr);
    add(OV_MODE_FULLSCREEN, IconId::Fullscreen, L"捕获全屏 (按住Ctrl点击可停留标注)", false);
    add(OV_MODE_DELAY3, IconId::DelayClock, L"延时 3 秒后截图", false);
    add(OV_MODE_RECORD, IconId::RecordVideo, L"区域录屏 (H.264 MP4)", mode_ == CaptureMode::Record, true);
    add(OV_TOGGLE_INSTANT_COPY, IconId::Copy, L"立即复制到剪贴板 (开启后选区/套索/全屏即拷；按住Ctrl可停留标注)", instantCopyOnRelease_);

    modeButtons_.push_back({ 0, IconId::None, L"", L"", { x, y, x + 8.0f * dpi, y + btnSz }, false, false, true });
    x += 8.0f * dpi + gap;
    add(OV_CANCEL, IconId::Close, L"取消截图 (Esc)", false, true);
}

void OverlayWindow::LayoutActionBar() {
    actionButtons_.clear();
    colorSwatches_.clear();
    actionBarRect_ = {};
    styleBarRect_ = {};
    if (!hasSelection_) return;

    RectF sel = selection_.Normalized();
    PointF selCenter{ (sel.left + sel.right) * 0.5f, (sel.top + sel.bottom) * 0.5f };
    RectF monRc = GetMonitorClientRect(selCenter);
    float dpi = GetMonitorDpi(selCenter);

    float btnSz = 32.0f * dpi;
    float gap = 2.0f * dpi;
    float pad = 6.0f * dpi;

    struct Spec { int id; IconId ic; const wchar_t* tip; bool active; bool enabled; bool sep; bool danger; bool accent; };
    std::vector<Spec> specs;

    if (mode_ == CaptureMode::Record) {
        specs = {
            { OV_RECORD_SEL, IconId::RecordVideo, L"开始录制此区域 (MP4)", false, true, false, true, true },
            { OV_CANCEL, IconId::Close, L"取消 (Esc)", false, true, false, false, false }
        };
    } else {
        specs = {
            { OV_TOOL_RECT, IconId::RectShape, L"矩形", activeTool_ == AnnotationTool::Rect, true, false, false, false },
            { OV_TOOL_ELLIPSE, IconId::EllipseShape, L"椭圆", activeTool_ == AnnotationTool::Ellipse, true, false, false, false },
            { OV_TOOL_ARROW, IconId::ArrowTool, L"箭头", activeTool_ == AnnotationTool::Arrow, true, false, false, false },
            { OV_TOOL_LINE, IconId::LineTool, L"直线", activeTool_ == AnnotationTool::Line, true, false, false, false },
            { OV_TOOL_PEN, IconId::PenTool, L"画笔", activeTool_ == AnnotationTool::Pen, true, false, false, false },
            { OV_TOOL_HIGHLIGHT, IconId::HighlighterTool, L"荧光笔", activeTool_ == AnnotationTool::Highlighter, true, false, false, false },
            { OV_TOOL_MOSAIC, IconId::MosaicTool, L"马赛克", activeTool_ == AnnotationTool::Mosaic, true, false, false, false },
            { OV_TOOL_BLUR, IconId::BlurTool, L"高斯模糊", activeTool_ == AnnotationTool::Blur, true, false, false, false },
            { OV_TOOL_REDACT, IconId::RedactBlack, L"涂黑脱敏", activeTool_ == AnnotationTool::Redact, true, false, false, false },
            { OV_TOOL_TEXT, IconId::TextTool, L"文字", activeTool_ == AnnotationTool::Text, true, false, false, false },
            { OV_TOOL_STEP, IconId::StepNumber, L"序号 ①②③", activeTool_ == AnnotationTool::Step, true, false, false, false },
            { 0, IconId::None, L"", false, false, true, false, false },
            { OV_UNDO, IconId::Undo, L"撤销 (Ctrl+Z)", false, annotations_.CanUndo(), false, false, false },
            { OV_REDO, IconId::Redo, L"重做 (Ctrl+Y)", false, annotations_.CanRedo(), false, false, false },
            { 0, IconId::None, L"", false, false, true, false, false },
            { OV_OCR, IconId::OcrText, L"OCR 文字识别 (O)", false, true, false, false, false },
            { OV_PIN, IconId::PinScreen, L"贴图置顶到桌面 (T)", false, true, false, false, false },
            { OV_EDIT, IconId::EditMode, L"在完整编辑器中打开", false, true, false, false, false },
            { OV_RECORD_SEL, IconId::RecordVideo, L"录制选区视频 (MP4)", false, true, false, false, false },
            { OV_QUICKSAVE, IconId::Folder, L"快存 PNG", false, true, false, false, false },
            { OV_SAVEAS, IconId::Save, L"另存为... (Ctrl+S)", false, true, false, false, false },
            { OV_CANCEL, IconId::Close, L"取消 (Esc)", false, true, false, true, false },
            { OV_COPY_OK, IconId::Check, L"复制到剪贴板并完成 (Enter)", false, true, false, false, true }
        };
    }

    float totalW = pad * 2;
    for (const auto& s : specs) totalW += (s.sep ? 8.0f * dpi : btnSz) + gap;
    totalW -= gap;
    float barH = btnSz + pad * 2;

    float bx = Clamp(sel.right - totalW, monRc.left + 8.0f * dpi, std::max(monRc.left + 8.0f * dpi, monRc.right - totalW - 8.0f * dpi));
    float by = sel.bottom + 8.0f * dpi;
    if (by + barH + 44.0f * dpi > monRc.bottom) {
        by = sel.top - barH - 8.0f * dpi;
        if (by < monRc.top + 8.0f * dpi) by = sel.bottom - barH - 8.0f * dpi;
    }
    by = Clamp(by, monRc.top + 8.0f * dpi, std::max(monRc.top + 8.0f * dpi, monRc.bottom - barH - 8.0f * dpi));
    actionBarRect_ = { bx, by, bx + totalW, by + barH };

    float x = bx + pad;
    float y = by + pad;
    for (const auto& s : specs) {
        float w = s.sep ? 8.0f * dpi : btnSz;
        actionButtons_.push_back({ s.id, s.ic, L"", s.tip, { x, y, x + w, y + btnSz }, s.active, s.enabled, s.sep, s.danger, s.accent });
        x += w + gap;
    }

    // Color swatch sub-bar when any drawing tool is active
    if (activeTool_ != AnnotationTool::None && activeTool_ != AnnotationTool::Mosaic &&
        activeTool_ != AnnotationTool::Blur && activeTool_ != AnnotationTool::Redact) {
        float swSz = 24.0f * dpi;
        float swW = pad * 2 + static_cast<float>(paletteColors_.size()) * (swSz + 4.0f * dpi);
        float swH = swSz + pad * 2;
        float sy = (by + barH + swH + 6.0f * dpi <= monRc.bottom) ? (by + barH + 6.0f * dpi) : (by - swH - 6.0f * dpi);
        styleBarRect_ = { bx, sy, bx + swW, sy + swH };
        float cx = bx + pad;
        for (size_t i = 0; i < paletteColors_.size(); ++i) {
            colorSwatches_.push_back({ cx, sy + pad, cx + swSz, sy + pad + swSz });
            cx += swSz + 4.0f * dpi;
        }
    }
}

void OverlayWindow::UpdateHoveredWindow(PointF pt) {
    hoveredWinRect_ = {};
    if (hasSelection_ || mode_ == CaptureMode::Lasso) return;
    int sx = static_cast<int>(pt.x) + virtualBounds_.left;
    int sy = static_cast<int>(pt.y) + virtualBounds_.top;
    for (const auto& w : windows_) {
        if (sx >= w.rect.left && sx < w.rect.right && sy >= w.rect.top && sy < w.rect.bottom) {
            hoveredWinRect_ = {
                static_cast<float>(std::max<LONG>(virtualBounds_.left, w.rect.left) - virtualBounds_.left),
                static_cast<float>(std::max<LONG>(virtualBounds_.top, w.rect.top) - virtualBounds_.top),
                static_cast<float>(std::min<LONG>(virtualBounds_.right, w.rect.right) - virtualBounds_.left),
                static_cast<float>(std::min<LONG>(virtualBounds_.bottom, w.rect.bottom) - virtualBounds_.top)
            };
            break;
        }
    }
}

int OverlayWindow::HitTestHandle(PointF pt) const {
    if (!hasSelection_) return -1;
    RectF s = selection_.Normalized();
    float mx = (s.left + s.right) * 0.5f;
    float my = (s.top + s.bottom) * 0.5f;
    PointF handles[8] = {
        { s.left, s.top }, { mx, s.top }, { s.right, s.top },
        { s.right, my }, { s.right, s.bottom }, { mx, s.bottom },
        { s.left, s.bottom }, { s.left, my }
    };
    for (int i = 0; i < 8; ++i) {
        if (std::hypot(pt.x - handles[i].x, pt.y - handles[i].y) <= 9.0f) return i;
    }
    return -1;
}

void OverlayWindow::DrawSelectionHandles(const ThemePalette& pal, float dpi) {
    auto* dc = d2d_.DC();
    RectF s = selection_.Normalized();
    float mx = (s.left + s.right) * 0.5f;
    float my = (s.top + s.bottom) * 0.5f;
    PointF handles[8] = {
        { s.left, s.top }, { mx, s.top }, { s.right, s.top },
        { s.right, my }, { s.right, s.bottom }, { mx, s.bottom },
        { s.left, s.bottom }, { s.left, my }
    };
    float r = 4.5f * dpi;
    for (const auto& h : handles) {
        dc->FillEllipse(D2D1::Ellipse(ToD2D(h), r, r), d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF)));
        dc->DrawEllipse(D2D1::Ellipse(ToD2D(h), r, r), d2d_.SolidBrush(pal.accent), 1.8f);
    }
}

void OverlayWindow::DrawMagnifier(const ThemePalette& pal, float dpi) {
    if (!desktopPixels_.Valid()) return;
    int px = Clamp(static_cast<int>(cursorPos_.x), 0, desktopPixels_.width - 1);
    int py = Clamp(static_cast<int>(cursorPos_.y), 0, desktopPixels_.height - 1);

    float cell = 11.0f * dpi;
    int gridN = 11; // 11x11 pixels around cursor
    float gridSz = cell * gridN;
    float infoH = 44.0f * dpi;
    float boxW = gridSz;
    float boxH = gridSz + infoH;

    RectF monRc = GetMonitorClientRect(cursorPos_);
    float bx = cursorPos_.x + 22.0f * dpi;
    float by = cursorPos_.y + 22.0f * dpi;
    if (bx + boxW > monRc.right - 8.0f) bx = cursorPos_.x - boxW - 22.0f * dpi;
    if (by + boxH > monRc.bottom - 8.0f) by = cursorPos_.y - boxH - 22.0f * dpi;
    bx = Clamp(bx, monRc.left + 8.0f, std::max(monRc.left + 8.0f, monRc.right - boxW - 8.0f));
    by = Clamp(by, monRc.top + 8.0f, std::max(monRc.top + 8.0f, monRc.bottom - boxH - 8.0f));

    RectF card{ bx, by, bx + boxW, by + boxH };
    ui::DrawCard(d2d_, card, 8.0f * dpi, pal, true);

    auto* dc = d2d_.DC();
    int half = gridN / 2;
    for (int gy = 0; gy < gridN; ++gy) {
        for (int gx = 0; gx < gridN; ++gx) {
            int sx = Clamp(px + gx - half, 0, desktopPixels_.width - 1);
            int sy = Clamp(py + gy - half, 0, desktopPixels_.height - 1);
            const uint8_t* p = desktopPixels_.Row(sy) + sx * 4;
            ColorF c = ColorF::FromRGBA(p[2], p[1], p[0], 255);
            RectF cr{ bx + gx * cell, by + gy * cell, bx + (gx + 1) * cell, by + (gy + 1) * cell };
            dc->FillRectangle(ToD2D(cr), d2d_.SolidBrush(c));
        }
    }

    // Subtle pixel grid + center pixel highlight
    auto* gridBrush = d2d_.SolidBrush(ColorF{ 1, 1, 1, 0.16f });
    for (int i = 1; i < gridN; ++i) {
        dc->DrawLine(D2D1::Point2F(bx + i * cell, by), D2D1::Point2F(bx + i * cell, by + gridSz), gridBrush, 0.7f);
        dc->DrawLine(D2D1::Point2F(bx, by + i * cell), D2D1::Point2F(bx + gridSz, by + i * cell), gridBrush, 0.7f);
    }
    RectF centerCell{ bx + half * cell, by + half * cell, bx + (half + 1) * cell, by + (half + 1) * cell };
    dc->DrawRectangle(ToD2D(centerCell), d2d_.SolidBrush(pal.accent), 2.0f);

    // Pixel color & coordinates readout
    const uint8_t* cp = desktopPixels_.Row(py) + px * 4;
    uint8_t r = cp[2], g = cp[1], b = cp[0];
    wchar_t line1[64]{}, line2[64]{};
    swprintf_s(line1, L"#%02X%02X%02X  (%d, %d)", r, g, b, px + virtualBounds_.left, py + virtualBounds_.top);
    swprintf_s(line2, L"RGB(%u,%u,%u)  [C 复制色值]", r, g, b);

    RectF swatch{ bx + 8.0f * dpi, by + gridSz + 10.0f * dpi, bx + 26.0f * dpi, by + gridSz + 28.0f * dpi };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(swatch), 4.0f, 4.0f), d2d_.SolidBrush(ColorF::FromRGBA(r, g, b, 255)));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(swatch), 4.0f, 4.0f), d2d_.SolidBrush(pal.borderStrong), 1.0f);

    d2d_.DrawTextSimple(line1, { swatch.right + 6.0f * dpi, by + gridSz + 4.0f * dpi, card.right - 4.0f, by + gridSz + 23.0f * dpi },
        11.0f * dpi, pal.textPrimary, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    d2d_.DrawTextSimple(line2, { swatch.right + 6.0f * dpi, by + gridSz + 22.0f * dpi, card.right - 4.0f, card.bottom - 2.0f },
        10.0f * dpi, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL);
}

void OverlayWindow::Render() {
    EnsureDeviceResources();
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    auto pal = GetThemePalette(IsSystemDarkMode());
    float vw = static_cast<float>(d2d_.Width());
    float vh = static_cast<float>(d2d_.Height());
    float dpi = GetMonitorDpi(cursorPos_);

    // 1. Frozen desktop background
    if (desktopBitmap_) {
        dc->DrawBitmap(desktopBitmap_.Get(), D2D1::RectF(0, 0, vw, vh), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    }

    // 2. Dim mask & live cutout preview
    auto* dimBrush = d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.50f });
    if (mode_ == CaptureMode::Lasso) {
        // Dim whole screen first; then punch out the exact live lasso polygon at full brightness!
        dc->FillRectangle(D2D1::RectF(0, 0, vw, vh), dimBrush);

        if (lassoPoints_.size() >= 3 && desktopBitmap_) {
            ComPtr<ID2D1PathGeometry> fillGeo;
            ComPtr<ID2D1GeometrySink> fillSink;
            if (SUCCEEDED(d2d_.D2DFactory()->CreatePathGeometry(fillGeo.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(fillGeo->Open(fillSink.ReleaseAndGetAddressOf()))) {
                fillSink->SetFillMode(D2D1_FILL_MODE_WINDING);
                fillSink->BeginFigure(ToD2D(lassoPoints_[0]), D2D1_FIGURE_BEGIN_FILLED);
                for (size_t i = 1; i < lassoPoints_.size(); ++i) fillSink->AddLine(ToD2D(lassoPoints_[i]));
                fillSink->EndFigure(D2D1_FIGURE_END_CLOSED);
                fillSink->Close();

                ComPtr<ID2D1Layer> lassoLayer;
                if (SUCCEEDED(dc->CreateLayer(lassoLayer.ReleaseAndGetAddressOf()))) {
                    dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), fillGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE), lassoLayer.Get());
                    dc->DrawBitmap(desktopBitmap_.Get(), D2D1::RectF(0, 0, vw, vh), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);

                    if (hasSelection_) {
                        for (const auto& it : annotations_.Items()) {
                            AnnotationStore::RenderItem(d2d_, it, desktopPixels_, desktopBitmap_.Get(), false);
                        }
                        if (drawingAnno_) {
                            AnnotationStore::RenderItem(d2d_, draftAnno_, desktopPixels_, desktopBitmap_.Get(), false);
                        }
                    }
                    dc->PopLayer();
                }
            }

            // Live dimension badge for lasso bounding box
            RectF lbb{ lassoPoints_[0].x, lassoPoints_[0].y, lassoPoints_[0].x, lassoPoints_[0].y };
            for (const auto& p : lassoPoints_) {
                lbb.left = std::min(lbb.left, p.x);
                lbb.top = std::min(lbb.top, p.y);
                lbb.right = std::max(lbb.right, p.x);
                lbb.bottom = std::max(lbb.bottom, p.y);
            }
            if (lbb.Width() >= 6.0f && lbb.Height() >= 6.0f) {
                wchar_t dimBuf[64]{};
                swprintf_s(dimBuf, L"%d × %d",
                    static_cast<int>(std::lround(lbb.Width())),
                    static_cast<int>(std::lround(lbb.Height())));
                float bW = 86.0f * dpi, bH = 24.0f * dpi;
                float bx = Clamp(lbb.left, 8.0f * dpi, std::max(8.0f * dpi, vw - bW - 8.0f * dpi));
                float by = (lbb.top >= bH + 6.0f) ? (lbb.top - bH - 6.0f) : (lbb.top + 6.0f);
                RectF badge{ bx, by, bx + bW, by + bH };
                dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(badge), 5.0f, 5.0f), d2d_.SolidBrush(ColorF::FromHex(0x141418, 0.86f)));
                d2d_.DrawTextSimple(dimBuf, badge, 11.5f * dpi, ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            }
        }

        // Dual-contrast lasso contour + dashed closing guide while tracing
        if (lassoPoints_.size() >= 2) {
            auto* solidStyle = d2d_.RoundSolidStroke();
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2d_.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->BeginFigure(ToD2D(lassoPoints_[0]), D2D1_FIGURE_BEGIN_HOLLOW);
                for (size_t i = 1; i < lassoPoints_.size(); ++i) sink->AddLine(ToD2D(lassoPoints_[i]));
                sink->EndFigure(hasSelection_ ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(pg.Get(), d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.38f }), 2.2f, solidStyle);
                dc->DrawGeometry(pg.Get(), d2d_.SolidBrush(pal.accent), 1.35f, solidStyle);
            }

            if (drawingLasso_) {
                auto* dashStyle = d2d_.LassoDashedStroke();
                dc->DrawLine(ToD2D(lassoPoints_.back()), ToD2D(lassoPoints_[0]),
                    d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.72f)), 1.15f, dashStyle);
                float r = 2.8f * dpi;
                dc->FillEllipse(D2D1::Ellipse(ToD2D(lassoPoints_[0]), r, r), d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF)));
                dc->DrawEllipse(D2D1::Ellipse(ToD2D(lassoPoints_[0]), r, r), d2d_.SolidBrush(pal.accent), 1.2f);
            }
        }
    } else {
        RectF activeRect = hasSelection_ ? selection_.Normalized() : hoveredWinRect_;
        if (!activeRect.Empty()) {
            dc->FillRectangle(D2D1::RectF(0, 0, vw, activeRect.top), dimBrush);
            dc->FillRectangle(D2D1::RectF(0, activeRect.bottom, vw, vh), dimBrush);
            dc->FillRectangle(D2D1::RectF(0, activeRect.top, activeRect.left, activeRect.bottom), dimBrush);
            dc->FillRectangle(D2D1::RectF(activeRect.right, activeRect.top, vw, activeRect.bottom), dimBrush);

            // Render inline annotations clipped inside selection
            if (hasSelection_) {
                dc->PushAxisAlignedClip(ToD2D(activeRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                for (const auto& it : annotations_.Items()) {
                    AnnotationStore::RenderItem(d2d_, it, desktopPixels_, desktopBitmap_.Get(), false);
                }
                if (drawingAnno_) {
                    AnnotationStore::RenderItem(d2d_, draftAnno_, desktopPixels_, desktopBitmap_.Get(), false);
                }
                dc->PopAxisAlignedClip();
            }

            // Crisp accent border
            ColorF frameCol = (mode_ == CaptureMode::Record)
                ? pal.danger
                : ((mode_ == CaptureMode::Ocr) ? ColorF::FromHex(0x00C7BE) : pal.accent);
            dc->DrawRectangle(ToD2D(activeRect), d2d_.SolidBrush(frameCol), hasSelection_ ? 2.0f : 2.5f);

            // Dimension badge above top-left of selection
            wchar_t dimBuf[64]{};
            swprintf_s(dimBuf, L"%d × %d",
                static_cast<int>(std::lround(activeRect.Width())),
                static_cast<int>(std::lround(activeRect.Height())));
            float bW = 86.0f * dpi, bH = 24.0f * dpi;
            float bx = activeRect.left;
            float by = (activeRect.top >= bH + 6.0f) ? (activeRect.top - bH - 6.0f) : (activeRect.top + 6.0f);
            RectF badge{ bx, by, bx + bW, by + bH };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(badge), 5.0f, 5.0f), d2d_.SolidBrush(ColorF::FromHex(0x141418, 0.86f)));
            d2d_.DrawTextSimple(dimBuf, badge, 11.5f * dpi, ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

            if (hasSelection_ && activeTool_ == AnnotationTool::None) {
                DrawSelectionHandles(pal, dpi);
            }
        } else {
            dc->FillRectangle(D2D1::RectF(0, 0, vw, vh), dimBrush);
        }
    }

    // 3. Top floating capture mode capsule
    ui::DrawCard(d2d_, modeBarRect_, 10.0f * dpi, pal, true);
    for (int i = 0; i < static_cast<int>(modeButtons_.size()); ++i) {
        ui::DrawButton(d2d_, modeButtons_[i], pal, dpi, i == hoveredModeBtn_, pressedIsMode_ && i == pressedBtn_);
    }

    // 4. Selection floating action & annotation bar
    if (hasSelection_ && !actionBarRect_.Empty()) {
        ui::DrawCard(d2d_, actionBarRect_, 10.0f * dpi, pal, true);
        for (int i = 0; i < static_cast<int>(actionButtons_.size()); ++i) {
            ui::DrawButton(d2d_, actionButtons_[i], pal, dpi, i == hoveredActionBtn_, !pressedIsMode_ && i == pressedBtn_);
        }
        if (!styleBarRect_.Empty()) {
            ui::DrawCard(d2d_, styleBarRect_, 8.0f * dpi, pal, true);
            for (size_t i = 0; i < colorSwatches_.size(); ++i) {
                bool sel = std::fabs(paletteColors_[i].r - activeColor_.r) < 0.02f &&
                           std::fabs(paletteColors_[i].g - activeColor_.g) < 0.02f &&
                           std::fabs(paletteColors_[i].b - activeColor_.b) < 0.02f;
                ui::DrawColorSwatch(d2d_, colorSwatches_[i], paletteColors_[i], sel, pal, dpi);
            }
        }
    }

    // 5. Pixel magnifier + color picker while selecting or before lock (hidden while tracing lasso)
    if ((!hasSelection_ || draggingSelection_ || activeHandle_ >= 0) && !drawingLasso_ && !modeBarRect_.Contains(cursorPos_.x, cursorPos_.y)) {
        DrawMagnifier(pal, dpi);
    }

    // 6. Tooltip & toast
    if (hoveredModeBtn_ >= 0 && hoveredModeBtn_ < static_cast<int>(modeButtons_.size()) && !modeButtons_[hoveredModeBtn_].tooltip.empty()) {
        const auto& b = modeButtons_[hoveredModeBtn_];
        ui::DrawTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom }, { 0, 0, vw, vh }, pal, dpi);
    } else if (hoveredActionBtn_ >= 0 && hoveredActionBtn_ < static_cast<int>(actionButtons_.size()) && !actionButtons_[hoveredActionBtn_].tooltip.empty()) {
        const auto& b = actionButtons_[hoveredActionBtn_];
        ui::DrawTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom }, { 0, 0, vw, vh }, pal, dpi);
    }

    if (toast_.Active()) {
        ui::DrawToast(d2d_, toast_, GetMonitorClientRect(cursorPos_), pal, dpi);
    }

    if (!d2d_.EndDraw(true)) {
        desktopBitmap_.Reset();
        EnsureDeviceResources();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

LRESULT CALLBACK OverlayWindow::TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_KEYDOWN) {
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_RETURN && !shift && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_APP_COMMIT_TEXT, 0, 0);
            return 0;
        }
        if (wp == VK_ESCAPE && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_APP_CANCEL_TEXT, 0, 0);
            return 0;
        }
    }
    return CallWindowProcW(self ? self->origTextEditProc_ : DefWindowProcW, hwnd, msg, wp, lp);
}

void OverlayWindow::BeginInlineText(PointF pos) {
    CommitInlineText();
    textPos_ = pos;
    float fontSize = 20.0f;
    textEditFont_ = CreateFontW(-static_cast<int>(std::lround(fontSize)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    float lum = 0.299f * activeColor_.r + 0.587f * activeColor_.g + 0.114f * activeColor_.b;
    textEditBg_ = CreateSolidBrush(lum > 0.45f ? RGB(24, 26, 32) : RGB(250, 250, 252));

    int ex = static_cast<int>(std::lround(pos.x)) - 4;
    int ey = static_cast<int>(std::lround(pos.y)) - 3;
    int ew = 260;
    int eh = 34;
    textEditHwnd_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        ex, ey, ew, eh, hwnd_, nullptr, hInst_, nullptr);
    if (textEditHwnd_) {
        SendMessageW(textEditHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(textEditFont_), TRUE);
        SetWindowLongPtrW(textEditHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        origTextEditProc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(textEditHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TextEditSubclassProc)));
        SetFocus(textEditHwnd_);
    }
}

void OverlayWindow::CancelInlineText() {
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

void OverlayWindow::CommitInlineText() {
    if (!textEditHwnd_) return;
    int len = GetWindowTextLengthW(textEditHwnd_);
    std::wstring text;
    if (len > 0) {
        text.resize(static_cast<size_t>(len) + 1);
        GetWindowTextW(textEditHwnd_, text.data(), len + 1);
        text.resize(static_cast<size_t>(len));
    }
    CancelInlineText();
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
    if (!text.empty()) {
        AnnotationItem it{};
        it.type = AnnotationTool::Text;
        it.p0 = textPos_;
        it.color = activeColor_;
        it.fontSize = 20.0f;
        it.text = std::move(text);
        PointF sz = d2d_.MeasureText(it.text, it.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1600.0f);
        it.measuredW = sz.x;
        it.measuredH = sz.y;
        annotations_.Add(std::move(it));
        LayoutActionBar();
    }
}

bool OverlayWindow::BakeSelected(PixelBuffer& out, bool applyBeautify) {
    if (!hasSelection_) return false;
    CommitInlineText();
    RectF sel = selection_.Normalized();
    const auto& poly = (mode_ == CaptureMode::Lasso && lassoPoints_.size() >= 3) ? lassoPoints_ : std::vector<PointF>{};
    return AnnotationStore::BakeComposite(d2d_, desktopPixels_, sel, annotations_.Items(), poly, applyBeautify, out);
}

void OverlayWindow::Finish(OverlayResult::Action act) {
    result_.action = act;
    done_ = true;
    ShowWindow(hwnd_, SW_HIDE);
}

void OverlayWindow::ExecuteAction(int cmd) {
    CommitInlineText();
    auto settings = SettingsStore::LoadSnip();

    switch (cmd) {
    case OV_MODE_RECT: mode_ = CaptureMode::Rect; hasSelection_ = false; lassoPoints_.clear(); activeTool_ = AnnotationTool::None; LayoutModeBar(); LayoutActionBar(); break;
    case OV_MODE_WINDOW: mode_ = CaptureMode::Window; hasSelection_ = false; lassoPoints_.clear(); activeTool_ = AnnotationTool::None; LayoutModeBar(); LayoutActionBar(); break;
    case OV_MODE_LASSO: mode_ = CaptureMode::Lasso; hasSelection_ = false; lassoPoints_.clear(); activeTool_ = AnnotationTool::None; LayoutModeBar(); LayoutActionBar(); break;
    case OV_MODE_OCR: mode_ = CaptureMode::Ocr; hasSelection_ = false; lassoPoints_.clear(); activeTool_ = AnnotationTool::None; LayoutModeBar(); LayoutActionBar(); break;
    case OV_MODE_RECORD: mode_ = CaptureMode::Record; activeTool_ = AnnotationTool::None; LayoutModeBar(); LayoutActionBar(); break;
    case OV_MODE_FULLSCREEN: {
        mode_ = CaptureMode::Rect;
        lassoPoints_.clear();
        annotations_.Clear();
        activeTool_ = AnnotationTool::None;
        selection_ = { 0, 0, static_cast<float>(desktopPixels_.width), static_cast<float>(desktopPixels_.height) };
        hasSelection_ = true;
        bool holdCtrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (instantCopyOnRelease_ && !holdCtrl) {
            ExecuteAction(OV_COPY_OK);
            return;
        }
        LayoutModeBar();
        LayoutActionBar();
        break;
    }
    case OV_MODE_DELAY3:
        result_.delaySeconds = 3;
        Finish(OverlayResult::Action::DelayRetry);
        return;

    case OV_TOGGLE_INSTANT_COPY:
        instantCopyOnRelease_ = !instantCopyOnRelease_;
        settings.instantCopyOnRelease = instantCopyOnRelease_;
        SettingsStore::SaveSnip(settings);
        toast_.Show(instantCopyOnRelease_ ? L"已开启：画完松手立即复制到剪贴板 (按住Ctrl松手可标注)" : L"已关闭：松手后停留标注工具栏", 1800);
        SetTimer(hwnd_, kToastTimer, 1900, nullptr);
        LayoutModeBar();
        break;

    case OV_CANCEL:
        Finish(OverlayResult::Action::Cancelled);
        return;

    case OV_TOOL_RECT: activeTool_ = (activeTool_ == AnnotationTool::Rect) ? AnnotationTool::None : AnnotationTool::Rect; LayoutActionBar(); break;
    case OV_TOOL_ELLIPSE: activeTool_ = (activeTool_ == AnnotationTool::Ellipse) ? AnnotationTool::None : AnnotationTool::Ellipse; LayoutActionBar(); break;
    case OV_TOOL_ARROW: activeTool_ = (activeTool_ == AnnotationTool::Arrow) ? AnnotationTool::None : AnnotationTool::Arrow; LayoutActionBar(); break;
    case OV_TOOL_LINE: activeTool_ = (activeTool_ == AnnotationTool::Line) ? AnnotationTool::None : AnnotationTool::Line; LayoutActionBar(); break;
    case OV_TOOL_PEN: activeTool_ = (activeTool_ == AnnotationTool::Pen) ? AnnotationTool::None : AnnotationTool::Pen; LayoutActionBar(); break;
    case OV_TOOL_HIGHLIGHT: activeTool_ = (activeTool_ == AnnotationTool::Highlighter) ? AnnotationTool::None : AnnotationTool::Highlighter; LayoutActionBar(); break;
    case OV_TOOL_MOSAIC: activeTool_ = (activeTool_ == AnnotationTool::Mosaic) ? AnnotationTool::None : AnnotationTool::Mosaic; LayoutActionBar(); break;
    case OV_TOOL_BLUR: activeTool_ = (activeTool_ == AnnotationTool::Blur) ? AnnotationTool::None : AnnotationTool::Blur; LayoutActionBar(); break;
    case OV_TOOL_REDACT: activeTool_ = (activeTool_ == AnnotationTool::Redact) ? AnnotationTool::None : AnnotationTool::Redact; LayoutActionBar(); break;
    case OV_TOOL_TEXT: activeTool_ = (activeTool_ == AnnotationTool::Text) ? AnnotationTool::None : AnnotationTool::Text; LayoutActionBar(); break;
    case OV_TOOL_STEP: activeTool_ = (activeTool_ == AnnotationTool::Step) ? AnnotationTool::None : AnnotationTool::Step; LayoutActionBar(); break;
    case OV_UNDO: annotations_.Undo(); LayoutActionBar(); break;
    case OV_REDO: annotations_.Redo(); LayoutActionBar(); break;

    case OV_OCR: {
        PixelBuffer baked;
        if (BakeSelected(baked, false)) {
            result_.image = std::move(baked);
            Finish(OverlayResult::Action::OpenOcrPopup);
            return;
        }
        break;
    }

    case OV_PIN: {
        PixelBuffer baked;
        if (BakeSelected(baked, settings.beautifyShadow)) {
            RectF sel = selection_.Normalized();
            result_.image = std::move(baked);
            result_.screenRect = {
                static_cast<LONG>(sel.left) + virtualBounds_.left,
                static_cast<LONG>(sel.top) + virtualBounds_.top,
                static_cast<LONG>(sel.right) + virtualBounds_.left,
                static_cast<LONG>(sel.bottom) + virtualBounds_.top
            };
            Finish(OverlayResult::Action::PinToScreen);
            return;
        }
        break;
    }

    case OV_EDIT: {
        PixelBuffer baked;
        if (BakeSelected(baked, false)) {
            result_.image = std::move(baked);
            Finish(OverlayResult::Action::OpenEditor);
            return;
        }
        break;
    }

    case OV_RECORD_SEL: {
        RectF sel = selection_.Normalized();
        result_.screenRect = {
            static_cast<LONG>(sel.left) + virtualBounds_.left,
            static_cast<LONG>(sel.top) + virtualBounds_.top,
            static_cast<LONG>(sel.right) + virtualBounds_.left,
            static_cast<LONG>(sel.bottom) + virtualBounds_.top
        };
        Finish(OverlayResult::Action::StartRecord);
        return;
    }

    case OV_QUICKSAVE: {
        PixelBuffer baked;
        if (BakeSelected(baked, settings.beautifyShadow)) {
            CreateDirectoryW(settings.saveDir.c_str(), nullptr);
            std::wstring fmtExt = settings.defaultFormat;
            if (_wcsicmp(fmtExt.c_str(), L"webp") == 0 && !ImageCodec::IsWebpEncodeSupported()) fmtExt = L"png";
            std::wstring path = MakeUniqueFilePath(settings.saveDir, L"LiteSnip", fmtExt);
            ImageCodec::SaveImageFile(baked, path, ImageSaveFormat::Auto, settings.jpegQuality);
            if (settings.autoCopyOnCapture) ClipboardUtil::CopyImage(baked, hwnd_);
            Finish(OverlayResult::Action::CopiedOrSaved);
            return;
        }
        break;
    }

    case OV_SAVEAS: {
        PixelBuffer baked;
        if (BakeSelected(baked, settings.beautifyShadow)) {
            ShowWindow(hwnd_, SW_HIDE);
            std::wstring fileBuf(4096, L'\0');
            auto defName = L"LiteSnip_" + FormatCurrentTimestampForFilename() + L".png";
            wcsncpy_s(fileBuf.data(), fileBuf.size(), defName.c_str(), _TRUNCATE);
            bool hasWebp = ImageCodec::IsWebpEncodeSupported();
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.lpstrFilter = hasWebp
                ? L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0WebP 图像 (*.webp)\0*.webp\0BMP 图像 (*.bmp)\0*.bmp\0"
                : L"PNG 图像 (*.png)\0*.png\0JPEG 图像 (*.jpg)\0*.jpg\0BMP 图像 (*.bmp)\0*.bmp\0";
            ofn.lpstrFile = fileBuf.data();
            ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
            ofn.lpstrInitialDir = settings.saveDir.c_str();
            ofn.lpstrDefExt = nullptr;
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
            if (GetSaveFileNameW(&ofn)) {
                static const wchar_t* kExtsWebp[] = { L"png", L"jpg", L"webp", L"bmp" };
                static const wchar_t* kExtsNoWebp[] = { L"png", L"jpg", L"bmp" };
                size_t maxF = hasWebp ? 4 : 3;
                size_t fi = (ofn.nFilterIndex >= 1 && ofn.nFilterIndex <= maxF) ? (ofn.nFilterIndex - 1) : 0;
                std::wstring dst = EnsureFileExtension(fileBuf.c_str(), hasWebp ? kExtsWebp[fi] : kExtsNoWebp[fi]);
                ImageCodec::SaveImageFile(baked, dst, ImageSaveFormat::Auto, settings.jpegQuality);
                Finish(OverlayResult::Action::CopiedOrSaved);
                return;
            } else {
                ShowWindow(hwnd_, SW_SHOW);
                SetForegroundWindow(hwnd_);
            }
        }
        break;
    }

    case OV_COPY_OK: {
        PixelBuffer baked;
        if (BakeSelected(baked, settings.beautifyShadow)) {
            ClipboardUtil::CopyImage(baked, hwnd_);
            if (settings.autoSaveOnCapture) {
                CreateDirectoryW(settings.saveDir.c_str(), nullptr);
                std::wstring fmtExt = settings.defaultFormat;
                if (_wcsicmp(fmtExt.c_str(), L"webp") == 0 && !ImageCodec::IsWebpEncodeSupported()) fmtExt = L"png";
                std::wstring path = MakeUniqueFilePath(settings.saveDir, L"LiteSnip", fmtExt);
                ImageCodec::SaveImageFile(baked, path, ImageSaveFormat::Auto, settings.jpegQuality);
            }
            Finish(OverlayResult::Action::CopiedOrSaved);
            return;
        }
        break;
    }

    default: break;
    }
    Render();
}

LRESULT CALLBACK OverlayWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT OverlayWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Render();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        cursorPos_ = { mx, my };

        if (drawingLasso_) {
            if (lassoPoints_.empty() || std::hypot(mx - lassoPoints_.back().x, my - lassoPoints_.back().y) >= 3.0f) {
                lassoPoints_.push_back({ mx, my });
            }
            Render();
            return 0;
        }

        if (drawingAnno_) {
            PointF pt{ mx, my };
            if (draftAnno_.type == AnnotationTool::Pen || draftAnno_.type == AnnotationTool::Highlighter) {
                if ((GetKeyState(VK_SHIFT) & 0x8000) && draftAnno_.type == AnnotationTool::Highlighter) pt.y = draftAnno_.p0.y;
                if (draftAnno_.points.empty() || std::hypot(pt.x - draftAnno_.points.back().x, pt.y - draftAnno_.points.back().y) >= 2.0f) {
                    draftAnno_.points.push_back(pt);
                }
            } else {
                draftAnno_.p1 = pt;
            }
            Render();
            return 0;
        }

        if (draggingSelection_) {
            float dx = mx - dragStart_.x;
            float dy = my - dragStart_.y;
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                float side = std::max(std::fabs(dx), std::fabs(dy));
                dx = (dx >= 0 ? side : -side);
                dy = (dy >= 0 ? side : -side);
            }
            selection_ = RectF{ dragStart_.x, dragStart_.y, dragStart_.x + dx, dragStart_.y + dy }.Normalized();
            hasSelection_ = true;
            Render();
            return 0;
        }

        if (activeHandle_ >= 0) {
            RectF r = dragOrigSel_;
            if (activeHandle_ == 0 || activeHandle_ == 6 || activeHandle_ == 7) r.left = mx;
            if (activeHandle_ == 2 || activeHandle_ == 3 || activeHandle_ == 4) r.right = mx;
            if (activeHandle_ == 0 || activeHandle_ == 1 || activeHandle_ == 2) r.top = my;
            if (activeHandle_ == 4 || activeHandle_ == 5 || activeHandle_ == 6) r.bottom = my;
            selection_ = r.Normalized();
            LayoutActionBar();
            Render();
            return 0;
        }

        if (movingSelection_) {
            float dx = mx - dragStart_.x;
            float dy = my - dragStart_.y;
            float vw = static_cast<float>(d2d_.Width());
            float vh = static_cast<float>(d2d_.Height());
            float sw = dragOrigSel_.Width();
            float sh = dragOrigSel_.Height();
            float nl = Clamp(dragOrigSel_.left + dx, 0.0f, std::max(0.0f, vw - sw));
            float nt = Clamp(dragOrigSel_.top + dy, 0.0f, std::max(0.0f, vh - sh));
            selection_ = { nl, nt, nl + sw, nt + sh };
            if (mode_ == CaptureMode::Lasso && !dragOrigLasso_.empty()) {
                float actualDx = nl - dragOrigSel_.left;
                float actualDy = nt - dragOrigSel_.top;
                lassoPoints_.resize(dragOrigLasso_.size());
                for (size_t i = 0; i < dragOrigLasso_.size(); ++i) {
                    lassoPoints_[i] = { dragOrigLasso_[i].x + actualDx, dragOrigLasso_[i].y + actualDy };
                }
            }
            LayoutActionBar();
            Render();
            return 0;
        }

        // Hover buttons
        int hm = -1, ha = -1;
        for (int i = 0; i < static_cast<int>(modeButtons_.size()); ++i) {
            if (!modeButtons_[i].isSeparator && modeButtons_[i].rect.Contains(mx, my)) { hm = i; break; }
        }
        for (int i = 0; i < static_cast<int>(actionButtons_.size()); ++i) {
            if (!actionButtons_[i].isSeparator && actionButtons_[i].rect.Contains(mx, my)) { ha = i; break; }
        }
        bool hoverChanged = (hm != hoveredModeBtn_ || ha != hoveredActionBtn_);
        hoveredModeBtn_ = hm;
        hoveredActionBtn_ = ha;

        if (!hasSelection_) {
            UpdateHoveredWindow(cursorPos_);
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (hoverChanged) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));

        // Check mode bar
        if (modeBarRect_.Contains(mx, my)) {
            for (int i = 0; i < static_cast<int>(modeButtons_.size()); ++i) {
                if (!modeButtons_[i].isSeparator && modeButtons_[i].rect.Contains(mx, my)) {
                    pressedBtn_ = i;
                    pressedIsMode_ = true;
                    Render();
                    return 0;
                }
            }
            return 0;
        }

        // Check action bar & color swatch bar
        if (hasSelection_ && actionBarRect_.Contains(mx, my)) {
            for (int i = 0; i < static_cast<int>(actionButtons_.size()); ++i) {
                if (!actionButtons_[i].isSeparator && actionButtons_[i].enabled && actionButtons_[i].rect.Contains(mx, my)) {
                    pressedBtn_ = i;
                    pressedIsMode_ = false;
                    Render();
                    return 0;
                }
            }
            return 0;
        }
        if (hasSelection_ && styleBarRect_.Contains(mx, my)) {
            for (size_t i = 0; i < colorSwatches_.size(); ++i) {
                if (colorSwatches_[i].Contains(mx, my)) {
                    activeColor_ = paletteColors_[i];
                    Render();
                    return 0;
                }
            }
            return 0;
        }

        // Inline annotations inside selection
        if (hasSelection_ && activeTool_ != AnnotationTool::None && selection_.Normalized().Contains(mx, my)) {
            CommitInlineText();
            if (activeTool_ == AnnotationTool::Text) {
                BeginInlineText({ mx, my });
                Render();
                return 0;
            }
            if (activeTool_ == AnnotationTool::Step) {
                AnnotationItem st{};
                st.type = AnnotationTool::Step;
                st.p0 = { mx, my };
                st.color = activeColor_;
                st.strokeWidth = strokeWidth_;
                st.stepNumber = annotations_.NextStepNumber();
                annotations_.Add(std::move(st));
                LayoutActionBar();
                Render();
                return 0;
            }
            drawingAnno_ = true;
            draftAnno_ = AnnotationItem{};
            draftAnno_.type = activeTool_;
            draftAnno_.p0 = { mx, my };
            draftAnno_.p1 = { mx, my };
            draftAnno_.color = activeColor_;
            draftAnno_.strokeWidth = strokeWidth_;
            if (activeTool_ == AnnotationTool::Pen || activeTool_ == AnnotationTool::Highlighter) {
                draftAnno_.points.push_back({ mx, my });
            }
            SetCapture(hwnd_);
            Render();
            return 0;
        }

        // Freeform lasso draw
        if (mode_ == CaptureMode::Lasso && !hasSelection_) {
            drawingLasso_ = true;
            lassoPoints_.clear();
            lassoPoints_.push_back({ mx, my });
            SetCapture(hwnd_);
            Render();
            return 0;
        }

        // Resize handles or move selection
        if (hasSelection_ && activeTool_ == AnnotationTool::None) {
            if (mode_ != CaptureMode::Lasso) {
                int h = HitTestHandle({ mx, my });
                if (h >= 0) {
                    activeHandle_ = h;
                    dragOrigSel_ = selection_.Normalized();
                    SetCapture(hwnd_);
                    return 0;
                }
            }
            if (selection_.Normalized().Contains(mx, my)) {
                movingSelection_ = true;
                dragStart_ = { mx, my };
                dragOrigSel_ = selection_.Normalized();
                dragOrigLasso_ = lassoPoints_;
                SetCapture(hwnd_);
                return 0;
            }
        }

        // Start a brand-new selection
        CommitInlineText();
        hasSelection_ = false;
        annotations_.Clear();
        activeTool_ = AnnotationTool::None;
        LayoutActionBar();
        if (mode_ == CaptureMode::Lasso) {
            drawingLasso_ = true;
            lassoPoints_.clear();
            lassoPoints_.push_back({ mx, my });
        } else {
            draggingSelection_ = true;
            dragStart_ = { mx, my };
            selection_ = { mx, my, mx, my };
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
            if (pressedIsMode_) {
                if (pressedBtn_ < static_cast<int>(modeButtons_.size()) && modeButtons_[pressedBtn_].rect.Contains(mx, my))
                    cmd = modeButtons_[pressedBtn_].id;
            } else {
                if (pressedBtn_ < static_cast<int>(actionButtons_.size()) && actionButtons_[pressedBtn_].rect.Contains(mx, my))
                    cmd = actionButtons_[pressedBtn_].id;
            }
            pressedBtn_ = -1;
            if (cmd > 0) ExecuteAction(cmd);
            else Render();
            return 0;
        }

        if (drawingLasso_) {
            drawingLasso_ = false;
            ReleaseCapture();
            bool holdCtrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (lassoPoints_.size() >= 3) {
                RectF bb{ lassoPoints_[0].x, lassoPoints_[0].y, lassoPoints_[0].x, lassoPoints_[0].y };
                for (const auto& p : lassoPoints_) {
                    bb.left = std::min(bb.left, p.x);
                    bb.top = std::min(bb.top, p.y);
                    bb.right = std::max(bb.right, p.x);
                    bb.bottom = std::max(bb.bottom, p.y);
                }
                if (bb.Width() >= 8 && bb.Height() >= 8) {
                    selection_ = bb;
                    hasSelection_ = true;
                    if (instantCopyOnRelease_ && !holdCtrl) {
                        ExecuteAction(OV_COPY_OK);
                        return 0;
                    }
                    LayoutActionBar();
                } else {
                    lassoPoints_.clear();
                }
            }
            Render();
            return 0;
        }

        if (drawingAnno_) {
            drawingAnno_ = false;
            ReleaseCapture();
            bool valid = (draftAnno_.type == AnnotationTool::Pen || draftAnno_.type == AnnotationTool::Highlighter)
                ? (draftAnno_.points.size() >= 2)
                : (std::hypot(draftAnno_.p1.x - draftAnno_.p0.x, draftAnno_.p1.y - draftAnno_.p0.y) >= 3.0f);
            if (valid) {
                annotations_.Add(std::move(draftAnno_));
                LayoutActionBar();
            }
            Render();
            return 0;
        }

        if (activeHandle_ >= 0) { activeHandle_ = -1; ReleaseCapture(); LayoutActionBar(); Render(); return 0; }
        if (movingSelection_) { movingSelection_ = false; ReleaseCapture(); LayoutActionBar(); Render(); return 0; }

        if (draggingSelection_) {
            draggingSelection_ = false;
            ReleaseCapture();
            bool holdCtrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            RectF nr = selection_.Normalized();
            if (nr.Width() < 6.0f && nr.Height() < 6.0f && !hoveredWinRect_.Empty()) {
                // Single click snaps to auto-detected window!
                selection_ = hoveredWinRect_;
                hasSelection_ = true;
                if (mode_ == CaptureMode::Ocr) {
                    ExecuteAction(OV_OCR);
                    return 0;
                }
                if (instantCopyOnRelease_ && mode_ != CaptureMode::Record && !holdCtrl) {
                    ExecuteAction(OV_COPY_OK);
                    return 0;
                }
                LayoutActionBar();
            } else if (nr.Width() >= 6.0f && nr.Height() >= 6.0f) {
                selection_ = nr;
                hasSelection_ = true;
                if (mode_ == CaptureMode::Ocr) {
                    ExecuteAction(OV_OCR);
                    return 0;
                }
                if (instantCopyOnRelease_ && mode_ != CaptureMode::Record && !holdCtrl) {
                    ExecuteAction(OV_COPY_OK);
                    return 0;
                }
                LayoutActionBar();
            } else {
                hasSelection_ = false;
                LayoutActionBar();
            }
            Render();
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        if (hasSelection_ && activeTool_ == AnnotationTool::None && selection_.Normalized().Contains(mx, my)) {
            ExecuteAction(mode_ == CaptureMode::Record ? OV_RECORD_SEL : OV_COPY_OK);
            return 0;
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        CancelInlineText();
        if (hasSelection_) {
            hasSelection_ = false;
            annotations_.Clear();
            activeTool_ = AnnotationTool::None;
            lassoPoints_.clear();
            LayoutActionBar();
            UpdateHoveredWindow(cursorPos_);
            Render();
        } else {
            Finish(OverlayResult::Action::Cancelled);
        }
        return 0;
    }

    case WM_APP_COMMIT_TEXT:
        CommitInlineText();
        Render();
        return 0;

    case WM_APP_CANCEL_TEXT:
        CancelInlineText();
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
        draggingSelection_ = false;
        movingSelection_ = false;
        drawingLasso_ = false;
        drawingAnno_ = false;
        activeHandle_ = -1;
        pressedBtn_ = -1;
        return 0;

    case WM_SETTINGCHANGE:
        RefreshThemeCache();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

        if (wp == VK_ESCAPE) {
            if (textEditHwnd_) { CancelInlineText(); Render(); return 0; }
            Finish(OverlayResult::Action::Cancelled);
            return 0;
        }
        if (wp == VK_RETURN && hasSelection_) {
            ExecuteAction(mode_ == CaptureMode::Record ? OV_RECORD_SEL : OV_COPY_OK);
            return 0;
        }
        // Ctrl+C copies selection directly
        if (ctrl && wp == 'C' && hasSelection_) {
            ExecuteAction(OV_COPY_OK);
            return 0;
        }
        // Color picker copy shortcut ('C' or Shift+C)
        if (wp == 'C' && !ctrl) {
            if (desktopPixels_.Valid()) {
                int px = Clamp(static_cast<int>(cursorPos_.x), 0, desktopPixels_.width - 1);
                int py = Clamp(static_cast<int>(cursorPos_.y), 0, desktopPixels_.height - 1);
                const uint8_t* cp = desktopPixels_.Row(py) + px * 4;
                wchar_t cbuf[64]{};
                if (shift) swprintf_s(cbuf, L"rgb(%u, %u, %u)", cp[2], cp[1], cp[0]);
                else swprintf_s(cbuf, L"#%02X%02X%02X", cp[2], cp[1], cp[0]);
                ClipboardUtil::CopyText(cbuf, hwnd_);
                toast_.Show(std::wstring(L"已复制取色: ") + cbuf, 1800);
                SetTimer(hwnd_, kToastTimer, 1900, nullptr);
                Render();
                return 0;
            }
        }
        if (ctrl && wp == 'Z') { ExecuteAction(OV_UNDO); return 0; }
        if (ctrl && wp == 'Y') { ExecuteAction(OV_REDO); return 0; }
        if (ctrl && wp == 'S' && hasSelection_) { ExecuteAction(OV_SAVEAS); return 0; }
        if (wp == 'O' && hasSelection_) { ExecuteAction(OV_OCR); return 0; }
        if (wp == 'T' && hasSelection_) { ExecuteAction(OV_PIN); return 0; }

        // 1px precision arrow nudge (clamped to canvas; moves lasso polygon too!)
        if (hasSelection_ && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN)) {
            float d = (wp == VK_LEFT || wp == VK_UP) ? -1.0f : 1.0f;
            float vw = static_cast<float>(d2d_.Width());
            float vh = static_cast<float>(d2d_.Height());
            if (shift && mode_ != CaptureMode::Lasso) {
                if (wp == VK_LEFT || wp == VK_RIGHT) selection_.right = Clamp(selection_.right + d, selection_.left + 4.0f, vw);
                else selection_.bottom = Clamp(selection_.bottom + d, selection_.top + 4.0f, vh);
            } else {
                RectF s = selection_.Normalized();
                float sw = s.Width(), sh = s.Height();
                float nl = (wp == VK_LEFT || wp == VK_RIGHT) ? Clamp(s.left + d, 0.0f, std::max(0.0f, vw - sw)) : s.left;
                float nt = (wp == VK_UP || wp == VK_DOWN) ? Clamp(s.top + d, 0.0f, std::max(0.0f, vh - sh)) : s.top;
                float actualDx = nl - s.left;
                float actualDy = nt - s.top;
                selection_ = { nl, nt, nl + sw, nt + sh };
                if (mode_ == CaptureMode::Lasso) {
                    for (auto& pt : lassoPoints_) {
                        pt.x += actualDx;
                        pt.y += actualDy;
                    }
                }
            }
            LayoutActionBar();
            Render();
            return 0;
        }
        break;
    }

    case WM_TIMER:
        if (wp == kToastTimer) {
            KillTimer(hwnd_, kToastTimer);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
