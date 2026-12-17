#include "snip/PinWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/ImageCodec.h"
#include "core/OcrEngine.h"
#include "core/Settings.h"
#include <commdlg.h>
#include <vector>
#include <algorithm>

namespace lite {

namespace {
std::vector<HWND> g_pinWindows;
constexpr wchar_t kPinClassName[] = L"LiteSnip_PinWindow";
constexpr UINT_PTR kToastTimerId = 1;
constexpr UINT_PTR kGhostAltTimerId = 2;
constexpr UINT WM_APP_PIN_OCR_DONE = WM_APP + 32;

enum PinMenuCmd {
    CMD_COPY = 1001,
    CMD_PICK_HEX,
    CMD_OCR,
    CMD_SAVE,
    CMD_EDIT,
    CMD_GHOST_TOGGLE,
    CMD_RESET_SCALE,
    CMD_RESET_OPACITY,
    CMD_COLLAPSE,
    CMD_CLOSE,
    CMD_CLOSE_ALL
};
} // namespace

int PinWindow::ActiveCount() noexcept {
    return static_cast<int>(g_pinWindows.size());
}

void PinWindow::CloseAll() {
    auto copy = g_pinWindows;
    for (HWND h : copy) {
        if (IsWindow(h)) DestroyWindow(h);
    }
}

int PinWindow::UnlockAllGhostWindows() noexcept {
    int count = 0;
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        wchar_t cls[64]{};
        if (GetClassNameW(hwnd, cls, 64) > 0 && wcscmp(cls, kPinClassName) == 0) {
            PostMessageW(hwnd, PinWindow::WM_APP_PIN_UNLOCK_GHOST, 0, 0);
            ++(*reinterpret_cast<int*>(lp));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&count));
    return count;
}

bool PinWindow::Create(
    HINSTANCE hInst,
    PixelBuffer image,
    POINT screenPos,
    std::function<void(PixelBuffer)> onOpenEditor,
    std::function<void()> onClosed) {
    if (!image.Valid()) return false;
    auto* win = new PinWindow();
    win->onOpenEditor_ = std::move(onOpenEditor);
    win->onClosed_ = std::move(onClosed);
    if (!win->Init(hInst, std::move(image), screenPos)) {
        delete win;
        return false;
    }
    return true;
}

bool PinWindow::Init(HINSTANCE hInst, PixelBuffer image, POINT screenPos) {
    HICON hIconLg = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hIcon = hIconLg ? hIconLg : LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = hIconSm ? hIconSm : wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
        wc.lpszClassName = kPinClassName;
        RegisterClassExW(&wc);
        registered = true;
    }

    pixels_ = std::move(image);
    if (!pixels_.premultiplied) pixels_.ConvertToPremultiplied();

    int w = std::max(32, pixels_.width);
    int h = std::max(32, pixels_.height);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kPinClassName, L"LiteSnip Pin",
        WS_POPUP,
        screenPos.x, screenPos.y, w, h,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    if (hIconLg) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconLg));
    if (hIconSm) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSm));

    SetLayeredWindowAttributes(hwnd_, 0, opacity_, LWA_ALPHA);
    ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);

    if (!d2d_.Initialize(hwnd_, static_cast<uint32_t>(w), static_cast<uint32_t>(h))) {
        DestroyWindow(hwnd_);
        return false;
    }
    bitmap_ = d2d_.CreateBitmapFromPixels(pixels_);
    bitmapGen_ = d2d_.DeviceGeneration();
    g_pinWindows.push_back(hwnd_);
    LayoutMicroBar();

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    Render();
    return true;
}

void PinWindow::LayoutMicroBar() {
    microButtons_.clear();
    if (!hwnd_ || collapsed_) return;
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float dpi = GetWindowDpiScale(hwnd_);
    if (w < 96.0f * dpi || h < 42.0f * dpi) return;

    float btnSz = 24.0f * dpi;
    float gap = 3.0f * dpi;
    float pad = 5.0f * dpi;
    float rx = w - pad;
    float y = pad;

    auto addR = [&](int id, IconId ic, const wchar_t* tip, bool active = false, bool danger = false) {
        rx -= btnSz;
        microButtons_.push_back({ id, ic, L"", tip, { rx, y, rx + btnSz, y + btnSz }, active, true, false, danger, false });
        rx -= gap;
    };
    addR(CMD_CLOSE, IconId::Close, L"关闭贴图 (Esc)", false, true);
    if (onOpenEditor_) addR(CMD_EDIT, IconId::EditMode, L"送入编辑器标注");
    addR(CMD_OCR, IconId::OcrText, L"OCR 提字复制 (O)");
    addR(CMD_GHOST_TOGGLE, IconId::GhostLock, ghostMode_ ? L"解除鼠标穿透 (G)" : L"开启鼠标穿透幽灵模式 (G，按住Alt临时拖动)", ghostMode_);
}

void PinWindow::SetGhostMode(bool enable) {
    if (ghostMode_ == enable) return;
    ghostMode_ = enable;
    altOverrideActive_ = false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (ghostMode_) {
        preGhostOpacity_ = opacity_;
        if (opacity_ > 200) opacity_ = 185;
        SetLayeredWindowAttributes(hwnd_, 0, opacity_, LWA_ALPHA);
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        hovered_ = false;
        hoveredMicroBtn_ = -1;
        SetTimer(hwnd_, kGhostAltTimerId, 60, nullptr);
        toast_.Show(L"已开启鼠标穿透 (按住 Alt 可临时拖动或点击右上角解锁)", 2400);
    } else {
        KillTimer(hwnd_, kGhostAltTimerId);
        opacity_ = preGhostOpacity_;
        SetLayeredWindowAttributes(hwnd_, 0, opacity_, LWA_ALPHA);
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        toast_.Show(L"已解除鼠标穿透", 1500);
    }
    LayoutMicroBar();
    SetTimer(hwnd_, kToastTimerId, 2500, nullptr);
    Render();
}

void PinWindow::UpdateGhostAltOverride() {
    if (!ghostMode_ || !hwnd_) return;
    bool altDown = ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) || dragging_;
    if (altDown != altOverrideActive_) {
        altOverrideActive_ = altDown;
        LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (altOverrideActive_) {
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
        } else {
            hovered_ = false;
            hoveredMicroBtn_ = -1;
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        }
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        Render();
    }
}

void PinWindow::CopyPixelColorAtCursor(bool asRgbFunc) {
    if (!pixels_.Valid() || collapsed_) return;
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(hwnd_, &pt);
    int ix = Clamp(static_cast<int>(pt.x / std::max(0.05f, scale_)), 0, pixels_.width - 1);
    int iy = Clamp(static_cast<int>(pt.y / std::max(0.05f, scale_)), 0, pixels_.height - 1);
    const uint8_t* p = pixels_.Row(iy) + ix * 4;
    uint8_t b = p[0], g = p[1], r = p[2], a = p[3];
    if (pixels_.premultiplied && a > 0 && a < 255) {
        r = static_cast<uint8_t>(std::min<uint32_t>(255, (r * 255u + a / 2) / a));
        g = static_cast<uint8_t>(std::min<uint32_t>(255, (g * 255u + a / 2) / a));
        b = static_cast<uint8_t>(std::min<uint32_t>(255, (b * 255u + a / 2) / a));
    }
    wchar_t buf[64]{};
    if (asRgbFunc) swprintf_s(buf, L"rgb(%u, %u, %u)", r, g, b);
    else swprintf_s(buf, L"#%02X%02X%02X", r, g, b);
    ClipboardUtil::CopyText(buf, hwnd_);
    toast_.Show(std::wstring(L"已取色复制: ") + buf, 1600);
    SetTimer(hwnd_, kToastTimerId, 1700, nullptr);
    Render();
}

void PinWindow::EnsureDeviceResources() {
    if (d2d_.IsValid() && bitmapGen_ != d2d_.DeviceGeneration()) {
        bitmap_ = d2d_.CreateBitmapFromPixels(pixels_);
        bitmapGen_ = d2d_.DeviceGeneration();
    }
}

void PinWindow::UpdateWindowSize() {
    if (!hwnd_ || !pixels_.Valid()) return;
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    float dpi = GetWindowDpiScale(hwnd_);
    int nw = collapsed_ ? DipToPx(140.0f, dpi) : std::max(36, static_cast<int>(std::lround(pixels_.width * scale_)));
    int nh = collapsed_ ? DipToPx(44.0f, dpi) : std::max(36, static_cast<int>(std::lround(pixels_.height * scale_)));
    SetWindowPos(hwnd_, HWND_TOPMOST, rc.left, rc.top, nw, nh, SWP_NOACTIVATE);
    d2d_.Resize(static_cast<uint32_t>(nw), static_cast<uint32_t>(nh));
    EnsureDeviceResources();
    LayoutMicroBar();
    Render();
}

void PinWindow::Render() {
    EnsureDeviceResources();
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    auto pal = GetThemePalette(IsSystemDarkMode());
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float dpi = GetWindowDpiScale(hwnd_);

    dc->Clear(ToD2D(pal.windowBg));
    if (collapsed_) {
        if (bitmap_) {
            RectF thumb{ 6.0f, 6.0f, 38.0f, h - 6.0f };
            dc->DrawBitmap(bitmap_.Get(), ToD2D(thumb), 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
        wchar_t label[64]{};
        swprintf_s(label, L"贴图 %dx%d", pixels_.width, pixels_.height);
        d2d_.DrawTextSimple(label, { 44.0f, 0, w - 8.0f, h }, 12.0f * dpi, pal.textPrimary);
    } else if (bitmap_) {
        auto mode = (scale_ >= 2.0f) ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC;
        dc->DrawBitmap(bitmap_.Get(), D2D1::RectF(0, 0, w, h), 1.0f, mode);
    }

    auto imgSample = ui::SampleAdaptiveRect(pixels_, { 0.0f, 0.0f, static_cast<float>(pixels_.width), static_cast<float>(pixels_.height) });
    auto pinTok = ui::BuildSmokedAdaptiveTokens(imgSample, imgSample);

    // Crisp subtle frame border adapted to pinned screenshot's dominant Chameleon hue
    ColorF borderCol = ghostMode_
        ? (altOverrideActive_ ? ColorF::FromHex(0xFF9F0A, 0.95f) : pinTok.pal.accent.WithAlpha(0.38f))
        : (hovered_ ? pinTok.pal.accent : pinTok.pal.accent.WithAlpha(0.58f));
    auto* bStroke = (ghostMode_ && !altOverrideActive_) ? d2d_.RoundDashedStroke() : d2d_.RoundSolidStroke();
    dc->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), d2d_.SolidBrush(borderCol),
        (hovered_ || altOverrideActive_) ? 2.0f : 1.2f, bStroke);

    // Top-right hover micro-toolbar pill (Smoked Chameleon adaptive glass)
    if (!collapsed_ && !microButtons_.empty() && (hovered_ || (ghostMode_ && altOverrideActive_))) {
        RectF pill = microButtons_.back().rect;
        for (const auto& mb : microButtons_) {
            pill.left = std::min(pill.left, mb.rect.left);
            pill.top = std::min(pill.top, mb.rect.top);
            pill.right = std::max(pill.right, mb.rect.right);
            pill.bottom = std::max(pill.bottom, mb.rect.bottom);
        }
        RectF pillCard = pill.Inflated(3.0f * dpi, 3.0f * dpi);
        ui::DrawAdaptiveCard(d2d_, pillCard, 7.5f * dpi, pinTok, nullptr, &cursorClient_, dpi);
        for (int i = 0; i < static_cast<int>(microButtons_.size()); ++i) {
            ui::DrawButton(d2d_, microButtons_[i], pinTok.pal, dpi, i == hoveredMicroBtn_, i == pressedMicroBtn_);
        }
        if (hoveredMicroBtn_ >= 0 && hoveredMicroBtn_ < static_cast<int>(microButtons_.size())) {
            const auto& hb = microButtons_[hoveredMicroBtn_];
            ui::DrawAdaptiveTooltip(d2d_, hb.tooltip, { (hb.rect.left + hb.rect.right) * 0.5f, hb.rect.bottom }, { 0, 0, w, h }, pinTok, dpi, &pillCard);
        }
    } else if (ghostMode_ && !collapsed_) {
        // Subtle corner ghost indicator badge
        float bsz = 18.0f * dpi;
        RectF badge{ w - bsz - 4.0f * dpi, 4.0f * dpi, w - 4.0f * dpi, 4.0f * dpi + bsz };
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(badge), 4.0f * dpi, 4.0f * dpi),
            d2d_.SolidBrush(pinTok.pal.surfaceBg));
        DrawVectorIcon(d2d_, IconId::GhostLock, badge.Inflated(-2.5f * dpi, -2.5f * dpi), pinTok.pal.accent.WithAlpha(0.92f));
    }

    if (toast_.Active()) {
        ui::DrawToast(d2d_, toast_, { 0, 0, w, h }, pinTok.pal, dpi);
    }
    if (!d2d_.EndDraw(true)) {
        bitmap_.Reset();
        EnsureDeviceResources();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void PinWindow::CancelOcrWorker() {
    ocrCancel_.store(true);
    if (ocrThread_.joinable()) ocrThread_.join();
    ocrCancel_.store(false);
}

void PinWindow::RunOcrAndCopy() {
    if (!pixels_.Valid()) return;
    CancelOcrWorker();

    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    auto s = SettingsStore::LoadSnip();
    if (!s.ocrLang.empty() && opts.preferredLang.empty()) opts.preferredLang = s.ocrLang;

    toast_.Show(L"正在隔离进程执行 [" + OcrEngine::TierShortName(opts.tier) + L"] 识别...", 15000);
    InvalidateRect(hwnd_, nullptr, FALSE);

    HWND target = hwnd_;
    ocrThread_ = std::thread([this, opts, target]() {
        OcrResult res = OcrEngine::RecognizeIsolated(pixels_, opts, &ocrCancel_);
        if (ocrCancel_.load()) return;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            pendingOcr_ = std::move(res);
        }
        PostMessageW(target, WM_APP_PIN_OCR_DONE, 0, 0);
    });
}

void PinWindow::SaveImageDialog() {
    std::wstring fileBuf(4096, L'\0');
    auto defName = L"LiteSnip_" + FormatCurrentTimestampForFilename();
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
    ofn.lpstrDefExt = L"";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&ofn)) {
        static const wchar_t* kExtsWebp[] = { L"png", L"jpg", L"webp", L"bmp", L"tiff" };
        static const wchar_t* kExtsNoWebp[] = { L"png", L"jpg", L"bmp", L"tiff" };
        size_t maxF = hasWebp ? 5 : 4;
        size_t fi = (ofn.nFilterIndex >= 1 && ofn.nFilterIndex <= maxF) ? (ofn.nFilterIndex - 1) : 0;
        std::wstring dst = EnsureFileExtension(fileBuf.c_str(), hasWebp ? kExtsWebp[fi] : kExtsNoWebp[fi]);
        if (ImageCodec::SaveImageFile(pixels_, dst, ImageSaveFormat::Auto, s.jpegQuality)) {
            toast_.Show(L"已保存贴图");
        } else {
            toast_.Show(L"保存失败", 2200, true);
        }
        SetTimer(hwnd_, kToastTimerId, 2300, nullptr);
        Render();
    }
}

void PinWindow::ShowContextMenu(POINT ptScreen) {
    EnableDarkModeForAppMenus(IsSystemDarkMode());
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, CMD_COPY, L"复制图片 (Ctrl+C)");
    AppendMenuW(menu, MF_STRING, CMD_PICK_HEX, L"取光标处像素 HEX 色值 (C / Shift+C)");
    AppendMenuW(menu, MF_STRING, CMD_OCR, L"OCR 识别并复制文字 (O)");
    AppendMenuW(menu, MF_STRING, CMD_SAVE, L"另存为... (Ctrl+S)");
    if (onOpenEditor_) AppendMenuW(menu, MF_STRING, CMD_EDIT, L"在编辑器中标注...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (ghostMode_ ? MF_CHECKED : 0), CMD_GHOST_TOGGLE,
        L"鼠标穿透幽灵模式 (G，按住 Alt 临时拖动/解锁)");
    AppendMenuW(menu, MF_STRING, CMD_RESET_SCALE, L"重置为 100% 大小");
    AppendMenuW(menu, MF_STRING, CMD_RESET_OPACITY, L"重置为 100% 不透明");
    AppendMenuW(menu, MF_STRING, CMD_COLLAPSE, collapsed_ ? L"展开贴图 (双击)" : L"折叠为迷你条 (双击)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_CLOSE, L"关闭贴图 (Esc)");
    if (g_pinWindows.size() > 1) {
        AppendMenuW(menu, MF_STRING, CMD_CLOSE_ALL, L"关闭全部贴图");
    }

    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, ptScreen.x, ptScreen.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case CMD_COPY:
        ClipboardUtil::CopyImage(pixels_, hwnd_);
        toast_.Show(L"已复制到剪贴板");
        SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
        Render();
        break;
    case CMD_PICK_HEX:
        CopyPixelColorAtCursor(false);
        break;
    case CMD_GHOST_TOGGLE:
        SetGhostMode(!ghostMode_);
        break;
    case CMD_OCR:
        RunOcrAndCopy();
        break;
    case CMD_SAVE:
        SaveImageDialog();
        break;
    case CMD_EDIT:
        if (onOpenEditor_) onOpenEditor_(pixels_);
        break;
    case CMD_RESET_SCALE:
        collapsed_ = false;
        scale_ = 1.0f;
        UpdateWindowSize();
        break;
    case CMD_RESET_OPACITY:
        opacity_ = 255;
        SetLayeredWindowAttributes(hwnd_, 0, opacity_, LWA_ALPHA);
        break;
    case CMD_COLLAPSE:
        collapsed_ = !collapsed_;
        UpdateWindowSize();
        break;
    case CMD_CLOSE:
        DestroyWindow(hwnd_);
        break;
    case CMD_CLOSE_ALL:
        CloseAll();
        break;
    default:
        break;
    }
}

LRESULT CALLBACK PinWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PinWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<PinWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<PinWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT PinWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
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

    case WM_LBUTTONDOWN: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        if (!collapsed_) {
            for (int i = 0; i < static_cast<int>(microButtons_.size()); ++i) {
                if (microButtons_[i].rect.Contains(mx, my)) {
                    pressedMicroBtn_ = i;
                    SetCapture(hwnd_);
                    Render();
                    return 0;
                }
            }
        }
        dragging_ = true;
        SetCapture(hwnd_);
        POINT pt{};
        GetCursorPos(&pt);
        RECT rc{};
        GetWindowRect(hwnd_, &rc);
        dragOffset_ = { pt.x - rc.left, pt.y - rc.top };
        return 0;
    }
    case WM_MOUSEMOVE: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        cursorClient_ = { mx, my };
        bool needPaint = false;
        if (!hovered_) {
            hovered_ = true;
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd_, 0 };
            TrackMouseEvent(&tme);
            needPaint = true;
        }
        int hm = -1;
        if (!collapsed_) {
            for (int i = 0; i < static_cast<int>(microButtons_.size()); ++i) {
                if (microButtons_[i].rect.Contains(mx, my)) { hm = i; break; }
            }
        }
        if (hm != hoveredMicroBtn_) {
            hoveredMicroBtn_ = hm;
            needPaint = true;
        }
        if (dragging_) {
            POINT pt{};
            GetCursorPos(&pt);
            SetWindowPos(hwnd_, HWND_TOPMOST, pt.x - dragOffset_.x, pt.y - dragOffset_.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        } else if (needPaint) {
            Render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        float mx = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float my = static_cast<float>(static_cast<short>(HIWORD(lp)));
        if (pressedMicroBtn_ >= 0) {
            int idx = pressedMicroBtn_;
            pressedMicroBtn_ = -1;
            ReleaseCapture();
            if (idx < static_cast<int>(microButtons_.size()) && microButtons_[idx].rect.Contains(mx, my)) {
                int cid = microButtons_[idx].id;
                if (cid == CMD_CLOSE) { DestroyWindow(hwnd_); return 0; }
                if (cid == CMD_OCR) { RunOcrAndCopy(); return 0; }
                if (cid == CMD_EDIT && onOpenEditor_) { onOpenEditor_(pixels_); return 0; }
                if (cid == CMD_GHOST_TOGGLE) { SetGhostMode(!ghostMode_); return 0; }
            }
            Render();
            return 0;
        }
        if (dragging_) {
            dragging_ = false;
            ReleaseCapture();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        hovered_ = false;
        hoveredMicroBtn_ = -1;
        Render();
        return 0;

    case WM_LBUTTONDBLCLK:
        collapsed_ = !collapsed_;
        UpdateWindowSize();
        return 0;

    case WM_RBUTTONUP: {
        POINT pt{};
        GetCursorPos(&pt);
        ShowContextMenu(pt);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrl) {
            int next = static_cast<int>(opacity_) + (delta > 0 ? 18 : -18);
            opacity_ = static_cast<BYTE>(Clamp(next, 50, 255));
            SetLayeredWindowAttributes(hwnd_, 0, opacity_, LWA_ALPHA);
            wchar_t buf[32]{};
            swprintf_s(buf, L"透明度 %d%%", static_cast<int>(std::lround(opacity_ * 100.0 / 255.0)));
            toast_.Show(buf, 1100);
            SetTimer(hwnd_, kToastTimerId, 1200, nullptr);
            Render();
        } else if (!collapsed_) {
            float factor = (delta > 0) ? 1.1f : (1.0f / 1.1f);
            scale_ = Clamp(scale_ * factor, 0.15f, 5.0f);
            UpdateWindowSize();
        }
        return 0;
    }

    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd_);
            return 0;
        }
        if (ctrl && wp == 'C') {
            ClipboardUtil::CopyImage(pixels_, hwnd_);
            toast_.Show(L"已复制到剪贴板");
            SetTimer(hwnd_, kToastTimerId, 1800, nullptr);
            Render();
            return 0;
        }
        if (!ctrl && wp == 'C') {
            CopyPixelColorAtCursor(shift);
            return 0;
        }
        if (!ctrl && wp == 'G') {
            SetGhostMode(!ghostMode_);
            return 0;
        }
        if (ctrl && wp == 'S') {
            SaveImageDialog();
            return 0;
        }
        if (wp == 'O') {
            RunOcrAndCopy();
            return 0;
        }
        break;
    }

    case WM_APP_PIN_UNLOCK_GHOST:
        if (ghostMode_) {
            SetGhostMode(false);
        }
        return 0;

    case WM_APP_PIN_OCR_DONE: {
        OcrResult res;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            res = std::move(pendingOcr_);
        }
        if (res.success && !res.fullText.empty()) {
            ClipboardUtil::CopyText(res.fullText, hwnd_);
            std::wstring tip = res.engineName + L" 已识别并复制 " + std::to_wstring(res.fullText.size()) + L" 字";
            if (!res.fallbackNote.empty()) tip += L" (" + res.fallbackNote + L")";
            toast_.Show(std::move(tip), 2600);
        } else {
            std::wstring err = !res.errorMessage.empty() ? res.errorMessage : L"未识别到文字";
            toast_.Show(std::move(err), 2600, true);
        }
        SetTimer(hwnd_, kToastTimerId, 2700, nullptr);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_CAPTURECHANGED:
        dragging_ = false;
        pressedMicroBtn_ = -1;
        return 0;

    case WM_SETTINGCHANGE:
        RefreshThemeCache();
        ApplyWin11WindowStyle(hwnd_, IsSystemDarkMode(), false, true);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED:
        UpdateWindowSize();
        return 0;

    case WM_TIMER:
        if (wp == kToastTimerId) {
            KillTimer(hwnd_, kToastTimerId);
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (wp == kGhostAltTimerId) {
            UpdateGhostAltOverride();
        }
        return 0;

    case WM_DESTROY: {
        KillTimer(hwnd_, kGhostAltTimerId);
        CancelOcrWorker();
        bitmap_.Reset();
        d2d_.Shutdown();
        pixels_.Clear();
        g_pinWindows.erase(std::remove(g_pinWindows.begin(), g_pinWindows.end(), hwnd_), g_pinWindows.end());
        auto cb = std::move(onClosed_);
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        delete this;
        if (cb) cb();
        return 0;
    }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
