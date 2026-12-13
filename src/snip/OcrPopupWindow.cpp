#include "snip/OcrPopupWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/Settings.h"
#include <shellapi.h>
#include <algorithm>

namespace lite {

namespace {
constexpr wchar_t kOcrPopupClass[] = L"LiteSnip_OcrPopupWindow";
constexpr UINT WM_APP_OCR_DONE = WM_APP + 31;
int g_ocrPopupCount = 0;

enum PopupCmd {
    ID_TIER_A = 4001,
    ID_TIER_B,
    ID_TIER_D,
    ID_COPY_ALL,
    ID_MERGE_LINES,
    ID_TOGGLE_PREVIEW,
    ID_CONFIG_INI,
    ID_CLOSE_POPUP,
    ID_EDIT_TEXT
};
} // namespace

int OcrPopupWindow::ActiveCount() noexcept {
    return g_ocrPopupCount;
}

bool OcrPopupWindow::Create(HINSTANCE hInst, PixelBuffer image, std::function<void()> onClosed) {
    auto* w = new OcrPopupWindow();
    if (!w->Init(hInst, std::move(image), std::move(onClosed))) {
        delete w;
        return false;
    }
    return true;
}

void OcrPopupWindow::ApplyThemeBrushes() {
    dark_ = IsSystemDarkMode();
    if (bgBrush_) DeleteObject(bgBrush_);
    if (editBrush_) DeleteObject(editBrush_);
    bgBrush_ = CreateSolidBrush(dark_ ? RGB(30, 32, 38) : RGB(246, 247, 250));
    editBrush_ = CreateSolidBrush(dark_ ? RGB(22, 24, 29) : RGB(255, 255, 255));
}

void OcrPopupWindow::RecreateFonts(float dpi) {
    if (uiFont_) DeleteObject(uiFont_);
    if (monoFont_) DeleteObject(monoFont_);
    uiFont_ = CreateFontW(-DipToPx(13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Segoe UI");
    monoFont_ = CreateFontW(-DipToPx(15, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    HWND uiCtrls[] = { btnTierA_, btnTierB_, btnTierD_, btnCopy_, btnMerge_, btnPreview_, btnConfig_, btnClose_, statusHwnd_ };
    for (HWND h : uiCtrls) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    }
    if (editHwnd_) SendMessageW(editHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont_), TRUE);
}

void OcrPopupWindow::SetButtonsEnabled(bool enabled) {
    BOOL en = enabled ? TRUE : FALSE;
    if (btnTierA_) EnableWindow(btnTierA_, en);
    if (btnTierB_) EnableWindow(btnTierB_, en);
    if (btnTierD_) EnableWindow(btnTierD_, en);
}

void OcrPopupWindow::CancelOcrWorker() {
    ocrCancel_.store(true);
    if (ocrThread_.joinable()) {
        ocrThread_.join();
    }
    ocrCancel_.store(false);
}

bool OcrPopupWindow::Init(HINSTANCE hInst, PixelBuffer image, std::function<void()> onClosed) {
    HICON hIconLg = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hIcon = hIconLg ? hIconLg : LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = hIconSm ? hIconSm : wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kOcrPopupClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    image_ = std::move(image);
    previewStraight_ = image_.premultiplied ? image_.ToStraightAlphaCopy() : image_;
    onClosed_ = std::move(onClosed);
    ApplyThemeBrushes();

    float dpi = GetWindowDpiScale(nullptr);
    int winW = DipToPx(690, dpi);
    int winH = DipToPx(490, dpi);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST,
        kOcrPopupClass,
        L"LiteSnip OCR 提字结果 (Ctrl+Enter 复制并关闭)",
        WS_OVERLAPPEDWINDOW,
        sx, sy, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    if (hIconLg) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconLg));
    if (hIconSm) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSm));

    ApplyWin11WindowStyle(hwnd_, dark_, false, true);
    dpi = GetWindowDpiScale(hwnd_);

    auto mkBtn = [&](int id, const wchar_t* text) -> HWND {
        HWND b = CreateWindowExW(0, L"BUTTON", text,
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 80, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        ApplyDarkControlTheme(b, dark_);
        return b;
    };

    btnTierA_   = mkBtn(ID_TIER_A, L"A 系统快识");
    btnTierB_   = mkBtn(ID_TIER_B, L"B 离线PP-OCRv4");
    btnTierD_   = mkBtn(ID_TIER_D, L"D AI视觉");
    btnCopy_    = mkBtn(ID_COPY_ALL, L"复制全文");
    btnMerge_   = mkBtn(ID_MERGE_LINES, L"合并换行");
    btnPreview_ = mkBtn(ID_TOGGLE_PREVIEW, L"隐藏原图");
    btnConfig_  = mkBtn(ID_CONFIG_INI, L"设置/API");
    btnClose_   = mkBtn(ID_CLOSE_POPUP, L"关闭");

    editHwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"正在隔离进程识别中...",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 100, 100, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_TEXT)), hInst, nullptr);
    ApplyDarkControlTheme(editHwnd_, dark_);
    SendMessageW(editHwnd_, EM_SETLIMITTEXT, 0, 0);
    SetWindowLongPtrW(editHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    origEditProc_ = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(editHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditSubclassProc)));

    statusHwnd_ = CreateWindowExW(
        0, L"STATIC", L"准备中...",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        0, 0, 100, 22, hwnd_, nullptr, hInst, nullptr);

    RecreateFonts(dpi);

    ++g_ocrPopupCount;
    LayoutControls();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    // Run default configured OCR tier asynchronously (Auto => D->B->A fallback)
    auto cfg = SettingsStore::LoadOcr();
    RunTier(cfg.defaultTier);
    SetFocus(editHwnd_);
    return true;
}

void OcrPopupWindow::LayoutControls() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    float dpi = GetWindowDpiScale(hwnd_);
    int pad = DipToPx(10, dpi);
    int btnH = DipToPx(30, dpi);
    int gap = DipToPx(6, dpi);
    int statusH = DipToPx(22, dpi);

    int x = pad;
    int y = pad;
    auto place = [&](HWND b, int bw) {
        if (b) MoveWindow(b, x, y, bw, btnH, TRUE);
        x += bw + gap;
    };
    place(btnTierD_,  DipToPx(76, dpi));
    place(btnTierB_,  DipToPx(106, dpi));
    place(btnTierA_,  DipToPx(84, dpi));
    x += DipToPx(6, dpi);
    place(btnCopy_,    DipToPx(72, dpi));
    place(btnMerge_,   DipToPx(72, dpi));
    place(btnPreview_, DipToPx(72, dpi));
    place(btnConfig_,  DipToPx(70, dpi));

    int closeW = DipToPx(56, dpi);
    if (btnClose_) MoveWindow(btnClose_, std::max(x, w - pad - closeW), y, closeW, btnH, TRUE);

    int curY = y + btnH + pad;
    if (showPreview_ && previewStraight_.Valid()) {
        int prevH = Clamp(DipToPx(106, dpi), 64, std::max(64, (h - curY - statusH - pad * 3) / 3));
        previewRect_ = { pad, curY, std::max(pad + 80, w - pad), curY + prevH };
        curY += prevH + DipToPx(8, dpi);
    } else {
        previewRect_ = {};
    }

    int editY = curY;
    int editH = std::max(80, h - editY - statusH - pad * 2);
    if (editHwnd_) MoveWindow(editHwnd_, pad, editY, std::max(100, w - pad * 2), editH, TRUE);
    if (statusHwnd_) MoveWindow(statusHwnd_, pad, editY + editH + DipToPx(6, dpi), std::max(100, w - pad * 2), statusH, TRUE);
}

void OcrPopupWindow::RunTier(OcrTier tier) {
    if (!image_.Valid()) return;
    CancelOcrWorker();

    SetButtonsEnabled(false);
    SetWindowTextW(statusHwnd_, (L"正在隔离进程执行 [" + OcrEngine::TierShortName(tier) + L"] 识别...").c_str());

    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    opts.tier = tier;
    uint64_t seq = ++ocrJobSeq_;
    HWND targetHwnd = hwnd_;

    ocrThread_ = std::thread([this, opts, seq, targetHwnd]() {
        OcrResult res = OcrEngine::RecognizeIsolated(image_, opts, &ocrCancel_);
        if (ocrCancel_.load()) return;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            pendingResult_ = std::move(res);
            pendingSeq_ = seq;
        }
        PostMessageW(targetHwnd, WM_APP_OCR_DONE, 0, 0);
    });
}

void OcrPopupWindow::UpdateUiFromResult() {
    SetButtonsEnabled(true);
    if (lastResult_.success) {
        if (lastResult_.fullText.empty()) {
            SetWindowTextW(editHwnd_, L"");
            std::wstring msg = lastResult_.engineName + L" | 耗时 " + std::to_wstring(lastResult_.elapsedMs) +
                L" ms | 未检测到文字（可点击上方 D / B / A 切换引擎重试）";
            if (!lastResult_.fallbackNote.empty()) msg += L" | " + lastResult_.fallbackNote;
            SetWindowTextW(statusHwnd_, msg.c_str());
        } else {
            SetWindowTextW(editHwnd_, lastResult_.fullText.c_str());
            ClipboardUtil::CopyText(lastResult_.fullText, hwnd_);
            wchar_t st[256]{};
            swprintf_s(st, L"%s (%s) | 耗时 %u ms | 共 %zu 字 | 已自动复制",
                lastResult_.engineName.c_str(),
                lastResult_.languageUsed.empty() ? L"default" : lastResult_.languageUsed.c_str(),
                lastResult_.elapsedMs,
                lastResult_.fullText.size());
            std::wstring fullSt = st;
            if (!lastResult_.fallbackNote.empty()) {
                fullSt += L" | " + lastResult_.fallbackNote;
            }
            SetWindowTextW(statusHwnd_, fullSt.c_str());
        }
    } else {
        SetWindowTextW(editHwnd_, lastResult_.errorMessage.c_str());
        SetWindowTextW(statusHwnd_, (lastResult_.engineName + L" 识别失败，请查看上方提示或点击 [配置API]").c_str());
    }
}

void OcrPopupWindow::MergeLinesAndCopy() {
    int len = GetWindowTextLengthW(editHwnd_);
    if (len <= 0) return;
    std::wstring txt(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(editHwnd_, txt.data(), len + 1);
    txt.resize(static_cast<size_t>(len));

    std::wstring merged;
    merged.reserve(txt.size());
    for (size_t i = 0; i < txt.size(); ++i) {
        if (txt[i] == L'\r' || txt[i] == L'\n') {
            while (i + 1 < txt.size() && (txt[i + 1] == L'\r' || txt[i + 1] == L'\n')) ++i;
            if (!merged.empty() && merged.back() != L' ') {
                wchar_t prev = merged.back();
                wchar_t next = (i + 1 < txt.size()) ? txt[i + 1] : L'\0';
                bool prevAscii = (prev >= 0x21 && prev <= 0x7E);
                bool nextAscii = (next >= 0x21 && next <= 0x7E);
                if (prevAscii && nextAscii) merged.push_back(L' ');
            }
        } else {
            merged.push_back(txt[i]);
        }
    }
    SetWindowTextW(editHwnd_, merged.c_str());
    ClipboardUtil::CopyText(merged, hwnd_);
    SetWindowTextW(statusHwnd_, (L"已合并换行并复制 " + std::to_wstring(merged.size()) + L" 字到剪贴板").c_str());
}

void OcrPopupWindow::OpenConfigIni() {
    std::wstring exe = GetExePath();
    std::wstring cmd = L"\"" + exe + L"\" --settings --tab-ocr";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return;
    }
    SettingsStore::EnsureOcrIniTemplate();
    std::wstring ini = SettingsStore::GetIniPath();
    ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + ini + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

void OcrPopupWindow::CopyAllAndClose() {
    int len = GetWindowTextLengthW(editHwnd_);
    if (len > 0) {
        std::wstring txt(static_cast<size_t>(len) + 1, L'\0');
        GetWindowTextW(editHwnd_, txt.data(), len + 1);
        txt.resize(static_cast<size_t>(len));
        ClipboardUtil::CopyText(txt, hwnd_);
    }
    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

void OcrPopupWindow::DrawSourcePreview(HDC hdc) {
    if (!showPreview_ || !previewStraight_.Valid()) return;
    int pw = previewRect_.right - previewRect_.left;
    int ph = previewRect_.bottom - previewRect_.top;
    if (pw <= 16 || ph <= 16) return;

    HBRUSH cardBr = CreateSolidBrush(dark_ ? RGB(20, 22, 27) : RGB(236, 239, 245));
    FillRect(hdc, &previewRect_, cardBr);
    DeleteObject(cardBr);

    HBRUSH borderBr = CreateSolidBrush(dark_ ? RGB(56, 62, 74) : RGB(204, 210, 222));
    FrameRect(hdc, &previewRect_, borderBr);
    DeleteObject(borderBr);

    int availW = std::max(16, pw - 16);
    int availH = std::max(16, ph - 12);
    double sx = static_cast<double>(availW) / std::max(1, previewStraight_.width);
    double sy = static_cast<double>(availH) / std::max(1, previewStraight_.height);
    double s = std::min({ 1.5, sx, sy });
    int dw = std::max(1, static_cast<int>(previewStraight_.width * s + 0.5));
    int dh = std::max(1, static_cast<int>(previewStraight_.height * s + 0.5));
    int dx = previewRect_.left + (pw - dw) / 2;
    int dy = previewRect_.top + (ph - dh) / 2;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = previewStraight_.width;
    bmi.bmiHeader.biHeight = -previewStraight_.height; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    int oldMode = SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, nullptr);
    StretchDIBits(hdc, dx, dy, dw, dh,
        0, 0, previewStraight_.width, previewStraight_.height,
        previewStraight_.pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    SetStretchBltMode(hdc, oldMode);

    // Corner resolution label
    wchar_t badge[64]{};
    swprintf_s(badge, L" 原图对照 %d×%d ", previewStraight_.width, previewStraight_.height);
    SetBkMode(hdc, OPAQUE);
    SetBkColor(hdc, dark_ ? RGB(28, 32, 40) : RGB(228, 233, 242));
    SetTextColor(hdc, dark_ ? RGB(170, 184, 204) : RGB(70, 80, 96));
    HGDIOBJ oldF = uiFont_ ? SelectObject(hdc, uiFont_) : nullptr;
    RECT brc{ previewRect_.left + 4, previewRect_.top + 4, previewRect_.left + 200, previewRect_.top + 24 };
    DrawTextW(hdc, badge, -1, &brc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    if (oldF) SelectObject(hdc, oldF);
}

LRESULT CALLBACK OcrPopupWindow::EditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<OcrPopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_KEYDOWN) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wp == VK_ESCAPE && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == VK_RETURN && ctrl && self) {
            self->CopyAllAndClose();
            return 0;
        }
        if (wp == 'A' && ctrl) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
    } else if (msg == WM_CHAR && wp == 10 && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
        // Suppress Ctrl+Enter LF beep inside multiline EDIT
        return 0;
    }
    return CallWindowProcW(self ? self->origEditProc_ : DefWindowProcW, hwnd, msg, wp, lp);
}

LRESULT CALLBACK OcrPopupWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OcrPopupWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<OcrPopupWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<OcrPopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT OcrPopupWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_APP_OCR_DONE: {
        bool valid = false;
        {
            std::lock_guard<std::mutex> lk(ocrMutex_);
            if (pendingSeq_ == ocrJobSeq_) {
                lastResult_ = std::move(pendingResult_);
                valid = true;
            }
        }
        if (valid) UpdateUiFromResult();
        return 0;
    }

    case WM_DPICHANGED: {
        const auto* rc = reinterpret_cast<const RECT*>(lp);
        if (rc) {
            SetWindowPos(hwnd_, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        RecreateFonts(GetWindowDpiScale(hwnd_));
        LayoutControls();
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;
    }

    case WM_SETTINGCHANGE: {
        RefreshThemeCache();
        ApplyThemeBrushes();
        ApplyWin11WindowStyle(hwnd_, dark_, false, true);
        HWND ctrls[] = { btnTierA_, btnTierB_, btnTierD_, btnCopy_, btnMerge_, btnPreview_, btnConfig_, btnClose_, editHwnd_ };
        for (HWND h : ctrls) ApplyDarkControlTheme(h, dark_);
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;
    }

    case WM_SIZE:
        LayoutControls();
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);
        DrawSourcePreview(hdc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT:
        if (editBrush_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, dark_ ? RGB(236, 240, 245) : RGB(20, 24, 30));
            SetBkColor(hdc, dark_ ? RGB(22, 24, 29) : RGB(255, 255, 255));
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        break;

    case WM_CTLCOLORSTATIC:
        if (bgBrush_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, dark_ ? RGB(175, 185, 200) : RGB(68, 76, 90));
            SetBkColor(hdc, dark_ ? RGB(30, 32, 38) : RGB(246, 247, 250));
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        break;

    case WM_ERASEBKGND:
        if (bgBrush_) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            FillRect(reinterpret_cast<HDC>(wp), &rc, bgBrush_);
            return 1;
        }
        break;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        switch (id) {
        case ID_TIER_A: RunTier(OcrTier::TierA_WinNative); return 0;
        case ID_TIER_B: RunTier(OcrTier::TierB_OnnxPPOCR); return 0;
        case ID_TIER_D: RunTier(OcrTier::TierD_VisionApi); return 0;
        case ID_COPY_ALL: {
            int len = GetWindowTextLengthW(editHwnd_);
            if (len > 0) {
                std::wstring txt(static_cast<size_t>(len) + 1, L'\0');
                GetWindowTextW(editHwnd_, txt.data(), len + 1);
                txt.resize(static_cast<size_t>(len));
                ClipboardUtil::CopyText(txt, hwnd_);
                SetWindowTextW(statusHwnd_, (L"已复制 " + std::to_wstring(txt.size()) + L" 字到剪贴板").c_str());
            }
            return 0;
        }
        case ID_MERGE_LINES: MergeLinesAndCopy(); return 0;
        case ID_TOGGLE_PREVIEW:
            showPreview_ = !showPreview_;
            if (btnPreview_) SetWindowTextW(btnPreview_, showPreview_ ? L"隐藏原图" : L"显示原图");
            LayoutControls();
            InvalidateRect(hwnd_, nullptr, TRUE);
            return 0;
        case ID_CONFIG_INI: OpenConfigIni(); return 0;
        case ID_CLOSE_POPUP: PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0;
        default: break;
        }
        break;
    }

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            CopyAllAndClose();
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        CancelOcrWorker();
        if (editHwnd_ && origEditProc_) {
            SetWindowLongPtrW(editHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(origEditProc_));
            origEditProc_ = nullptr;
        }
        if (uiFont_) DeleteObject(uiFont_);
        if (monoFont_) DeleteObject(monoFont_);
        if (bgBrush_) DeleteObject(bgBrush_);
        if (editBrush_) DeleteObject(editBrush_);
        image_.Clear();
        previewStraight_.Clear();
        --g_ocrPopupCount;
        auto cb = std::move(onClosed_);
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        delete this;
        if (cb) cb();
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
