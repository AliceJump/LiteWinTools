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
constexpr UINT_PTR kAnimTimer = 202;
constexpr UINT WM_APP_COMMIT_TEXT = WM_APP + 41;
constexpr UINT WM_APP_CANCEL_TEXT = WM_APP + 42;
constexpr UINT WM_APP_OVERLAY_ESC = WM_APP + 43;

HHOOK g_overlayEscHook = nullptr;
HWND  g_overlayEscHwnd = nullptr;
bool  g_swallowOverlayEscUp = false;

LRESULT CALLBACK OverlayEscKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_overlayEscHwnd && IsWindowVisible(g_overlayEscHwnd)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kb && kb->vkCode == VK_ESCAPE) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                if (!g_swallowOverlayEscUp) {
                    g_swallowOverlayEscUp = true;
                    PostMessageW(g_overlayEscHwnd, WM_APP_OVERLAY_ESC, 0, 0);
                }
                return 1;
            }
            if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                if (g_swallowOverlayEscUp) {
                    g_swallowOverlayEscUp = false;
                    return 1;
                }
            }
        }
    }
    return CallNextHookEx(g_overlayEscHook, nCode, wParam, lParam);
}

void ForceOverlayForeground(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HWND fg = GetForegroundWindow();
    if (fg != hwnd) {
        DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD curTid = GetCurrentThreadId();
        bool attached = false;
        if (fgTid != 0 && fgTid != curTid) {
            attached = (AttachThreadInput(fgTid, curTid, TRUE) != FALSE);
        }
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        SetActiveWindow(hwnd);
        SetFocus(hwnd);
        if (attached) {
            AttachThreadInput(fgTid, curTid, FALSE);
        }
        if (GetForegroundWindow() != hwnd) {
            INPUT inputs[2]{};
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].ki.wVk = 0xFC;
            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].ki.wVk = 0xFC;
            inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, inputs, sizeof(INPUT));
            BringWindowToTop(hwnd);
            SetForegroundWindow(hwnd);
            SetActiveWindow(hwnd);
            SetFocus(hwnd);
        }
    } else {
        SetFocus(hwnd);
    }
}

enum OvCmd {
    OV_MODE_RECT = 1,
    OV_MODE_WINDOW,
    OV_MODE_LASSO,
    OV_MODE_OCR,
    OV_MODE_MONITOR,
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
    OV_TOOL_MOSAIC_BRUSH,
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

    g_overlayEscHwnd = ov.hwnd_;
    g_swallowOverlayEscUp = false;
    g_overlayEscHook = SetWindowsHookExW(WH_KEYBOARD_LL, OverlayEscKeyboardProc, hInst, 0);

    MSG msg{};
    while (!ov.done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_overlayEscHook) {
        UnhookWindowsHookEx(g_overlayEscHook);
        g_overlayEscHook = nullptr;
    }
    g_overlayEscHwnd = nullptr;
    g_swallowOverlayEscUp = false;

    ov.CancelInlineText();
    outResult = std::move(ov.result_);
    if (ov.hwnd_ && IsWindow(ov.hwnd_)) {
        DestroyWindow(ov.hwnd_);
    }
    ov.blurredDesktopBrush_.Reset();
    ov.blurredDesktopBitmap_.Reset();
    ov.desktopBitmap_.Reset();
    ov.d2d_.Shutdown();
    ov.desktopPixels_.Clear();
    return outResult.action != OverlayResult::Action::Cancelled;
}

bool OverlayWindow::Init(HINSTANCE hInst, CaptureMode initialMode) {
    hInst_ = hInst;
    const bool startFullscreen = (initialMode == CaptureMode::Fullscreen);
    const bool startMonitor = (initialMode == CaptureMode::CurrentMonitor);
    mode_ = (startFullscreen || startMonitor) ? CaptureMode::Rect : initialMode;
    auto initCfg = SettingsStore::LoadSnip();
    instantCopyOnRelease_ = initCfg.instantCopyOnRelease;
    activeColor_ = ColorF::FromHex(initCfg.lastAnnoColorHex, 1.0f);
    strokeWidth_ = Clamp(initCfg.lastStrokeWidth, 1.0f, 24.0f);
    fontSize_ = Clamp(initCfg.lastFontSize, 10.0f, 72.0f);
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
    ui::CreateBlurredBackdropBrush(d2d_, desktopPixels_, blurredDesktopBitmap_, blurredDesktopBrush_);
    bitmapGen_ = d2d_.DeviceGeneration();

    POINT pt{};
    GetCursorPos(&pt);
    cursorPos_ = { static_cast<float>(pt.x - virtualBounds_.left), static_cast<float>(pt.y - virtualBounds_.top) };
    if (startFullscreen) {
        selection_ = { 0.0f, 0.0f, static_cast<float>(desktopPixels_.width), static_cast<float>(desktopPixels_.height) };
        hasSelection_ = true;
    } else if (startMonitor) {
        selection_ = GetMonitorClientRect(cursorPos_);
        hasSelection_ = true;
    } else {
        UpdateHoveredWindow(cursorPos_);
    }
    LayoutModeBar();
    if (hasSelection_) {
        LayoutActionBar();
    }
    StepAdaptiveAnimations();
    SetTimer(hwnd_, kAnimTimer, 16, nullptr);

    ShowWindow(hwnd_, SW_SHOW);
    ForceOverlayForeground(hwnd_);
    Render();
    return true;
}

void OverlayWindow::EnsureDeviceResources() {
    if (d2d_.IsValid() && bitmapGen_ != d2d_.DeviceGeneration()) {
        desktopBitmap_ = d2d_.CreateBitmapFromPixels(desktopPixels_);
        ui::CreateBlurredBackdropBrush(d2d_, desktopPixels_, blurredDesktopBitmap_, blurredDesktopBrush_);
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
    int count = 10;
    float sepW = 8.0f * dpi;
    float availW = std::max(220.0f * dpi, monRc.Width() - 16.0f * dpi);
    float barW = pad * 2 + count * btnSz + count * gap + sepW;
    if (barW > availW) {
        float sc = std::max(0.68f, (availW - pad * 2 - sepW) / std::max(1.0f, count * (btnSz + gap)));
        btnSz *= sc;
        gap *= sc;
        barW = pad * 2 + count * btnSz + count * gap + sepW;
    }
    float barH = btnSz + pad * 2;
    float bx = Clamp(monRc.left + (monRc.Width() - barW) * 0.5f,
        monRc.left + 8.0f * dpi, std::max(monRc.left + 8.0f * dpi, monRc.right - barW - 8.0f * dpi));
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
    add(OV_MODE_MONITOR, IconId::MonitorScreen, L"捕获当前显示器 (空格键 / 双击桌面 / 按住Ctrl点击可停留标注)", false);
    add(OV_MODE_FULLSCREEN, IconId::Fullscreen, L"捕获全屏 (右键此按钮可仅捕当前屏；按住Ctrl可停留标注)", false);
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
            { OV_TOOL_PEN, IconId::PenTool, L"画笔 (滚轮调粗细)", activeTool_ == AnnotationTool::Pen, true, false, false, false },
            { OV_TOOL_HIGHLIGHT, IconId::HighlighterTool, L"荧光笔 (滚轮调粗细)", activeTool_ == AnnotationTool::Highlighter, true, false, false, false },
            { OV_TOOL_MOSAIC, IconId::MosaicTool, L"矩形马赛克", activeTool_ == AnnotationTool::Mosaic, true, false, false, false },
            { OV_TOOL_MOSAIC_BRUSH, IconId::MosaicBrush, L"涂抹打码画笔 (滚轮调粗细)", activeTool_ == AnnotationTool::MosaicBrush, true, false, false, false },
            { OV_TOOL_BLUR, IconId::BlurTool, L"高斯模糊", activeTool_ == AnnotationTool::Blur, true, false, false, false },
            { OV_TOOL_REDACT, IconId::RedactBlack, L"涂黑脱敏", activeTool_ == AnnotationTool::Redact, true, false, false, false },
            { OV_TOOL_TEXT, IconId::TextTool, L"文字 (滚轮调字号)", activeTool_ == AnnotationTool::Text, true, false, false, false },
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

    float sepW = 8.0f * dpi;
    float availW = std::max(220.0f * dpi, monRc.Width() - 16.0f * dpi);

    float singleW = pad * 2;
    for (const auto& s : specs) singleW += (s.sep ? sepW : btnSz) + gap;
    singleW -= gap;

    // Automatically wrap into a balanced 2-row card on portrait / narrow / high-DPI monitors
    bool twoRow = (mode_ != CaptureMode::Record) && (singleW > availW) && (specs.size() > 14);
    size_t splitIdx = 0;
    if (twoRow) {
        for (size_t i = 0; i < specs.size(); ++i) {
            if (specs[i].sep) { splitIdx = i; break; }
        }
        if (splitIdx == 0 || splitIdx + 1 >= specs.size()) twoRow = false;
    }

    float totalW = singleW;
    float barH = btnSz + pad * 2;
    float rowGap = 4.0f * dpi;

    if (twoRow) {
        auto calcSpan = [&](size_t a, size_t b) {
            float w = 0.0f;
            for (size_t i = a; i < b; ++i) {
                w += (specs[i].sep ? sepW : btnSz) + gap;
            }
            return (b > a) ? (w - gap) : 0.0f;
        };
        float r0W = calcSpan(0, splitIdx);
        float r1W = calcSpan(splitIdx + 1, specs.size());
        float maxRowW = std::max(r0W, r1W);
        if (pad * 2 + maxRowW > availW) {
            float sc = std::max(0.72f, (availW - pad * 2) / std::max(1.0f, maxRowW));
            btnSz *= sc;
            gap *= sc;
            sepW *= sc;
            r0W = calcSpan(0, splitIdx);
            r1W = calcSpan(splitIdx + 1, specs.size());
            maxRowW = std::max(r0W, r1W);
        }
        totalW = pad * 2 + maxRowW;
        barH = pad * 2 + btnSz * 2.0f + rowGap;
    }

    float bx = Clamp(sel.right - totalW, monRc.left + 8.0f * dpi, std::max(monRc.left + 8.0f * dpi, monRc.right - totalW - 8.0f * dpi));
    float by = sel.bottom + 8.0f * dpi;
    if (by + barH + 44.0f * dpi > monRc.bottom) {
        by = sel.top - barH - 8.0f * dpi;
        if (by < monRc.top + 8.0f * dpi) by = sel.bottom - barH - 8.0f * dpi;
    }
    by = Clamp(by, monRc.top + 8.0f * dpi, std::max(monRc.top + 8.0f * dpi, monRc.bottom - barH - 8.0f * dpi));
    actionBarRect_ = { bx, by, bx + totalW, by + barH };

    if (!twoRow) {
        float x = bx + pad;
        float y = by + pad;
        for (const auto& s : specs) {
            float w = s.sep ? sepW : btnSz;
            actionButtons_.push_back({ s.id, s.ic, L"", s.tip, { x, y, x + w, y + btnSz }, s.active, s.enabled, s.sep, s.danger, s.accent });
            x += w + gap;
        }
    } else {
        // Row 0: annotation tools
        float x0 = bx + pad;
        float y0 = by + pad;
        for (size_t i = 0; i < splitIdx; ++i) {
            const auto& s = specs[i];
            float w = s.sep ? sepW : btnSz;
            actionButtons_.push_back({ s.id, s.ic, L"", s.tip, { x0, y0, x0 + w, y0 + btnSz }, s.active, s.enabled, s.sep, s.danger, s.accent });
            x0 += w + gap;
        }
        // Row 1: Undo/Redo anchored left, output & confirm actions anchored flush-right
        float y1 = y0 + btnSz + rowGap;
        size_t secondSep = splitIdx + 1;
        while (secondSep < specs.size() && !specs[secondSep].sep) ++secondSep;

        float xLeft = bx + pad;
        for (size_t i = splitIdx + 1; i < secondSep && i < specs.size(); ++i) {
            const auto& s = specs[i];
            float w = s.sep ? sepW : btnSz;
            actionButtons_.push_back({ s.id, s.ic, L"", s.tip, { xLeft, y1, xLeft + w, y1 + btnSz }, s.active, s.enabled, s.sep, s.danger, s.accent });
            xLeft += w + gap;
        }

        size_t rightStart = (secondSep < specs.size()) ? secondSep : (splitIdx + 1);
        float rightSpan = 0.0f;
        for (size_t i = rightStart; i < specs.size(); ++i) {
            rightSpan += (specs[i].sep ? sepW : btnSz) + gap;
        }
        if (specs.size() > rightStart) rightSpan -= gap;
        float xRight = std::max(xLeft, bx + totalW - pad - rightSpan);
        for (size_t i = rightStart; i < specs.size(); ++i) {
            const auto& s = specs[i];
            float w = s.sep ? sepW : btnSz;
            actionButtons_.push_back({ s.id, s.ic, L"", s.tip, { xRight, y1, xRight + w, y1 + btnSz }, s.active, s.enabled, s.sep, s.danger, s.accent });
            xRight += w + gap;
        }
    }

    // Color swatch + live size readout sub-bar when any drawing tool is active
    if (activeTool_ != AnnotationTool::None && activeTool_ != AnnotationTool::Redact) {
        bool hasColors = (activeTool_ != AnnotationTool::Mosaic &&
                          activeTool_ != AnnotationTool::MosaicBrush &&
                          activeTool_ != AnnotationTool::Blur);
        float swSz = 24.0f * dpi;
        float labelW = 92.0f * dpi;
        float swW = pad * 2 + (hasColors ? static_cast<float>(paletteColors_.size()) * (swSz + 4.0f * dpi) : 0.0f) + labelW;
        float swH = swSz + pad * 2;
        float sbx = Clamp(bx, monRc.left + 8.0f * dpi, std::max(monRc.left + 8.0f * dpi, monRc.right - swW - 8.0f * dpi));
        float sy = (by + barH + swH + 6.0f * dpi <= monRc.bottom) ? (by + barH + 6.0f * dpi) : (by - swH - 6.0f * dpi);
        sy = Clamp(sy, monRc.top + 8.0f * dpi, std::max(monRc.top + 8.0f * dpi, monRc.bottom - swH - 8.0f * dpi));
        styleBarRect_ = { sbx, sy, sbx + swW, sy + swH };
        if (hasColors) {
            float cx = sbx + pad;
            for (size_t i = 0; i < paletteColors_.size(); ++i) {
                colorSwatches_.push_back({ cx, sy + pad, cx + swSz, sy + pad + swSz });
                cx += swSz + 4.0f * dpi;
            }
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

void OverlayWindow::DrawSelectionHandles(const AdaptiveSurfaceTokens& tok, float dpi) {
    auto* dc = d2d_.DC();
    RectF s = selection_.Normalized();
    float vw = static_cast<float>(d2d_.Width());
    float vh = static_cast<float>(d2d_.Height());
    float mx = (s.left + s.right) * 0.5f;
    float my = (s.top + s.bottom) * 0.5f;
    PointF handles[8] = {
        { s.left, s.top }, { mx, s.top }, { s.right, s.top },
        { s.right, my }, { s.right, s.bottom }, { mx, s.bottom },
        { s.left, s.bottom }, { s.left, my }
    };
    float r = 4.4f * dpi;
    float pad = r + 1.2f * dpi;
    for (const auto& h : handles) {
        PointF ch{
            Clamp(h.x, pad, std::max(pad, vw - pad)),
            Clamp(h.y, pad, std::max(pad, vh - pad))
        };
        dc->FillEllipse(D2D1::Ellipse(ToD2D(ch), r, r), d2d_.SolidBrush(tok.fillApprox));
        dc->DrawEllipse(D2D1::Ellipse(ToD2D(ch), r, r), d2d_.SolidBrush(tok.pal.accent), 1.85f);
    }
}

void OverlayWindow::DrawDimensionBadge(const RectF& targetRect, const AdaptiveSurfaceTokens& tok, float dpi) {
    if (targetRect.Width() < 4.0f || targetRect.Height() < 4.0f) return;
    wchar_t dimBuf[64]{};
    swprintf_s(dimBuf, L"%d × %d px",
        static_cast<int>(std::lround(targetRect.Width())),
        static_cast<int>(std::lround(targetRect.Height())));
    float fontSz = 11.5f * dpi;
    PointF tsz = d2d_.MeasureText(dimBuf, fontSz, DWRITE_FONT_WEIGHT_SEMI_BOLD, 320.0f * dpi);
    float bW = std::ceil(tsz.x) + 28.0f * dpi;
    float bH = 25.0f * dpi;

    RectF monRc = GetMonitorClientRect({ (targetRect.left + targetRect.right) * 0.5f, targetRect.top });
    float margin = 8.0f * dpi;
    float bx = Clamp(targetRect.left, monRc.left + margin, std::max(monRc.left + margin, monRc.right - bW - margin));
    float by = targetRect.top - bH - 7.0f * dpi;
    if (by < monRc.top + margin ||
        (by < modeBarRect_.bottom + 6.0f * dpi && bx + bW > modeBarRect_.left - 4.0f * dpi && bx < modeBarRect_.right + 4.0f * dpi)) {
        by = targetRect.top + 8.0f * dpi;
    }
    by = Clamp(by, monRc.top + margin, std::max(monRc.top + margin, monRc.bottom - bH - margin));

    RectF badge{ bx, by, bx + bW, by + bH };
    auto localBg = ui::SampleAdaptiveRect(desktopPixels_, badge);
    auto badgeTok = ui::BuildSmokedAdaptiveTokens(localBg, adpSel_.cur);
    badgeTok.pal.accent = tok.pal.accent;
    badgeTok.tail = tok.tail;

    ui::DrawAdaptiveCard(d2d_, badge, 6.5f * dpi, badgeTok, blurredDesktopBrush_.Get(), nullptr, dpi);
    float dotR = 3.5f * dpi;
    d2d_.DC()->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(bx + 11.0f * dpi, by + bH * 0.5f), dotR, dotR),
        d2d_.SolidBrush(tok.pal.accent));
    d2d_.DrawTextSimple(dimBuf, { bx + 19.5f * dpi, by, badge.right - 6.0f * dpi, badge.bottom },
        fontSz, badgeTok.pal.textPrimary, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void OverlayWindow::DrawMagnifier(const AdaptiveSurfaceTokens& tok, float dpi) {
    if (!desktopPixels_.Valid()) return;
    int px = Clamp(static_cast<int>(cursorPos_.x), 0, desktopPixels_.width - 1);
    int py = Clamp(static_cast<int>(cursorPos_.y), 0, desktopPixels_.height - 1);

    float pad = 5.0f * dpi;
    float cell = 11.0f * dpi;
    int gridN = 11; // 11x11 pixels around cursor
    float gridSz = cell * gridN;
    float infoH = 44.0f * dpi;
    float boxW = gridSz + pad * 2.0f;
    float boxH = pad + gridSz + infoH;

    RectF monRc = GetMonitorClientRect(cursorPos_);
    float bx = cursorPos_.x + 22.0f * dpi;
    float by = cursorPos_.y + 22.0f * dpi;
    if (bx + boxW > monRc.right - 8.0f * dpi) bx = cursorPos_.x - boxW - 22.0f * dpi;
    if (by + boxH > monRc.bottom - 8.0f * dpi) by = cursorPos_.y - boxH - 22.0f * dpi;
    bx = Clamp(bx, monRc.left + 8.0f * dpi, std::max(monRc.left + 8.0f * dpi, monRc.right - boxW - 8.0f * dpi));
    by = Clamp(by, monRc.top + 8.0f * dpi, std::max(monRc.top + 8.0f * dpi, monRc.bottom - boxH - 8.0f * dpi));

    RectF card{ bx, by, bx + boxW, by + boxH };
    auto localBg = ui::SampleAdaptiveRect(desktopPixels_, card);
    auto loupeTok = ui::BuildSmokedAdaptiveTokens(localBg, adpSel_.cur);
    loupeTok.pal.accent = tok.pal.accent;
    loupeTok.tail = tok.tail;

    ui::DrawAdaptiveCard(d2d_, card, 9.0f * dpi, loupeTok, blurredDesktopBrush_.Get(), nullptr, dpi);

    auto* dc = d2d_.DC();
    float gx0 = bx + pad;
    float gy0 = by + pad;
    int half = gridN / 2;
    for (int gy = 0; gy < gridN; ++gy) {
        for (int gx = 0; gx < gridN; ++gx) {
            int sx = Clamp(px + gx - half, 0, desktopPixels_.width - 1);
            int sy = Clamp(py + gy - half, 0, desktopPixels_.height - 1);
            const uint8_t* p = desktopPixels_.Row(sy) + sx * 4;
            ColorF c = ColorF::FromRGBA(p[2], p[1], p[0], 255);
            RectF cr{ gx0 + gx * cell, gy0 + gy * cell, gx0 + (gx + 1) * cell, gy0 + (gy + 1) * cell };
            dc->FillRectangle(ToD2D(cr), d2d_.SolidBrush(c));
        }
    }

    auto* gridBrush = d2d_.SolidBrush(ColorF{ 1, 1, 1, 0.14f });
    for (int i = 1; i < gridN; ++i) {
        dc->DrawLine(D2D1::Point2F(gx0 + i * cell, gy0), D2D1::Point2F(gx0 + i * cell, gy0 + gridSz), gridBrush, 0.7f);
        dc->DrawLine(D2D1::Point2F(gx0, gy0 + i * cell), D2D1::Point2F(gx0 + gridSz, gy0 + i * cell), gridBrush, 0.7f);
    }
    RectF gridOuter{ gx0, gy0, gx0 + gridSz, gy0 + gridSz };
    dc->DrawRectangle(ToD2D(gridOuter), d2d_.SolidBrush(loupeTok.pal.borderStrong), 1.0f);

    RectF centerCell{ gx0 + half * cell, gy0 + half * cell, gx0 + (half + 1) * cell, gy0 + (half + 1) * cell };
    float mcx = (centerCell.left + centerCell.right) * 0.5f;
    float mcy = (centerCell.top + centerCell.bottom) * 0.5f;
    auto* crossBr = d2d_.SolidBrush(loupeTok.pal.accent.WithAlpha(0.55f));
    dc->DrawLine(D2D1::Point2F(gx0, mcy), D2D1::Point2F(centerCell.left, mcy), crossBr, 1.1f);
    dc->DrawLine(D2D1::Point2F(centerCell.right, mcy), D2D1::Point2F(gx0 + gridSz, mcy), crossBr, 1.1f);
    dc->DrawLine(D2D1::Point2F(mcx, gy0), D2D1::Point2F(mcx, centerCell.top), crossBr, 1.1f);
    dc->DrawLine(D2D1::Point2F(mcx, centerCell.bottom), D2D1::Point2F(mcx, gy0 + gridSz), crossBr, 1.1f);
    dc->DrawRectangle(ToD2D(centerCell), d2d_.SolidBrush(loupeTok.pal.accent), 2.0f);

    const uint8_t* cp = desktopPixels_.Row(py) + px * 4;
    uint8_t r = cp[2], g = cp[1], b = cp[0];
    wchar_t line1[64]{}, line2[64]{};
    swprintf_s(line1, L"#%02X%02X%02X  (%d, %d)", r, g, b, px + virtualBounds_.left, py + virtualBounds_.top);
    swprintf_s(line2, L"RGB(%u,%u,%u)  [C 复制]", r, g, b);

    float infoTop = gy0 + gridSz;
    RectF swatch{ bx + 8.0f * dpi, infoTop + 10.0f * dpi, bx + 26.0f * dpi, infoTop + 28.0f * dpi };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(swatch), 4.0f, 4.0f), d2d_.SolidBrush(ColorF::FromRGBA(r, g, b, 255)));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(swatch), 4.0f, 4.0f), d2d_.SolidBrush(loupeTok.pal.borderStrong), 1.0f);

    d2d_.DrawTextSimple(line1, { swatch.right + 6.0f * dpi, infoTop + 4.0f * dpi, card.right - 4.0f, infoTop + 23.0f * dpi },
        10.8f * dpi, loupeTok.pal.textPrimary, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    d2d_.DrawTextSimple(line2, { swatch.right + 6.0f * dpi, infoTop + 22.0f * dpi, card.right - 4.0f, card.bottom - 2.0f },
        9.8f * dpi, loupeTok.pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL);
}

void OverlayWindow::StepAdaptiveAnimations() {
    ULONGLONG now = GetTickCount64();
    float dt = (lastAnimTick_ != 0 && now > lastAnimTick_)
        ? Clamp(static_cast<float>(now - lastAnimTick_) / 1000.0f, 0.001f, 0.08f)
        : 0.016f;
    lastAnimTick_ = now;

    marqueePhase_ = std::fmod(marqueePhase_ + dt * 0.22f, 1.0f);
    if (shockAge_ < 1.0f) shockAge_ += dt;

    RectF selRoi{};
    if (mode_ == CaptureMode::Lasso && lassoPoints_.size() >= 3) {
        selRoi = { lassoPoints_[0].x, lassoPoints_[0].y, lassoPoints_[0].x, lassoPoints_[0].y };
        for (const auto& p : lassoPoints_) {
            selRoi.left = std::min(selRoi.left, p.x);
            selRoi.top = std::min(selRoi.top, p.y);
            selRoi.right = std::max(selRoi.right, p.x);
            selRoi.bottom = std::max(selRoi.bottom, p.y);
        }
    } else if (hasSelection_ && !selection_.Normalized().Empty()) {
        selRoi = selection_.Normalized();
    } else if (!hoveredWinRect_.Empty()) {
        selRoi = hoveredWinRect_;
    } else {
        selRoi = GetMonitorClientRect(cursorPos_);
    }

    bool mSel = adpSel_.Step(ui::SampleAdaptiveRect(desktopPixels_, selRoi), dt);
    bool mTop = adpModeBar_.Step(ui::SampleAdaptiveRect(desktopPixels_, modeBarRect_), dt);
    bool mBot = false;
    bool mSty = false;
    if (hasSelection_ && !actionBarRect_.Empty()) {
        mBot = adpActionBar_.Step(ui::SampleAdaptiveRect(desktopPixels_, actionBarRect_), dt);
    } else {
        adpActionBar_.Reset();
    }
    if (hasSelection_ && !styleBarRect_.Empty()) {
        mSty = adpStyleBar_.Step(ui::SampleAdaptiveRect(desktopPixels_, styleBarRect_), dt);
    } else {
        adpStyleBar_.Reset();
    }

    float dpi = GetMonitorDpi(cursorPos_);
    if (hoveredModeBtn_ >= 0 && hoveredModeBtn_ < static_cast<int>(modeButtons_.size()) &&
        !modeButtons_[hoveredModeBtn_].isSeparator && modeButtons_[hoveredModeBtn_].enabled) {
        modePill_.SetTarget(modeButtons_[hoveredModeBtn_].rect, 6.5f * dpi, 1.0f);
    } else {
        modePill_.SetTarget({ modePill_.tx, modePill_.ty, modePill_.tx + modePill_.tw, modePill_.ty + modePill_.th }, 6.5f * dpi, 0.0f);
    }
    bool pTop = modePill_.Step(dt);

    if (hasSelection_ && hoveredActionBtn_ >= 0 && hoveredActionBtn_ < static_cast<int>(actionButtons_.size()) &&
        !actionButtons_[hoveredActionBtn_].isSeparator && actionButtons_[hoveredActionBtn_].enabled) {
        actionPill_.SetTarget(actionButtons_[hoveredActionBtn_].rect, 6.5f * dpi, 1.0f);
    } else {
        actionPill_.SetTarget({ actionPill_.tx, actionPill_.ty, actionPill_.tx + actionPill_.tw, actionPill_.ty + actionPill_.th }, 6.5f * dpi, 0.0f);
    }
    bool pBot = actionPill_.Step(dt);

    animMoving_ = mSel || mTop || mBot || mSty || pTop || pBot || (shockAge_ < 0.40f);
}

void OverlayWindow::Render() {
    EnsureDeviceResources();
    StepAdaptiveAnimations();
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    float vw = static_cast<float>(d2d_.Width());
    float vh = static_cast<float>(d2d_.Height());
    float dpi = GetMonitorDpi(cursorPos_);

    AdaptiveSurfaceTokens selTok = ui::BuildSmokedAdaptiveTokens(adpSel_.cur, adpSel_.cur);
    AdaptiveSurfaceTokens topTok = ui::BuildSmokedAdaptiveTokens(adpModeBar_.cur, adpModeBar_.cur);
    AdaptiveSurfaceTokens botTok = ui::BuildSmokedAdaptiveTokens(
        adpActionBar_.initialized ? adpActionBar_.cur : adpSel_.cur, adpSel_.cur);
    AdaptiveSurfaceTokens styleTok = ui::BuildSmokedAdaptiveTokens(
        adpStyleBar_.initialized ? adpStyleBar_.cur : adpSel_.cur, adpSel_.cur);

    // 1. Frozen desktop background
    if (desktopBitmap_) {
        dc->DrawBitmap(desktopBitmap_.Get(), D2D1::RectF(0, 0, vw, vh), 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    }

    // 2. Dim mask & live cutout preview
    auto* dimBrush = d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.46f });
    if (mode_ == CaptureMode::Lasso) {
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

            RectF lbb{ lassoPoints_[0].x, lassoPoints_[0].y, lassoPoints_[0].x, lassoPoints_[0].y };
            for (const auto& p : lassoPoints_) {
                lbb.left = std::min(lbb.left, p.x);
                lbb.top = std::min(lbb.top, p.y);
                lbb.right = std::max(lbb.right, p.x);
                lbb.bottom = std::max(lbb.bottom, p.y);
            }
            if (lbb.Width() >= 6.0f && lbb.Height() >= 6.0f) {
                DrawDimensionBadge(lbb, selTok, dpi);
            }
        }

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
                dc->DrawGeometry(pg.Get(), d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.42f }), 2.3f, solidStyle);
                dc->DrawGeometry(pg.Get(), d2d_.SolidBrush(selTok.pal.accent), 1.45f, solidStyle);
            }

            if (drawingLasso_) {
                auto* dashStyle = d2d_.LassoDashedStroke();
                dc->DrawLine(ToD2D(lassoPoints_.back()), ToD2D(lassoPoints_[0]),
                    d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.72f)), 1.15f, dashStyle);
                float r = 2.8f * dpi;
                dc->FillEllipse(D2D1::Ellipse(ToD2D(lassoPoints_[0]), r, r), d2d_.SolidBrush(selTok.fillApprox));
                dc->DrawEllipse(D2D1::Ellipse(ToD2D(lassoPoints_[0]), r, r), d2d_.SolidBrush(selTok.pal.accent), 1.3f);
            }
        }
    } else {
        RectF activeRect = hasSelection_ ? selection_.Normalized() : hoveredWinRect_;
        if (!activeRect.Empty()) {
            dc->FillRectangle(D2D1::RectF(0, 0, vw, activeRect.top), dimBrush);
            dc->FillRectangle(D2D1::RectF(0, activeRect.bottom, vw, vh), dimBrush);
            dc->FillRectangle(D2D1::RectF(0, activeRect.top, activeRect.left, activeRect.bottom), dimBrush);
            dc->FillRectangle(D2D1::RectF(activeRect.right, activeRect.top, vw, activeRect.bottom), dimBrush);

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

            ColorF frameCol = (mode_ == CaptureMode::Record)
                ? selTok.pal.danger
                : selTok.pal.accent.WithAlpha(hasSelection_ ? 0.80f : 0.92f);
            dc->DrawRectangle(ToD2D(activeRect), d2d_.SolidBrush(frameCol), hasSelection_ ? 1.55f : 2.2f);

            // Restrained Chameleon marquee along locked selection frame (kept off toolbars)
            if (hasSelection_ && mode_ != CaptureMode::Record) {
                ui::DrawPerimeterComet(d2d_, activeRect, 2.0f * dpi, marqueePhase_, 0.17f,
                    selTok.pal.accent, selTok.tail, 1.95f * dpi, 0.88f);
                ui::DrawPerimeterComet(d2d_, activeRect, 2.0f * dpi, marqueePhase_ + 0.5f, 0.15f,
                    selTok.tail, selTok.pal.accent, 1.75f * dpi, 0.72f);
            }

            DrawDimensionBadge(activeRect, selTok, dpi);

            if (hasSelection_ && activeTool_ == AnnotationTool::None) {
                DrawSelectionHandles(selTok, dpi);
            }
        } else {
            dc->FillRectangle(D2D1::RectF(0, 0, vw, vh), dimBrush);
        }
    }

    // 3. Top floating capture mode capsule (frosted adaptive glass + proximity reveal + SpringPill)
    ui::DrawAdaptiveCard(d2d_, modeBarRect_, 9.5f * dpi, topTok, blurredDesktopBrush_.Get(), &cursorPos_, dpi);
    if (!hasSelection_ && shockAge_ < 0.38f) {
        float p = shockAge_ / 0.38f;
        float ep = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
        float a = 0.94f * (1.0f - p);
        ui::DrawPerimeterComet(d2d_, modeBarRect_, 9.5f * dpi, 0.78f + ep * 0.52f, 0.22f * (1.0f - p * 0.4f),
            ColorF::FromRGBA(255, 255, 255), topTok.pal.accent, 2.3f * dpi, a);
        ui::DrawPerimeterComet(d2d_, modeBarRect_, 9.5f * dpi, 0.78f - ep * 0.52f, -0.22f * (1.0f - p * 0.4f),
            ColorF::FromRGBA(255, 255, 255), topTok.pal.accent, 2.3f * dpi, a);
    }
    ui::DrawSpringPill(d2d_, modePill_, topTok.pal);
    for (int i = 0; i < static_cast<int>(modeButtons_.size()); ++i) {
        ui::DrawButton(d2d_, modeButtons_[i], topTok.pal, dpi, i == hoveredModeBtn_, pressedIsMode_ && i == pressedBtn_, true);
    }

    // 4. Selection floating action & annotation bar
    if (hasSelection_ && !actionBarRect_.Empty()) {
        ui::DrawAdaptiveCard(d2d_, actionBarRect_, 9.5f * dpi, botTok, blurredDesktopBrush_.Get(), &cursorPos_, dpi);
        if (shockAge_ < 0.38f) {
            float p = shockAge_ / 0.38f;
            float ep = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
            float a = 0.95f * (1.0f - p);
            ui::DrawPerimeterComet(d2d_, actionBarRect_, 9.5f * dpi, 0.78f + ep * 0.52f, 0.22f * (1.0f - p * 0.4f),
                ColorF::FromRGBA(255, 255, 255), botTok.pal.accent, 2.35f * dpi, a);
            ui::DrawPerimeterComet(d2d_, actionBarRect_, 9.5f * dpi, 0.78f - ep * 0.52f, -0.22f * (1.0f - p * 0.4f),
                ColorF::FromRGBA(255, 255, 255), botTok.pal.accent, 2.35f * dpi, a);
        }
        ui::DrawSpringPill(d2d_, actionPill_, botTok.pal);
        for (int i = 0; i < static_cast<int>(actionButtons_.size()); ++i) {
            ui::DrawButton(d2d_, actionButtons_[i], botTok.pal, dpi, i == hoveredActionBtn_, !pressedIsMode_ && i == pressedBtn_, true);
        }
        if (!styleBarRect_.Empty()) {
            ui::DrawAdaptiveCard(d2d_, styleBarRect_, 8.5f * dpi, styleTok, blurredDesktopBrush_.Get(), &cursorPos_, dpi);
            for (size_t i = 0; i < colorSwatches_.size(); ++i) {
                bool sel = std::fabs(paletteColors_[i].r - activeColor_.r) < 0.02f &&
                           std::fabs(paletteColors_[i].g - activeColor_.g) < 0.02f &&
                           std::fabs(paletteColors_[i].b - activeColor_.b) < 0.02f;
                ui::DrawColorSwatch(d2d_, colorSwatches_[i], paletteColors_[i], sel, styleTok.pal, dpi);
            }
            float lx = colorSwatches_.empty() ? (styleBarRect_.left + 10.0f * dpi) : (colorSwatches_.back().right + 10.0f * dpi);
            float cy = (styleBarRect_.top + styleBarRect_.bottom) * 0.5f;
            float trackW = 42.0f * dpi;
            float ratio = (activeTool_ == AnnotationTool::Text)
                ? Clamp((fontSize_ - 10.0f) / 62.0f, 0.08f, 1.0f)
                : Clamp((strokeWidth_ - 1.0f) / 23.0f, 0.08f, 1.0f);
            RectF trk{ lx, cy - 2.0f * dpi, lx + trackW, cy + 2.0f * dpi };
            RectF trkFill{ lx, cy - 2.0f * dpi, lx + trackW * ratio, cy + 2.0f * dpi };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(trk), 2.0f * dpi, 2.0f * dpi),
                d2d_.SolidBrush(styleTok.pal.textPrimary.WithAlpha(0.16f)));
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(trkFill), 2.0f * dpi, 2.0f * dpi),
                d2d_.SolidBrush(styleTok.pal.accent));

            wchar_t szBuf[32]{};
            swprintf_s(szBuf, L"%.0fpx", (activeTool_ == AnnotationTool::Text) ? fontSize_ : strokeWidth_);
            d2d_.DrawTextSimple(szBuf, { trk.right + 4.0f * dpi, styleBarRect_.top, styleBarRect_.right - 8.0f * dpi, styleBarRect_.bottom },
                11.0f * dpi, styleTok.pal.textSecondary, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        }
    }

    // Live cursor brush/font radius preview inside selection
    if (hasSelection_ && activeTool_ != AnnotationTool::None && !textEditHwnd_ &&
        selection_.Normalized().Contains(cursorPos_.x, cursorPos_.y) &&
        !actionBarRect_.Contains(cursorPos_.x, cursorPos_.y) &&
        !styleBarRect_.Contains(cursorPos_.x, cursorPos_.y)) {
        float rad = std::max(2.0f, strokeWidth_ * 0.5f);
        if (activeTool_ == AnnotationTool::MosaicBrush) rad = std::max(10.0f, strokeWidth_ * 3.2f);
        else if (activeTool_ == AnnotationTool::Highlighter) rad = std::max(7.0f, strokeWidth_ * 2.25f);
        else if (activeTool_ == AnnotationTool::Text) rad = fontSize_ * 0.5f;
        else if (activeTool_ == AnnotationTool::Step) rad = std::max(14.0f, strokeWidth_ * 4.5f);
        dc->DrawEllipse(D2D1::Ellipse(ToD2D(cursorPos_), rad + 1.0f, rad + 1.0f),
            d2d_.SolidBrush(ColorF{ 0, 0, 0, 0.55f }), 1.2f);
        dc->DrawEllipse(D2D1::Ellipse(ToD2D(cursorPos_), rad, rad),
            d2d_.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.88f)), 1.2f);
    }

    // 5. Pixel magnifier + color picker while selecting or before lock (hidden while tracing lasso)
    if ((!hasSelection_ || draggingSelection_ || activeHandle_ >= 0) && !drawingLasso_ && !modeBarRect_.Contains(cursorPos_.x, cursorPos_.y)) {
        DrawMagnifier(selTok, dpi);
    }

    // 6. Adaptive frosted Tooltip & Toast
    RectF monRc = GetMonitorClientRect(cursorPos_);
    if (hoveredModeBtn_ >= 0 && hoveredModeBtn_ < static_cast<int>(modeButtons_.size()) && !modeButtons_[hoveredModeBtn_].tooltip.empty()) {
        const auto& b = modeButtons_[hoveredModeBtn_];
        ui::DrawAdaptiveTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom },
            monRc, topTok, dpi, &modeBarRect_, blurredDesktopBrush_.Get());
    } else if (hoveredActionBtn_ >= 0 && hoveredActionBtn_ < static_cast<int>(actionButtons_.size()) && !actionButtons_[hoveredActionBtn_].tooltip.empty()) {
        const auto& b = actionButtons_[hoveredActionBtn_];
        ui::DrawAdaptiveTooltip(d2d_, b.tooltip, { (b.rect.left + b.rect.right) * 0.5f, b.rect.bottom },
            monRc, botTok, dpi, &actionBarRect_, blurredDesktopBrush_.Get());
    }

    if (toast_.Active()) {
        ui::DrawToast(d2d_, toast_, monRc, hasSelection_ ? botTok.pal : topTok.pal, dpi, blurredDesktopBrush_.Get());
    }

    if (!d2d_.EndDraw(true)) {
        blurredDesktopBrush_.Reset();
        blurredDesktopBitmap_.Reset();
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
    float fontSize = Clamp(fontSize_, 10.0f, 72.0f);
    textEditFont_ = CreateFontW(-static_cast<int>(std::lround(fontSize)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    float lum = 0.299f * activeColor_.r + 0.587f * activeColor_.g + 0.114f * activeColor_.b;
    textEditBg_ = CreateSolidBrush(lum > 0.45f ? RGB(24, 26, 32) : RGB(250, 250, 252));

    int ex = static_cast<int>(std::lround(pos.x)) - 4;
    int ey = static_cast<int>(std::lround(pos.y)) - 3;
    int ew = std::max(240, static_cast<int>(std::lround(fontSize * 11.0f)));
    int eh = std::max(30, static_cast<int>(std::lround(fontSize * 1.75f)));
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
        it.fontSize = Clamp(fontSize_, 10.0f, 72.0f);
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

void OverlayWindow::PersistStyleSettings() {
    auto s = SettingsStore::LoadSnip();
    s.lastAnnoColorHex = activeColor_.ToHexRGB();
    s.lastStrokeWidth = strokeWidth_;
    s.lastFontSize = fontSize_;
    SettingsStore::SaveSnip(s);
}

void OverlayWindow::AdjustActiveToolSize(int steps) {
    if (steps == 0 || activeTool_ == AnnotationTool::None) return;
    if (activeTool_ == AnnotationTool::Text) {
        fontSize_ = Clamp(fontSize_ + steps * 2.0f, 10.0f, 72.0f);
        toast_.Show(L"文字字号 " + std::to_wstring(static_cast<int>(std::lround(fontSize_))) + L" px", 900);
    } else {
        strokeWidth_ = Clamp(strokeWidth_ + steps * 1.0f, 1.0f, 24.0f);
        toast_.Show(L"笔触粗细 " + std::to_wstring(static_cast<int>(std::lround(strokeWidth_))) + L" px", 900);
    }
    PersistStyleSettings();
    shockAge_ = 0.0f;
    SetTimer(hwnd_, kToastTimer, 1000, nullptr);
    Render();
}

void OverlayWindow::Finish(OverlayResult::Action act) {
    if (hwnd_ && GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    result_.action = act;
    done_ = true;
    ShowWindow(hwnd_, SW_HIDE);
    if (hwnd_) {
        KillTimer(hwnd_, kAnimTimer);
        KillTimer(hwnd_, kToastTimer);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
    }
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
    case OV_MODE_MONITOR: {
        mode_ = CaptureMode::Rect;
        lassoPoints_.clear();
        annotations_.Clear();
        activeTool_ = AnnotationTool::None;
        selection_ = GetMonitorClientRect(cursorPos_);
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
        shockAge_ = 0.0f;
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
    case OV_TOOL_MOSAIC_BRUSH: activeTool_ = (activeTool_ == AnnotationTool::MosaicBrush) ? AnnotationTool::None : AnnotationTool::MosaicBrush; LayoutActionBar(); break;
    case OV_TOOL_BLUR: activeTool_ = (activeTool_ == AnnotationTool::Blur) ? AnnotationTool::None : AnnotationTool::Blur; LayoutActionBar(); break;
    case OV_TOOL_REDACT: activeTool_ = (activeTool_ == AnnotationTool::Redact) ? AnnotationTool::None : AnnotationTool::Redact; LayoutActionBar(); break;
    case OV_TOOL_TEXT: activeTool_ = (activeTool_ == AnnotationTool::Text) ? AnnotationTool::None : AnnotationTool::Text; LayoutActionBar(); break;
    case OV_TOOL_STEP: activeTool_ = (activeTool_ == AnnotationTool::Step) ? AnnotationTool::None : AnnotationTool::Step; LayoutActionBar(); break;
    case OV_UNDO: annotations_.Undo(); shockAge_ = 0.0f; LayoutActionBar(); break;
    case OV_REDO: annotations_.Redo(); shockAge_ = 0.0f; LayoutActionBar(); break;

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
            if (ImageCodec::SaveImageFile(baked, path, ImageSaveFormat::Auto, settings.jpegQuality)) {
                result_.savedFilePath = path;
            }
            result_.outWidth = baked.width;
            result_.outHeight = baked.height;
            if (settings.autoCopyOnCapture) {
                result_.copiedToClipboard = ClipboardUtil::CopyImage(baked, hwnd_);
            }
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
                if (ImageCodec::SaveImageFile(baked, dst, ImageSaveFormat::Auto, settings.jpegQuality)) {
                    result_.savedFilePath = dst;
                }
                result_.outWidth = baked.width;
                result_.outHeight = baked.height;
                Finish(OverlayResult::Action::CopiedOrSaved);
                return;
            } else {
                ShowWindow(hwnd_, SW_SHOW);
                ForceOverlayForeground(hwnd_);
            }
        }
        break;
    }

    case OV_COPY_OK: {
        PixelBuffer baked;
        if (BakeSelected(baked, settings.beautifyShadow)) {
            result_.copiedToClipboard = ClipboardUtil::CopyImage(baked, hwnd_);
            result_.outWidth = baked.width;
            result_.outHeight = baked.height;
            if (settings.autoSaveOnCapture) {
                CreateDirectoryW(settings.saveDir.c_str(), nullptr);
                std::wstring fmtExt = settings.defaultFormat;
                if (_wcsicmp(fmtExt.c_str(), L"webp") == 0 && !ImageCodec::IsWebpEncodeSupported()) fmtExt = L"png";
                std::wstring path = MakeUniqueFilePath(settings.saveDir, L"LiteSnip", fmtExt);
                if (ImageCodec::SaveImageFile(baked, path, ImageSaveFormat::Auto, settings.jpegQuality)) {
                    result_.savedFilePath = path;
                }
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

    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            float mx = static_cast<float>(pt.x);
            float my = static_cast<float>(pt.y);

            LPCWSTR curId = IDC_CROSS;
            if (activeHandle_ >= 0) {
                if (activeHandle_ == 0 || activeHandle_ == 4) curId = IDC_SIZENWSE;
                else if (activeHandle_ == 2 || activeHandle_ == 6) curId = IDC_SIZENESW;
                else if (activeHandle_ == 1 || activeHandle_ == 5) curId = IDC_SIZENS;
                else curId = IDC_SIZEWE;
            } else if (movingSelection_) {
                curId = IDC_SIZEALL;
            } else if (!draggingSelection_ && !drawingLasso_ && !drawingAnno_) {
                if (modeBarRect_.Contains(mx, my)) {
                    curId = IDC_ARROW;
                    for (const auto& b : modeButtons_) {
                        if (!b.isSeparator && b.enabled && b.rect.Contains(mx, my)) {
                            curId = IDC_HAND;
                            break;
                        }
                    }
                } else if (hasSelection_ && actionBarRect_.Contains(mx, my)) {
                    curId = IDC_ARROW;
                    for (const auto& b : actionButtons_) {
                        if (!b.isSeparator && b.enabled && b.rect.Contains(mx, my)) {
                            curId = IDC_HAND;
                            break;
                        }
                    }
                } else if (hasSelection_ && styleBarRect_.Contains(mx, my)) {
                    curId = IDC_ARROW;
                    for (const auto& sw : colorSwatches_) {
                        if (sw.Contains(mx, my)) {
                            curId = IDC_HAND;
                            break;
                        }
                    }
                } else if (hasSelection_ && activeTool_ == AnnotationTool::None) {
                    if (mode_ != CaptureMode::Lasso) {
                        int h = HitTestHandle({ mx, my });
                        if (h == 0 || h == 4) curId = IDC_SIZENWSE;
                        else if (h == 2 || h == 6) curId = IDC_SIZENESW;
                        else if (h == 1 || h == 5) curId = IDC_SIZENS;
                        else if (h == 3 || h == 7) curId = IDC_SIZEWE;
                        else if (selection_.Normalized().Contains(mx, my)) curId = IDC_SIZEALL;
                    } else if (selection_.Normalized().Contains(mx, my)) {
                        curId = IDC_SIZEALL;
                    }
                } else if (hasSelection_ && activeTool_ == AnnotationTool::Text && selection_.Normalized().Contains(mx, my)) {
                    curId = IDC_IBEAM;
                }
            }
            SetCursor(LoadCursorW(nullptr, curId));
            return TRUE;
        }
        break;
    }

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
            if (draftAnno_.type == AnnotationTool::Pen ||
                draftAnno_.type == AnnotationTool::Highlighter ||
                draftAnno_.type == AnnotationTool::MosaicBrush) {
                if ((GetKeyState(VK_SHIFT) & 0x8000) &&
                    (draftAnno_.type == AnnotationTool::Highlighter || draftAnno_.type == AnnotationTool::MosaicBrush)) {
                    pt.y = draftAnno_.p0.y;
                }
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
        } else {
            float prox = 130.0f * GetMonitorDpi(cursorPos_);
            bool nearBars = modeBarRect_.Inflated(prox, prox).Contains(mx, my) ||
                            actionBarRect_.Inflated(prox, prox).Contains(mx, my) ||
                            (!styleBarRect_.Empty() && styleBarRect_.Inflated(prox, prox).Contains(mx, my));
            if (hoverChanged || nearBars || activeTool_ != AnnotationTool::None) {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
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
                    PersistStyleSettings();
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
            if (activeTool_ == AnnotationTool::Pen ||
                activeTool_ == AnnotationTool::Highlighter ||
                activeTool_ == AnnotationTool::MosaicBrush) {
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
            bool valid = false;
            if (draftAnno_.type == AnnotationTool::MosaicBrush) {
                valid = !draftAnno_.points.empty();
            } else if (draftAnno_.type == AnnotationTool::Pen || draftAnno_.type == AnnotationTool::Highlighter) {
                valid = (draftAnno_.points.size() >= 2);
            } else {
                valid = (std::hypot(draftAnno_.p1.x - draftAnno_.p0.x, draftAnno_.p1.y - draftAnno_.p0.y) >= 3.0f);
            }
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
        if (!hasSelection_ && !modeBarRect_.Contains(mx, my)) {
            ExecuteAction(OV_MODE_MONITOR);
            return 0;
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        if (modeBarRect_.Contains(mx, my)) {
            for (const auto& mb : modeButtons_) {
                if (mb.id == OV_MODE_FULLSCREEN && mb.rect.Contains(mx, my)) {
                    ExecuteAction(OV_MODE_MONITOR);
                    return 0;
                }
            }
        }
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

    case WM_MOUSEWHEEL: {
        if (hasSelection_ && activeTool_ != AnnotationTool::None && !textEditHwnd_) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            AdjustActiveToolSize(delta > 0 ? 1 : -1);
            return 0;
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

    case WM_APP_OVERLAY_ESC:
        if (textEditHwnd_) {
            CancelInlineText();
            Render();
            return 0;
        }
        draggingSelection_ = false;
        movingSelection_ = false;
        drawingLasso_ = false;
        drawingAnno_ = false;
        activeHandle_ = -1;
        pressedBtn_ = -1;
        Finish(OverlayResult::Action::Cancelled);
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
        // Spacebar without active selection captures current cursor monitor!
        if (wp == VK_SPACE && !hasSelection_ && !textEditHwnd_) {
            ExecuteAction(OV_MODE_MONITOR);
            return 0;
        }
        if ((wp == VK_OEM_4 || wp == VK_OEM_6) && hasSelection_ && activeTool_ != AnnotationTool::None && !textEditHwnd_) {
            AdjustActiveToolSize(wp == VK_OEM_6 ? 1 : -1);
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
                shockAge_ = 0.0f;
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
        } else if (wp == kAnimTimer) {
            if ((hasSelection_ && mode_ != CaptureMode::Record) || animMoving_) {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
