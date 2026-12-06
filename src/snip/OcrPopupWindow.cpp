#include "snip/OcrPopupWindow.h"
#include "core/Win11Theme.h"
#include "core/ClipboardUtil.h"
#include "core/Settings.h"
#include <shellapi.h>
#include <algorithm>

namespace lite {

namespace {
constexpr wchar_t kOcrPopupClass[] = L"LiteSnip_OcrPopupWindow";
int g_ocrPopupCount = 0;

enum PopupCmd {
    ID_TIER_A = 4001,
    ID_TIER_B,
    ID_TIER_D,
    ID_COPY_ALL,
    ID_MERGE_LINES,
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

bool OcrPopupWindow::Init(HINSTANCE hInst, PixelBuffer image, std::function<void()> onClosed) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kOcrPopupClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    image_ = std::move(image);
    onClosed_ = std::move(onClosed);
    ApplyThemeBrushes();

    float dpi = GetWindowDpiScale(nullptr);
    int winW = DipToPx(640, dpi);
    int winH = DipToPx(420, dpi);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST,
        kOcrPopupClass,
        L"LiteSnip OCR 提字结果 (D→B→A 自动回退)",
        WS_OVERLAPPEDWINDOW,
        sx, sy, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    ApplyWin11WindowStyle(hwnd_, dark_, false, true);

    uiFont_ = CreateFontW(-DipToPx(13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Segoe UI");
    monoFont_ = CreateFontW(-DipToPx(15, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");

    auto mkBtn = [&](int id, const wchar_t* text) -> HWND {
        HWND b = CreateWindowExW(0, L"BUTTON", text,
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 80, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        return b;
    };

    btnTierA_  = mkBtn(ID_TIER_A, L"A 系统快识");
    btnTierB_  = mkBtn(ID_TIER_B, L"B 离线PP-OCRv4");
    btnTierD_  = mkBtn(ID_TIER_D, L"D AI视觉");
    btnCopy_   = mkBtn(ID_COPY_ALL, L"复制全文");
    btnMerge_  = mkBtn(ID_MERGE_LINES, L"合并换行");
    btnConfig_ = mkBtn(ID_CONFIG_INI, L"配置API");
    btnClose_  = mkBtn(ID_CLOSE_POPUP, L"关闭");

    editHwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"正在隔离进程识别中...",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 100, 100, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_TEXT)), hInst, nullptr);
    SendMessageW(editHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont_), TRUE);
    SendMessageW(editHwnd_, EM_SETLIMITTEXT, 0, 0);
    SetWindowLongPtrW(editHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    origEditProc_ = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(editHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditSubclassProc)));

    statusHwnd_ = CreateWindowExW(
        0, L"STATIC", L"准备中...",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        0, 0, 100, 22, hwnd_, nullptr, hInst, nullptr);
    SendMessageW(statusHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);

    ++g_ocrPopupCount;
    LayoutControls();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    // Run default configured OCR tier immediately (Auto => A->B->D progressive)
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
    place(btnCopy_,   DipToPx(76, dpi));
    place(btnMerge_,  DipToPx(76, dpi));
    place(btnConfig_, DipToPx(70, dpi));

    int closeW = DipToPx(60, dpi);
    if (btnClose_) MoveWindow(btnClose_, std::max(x, w - pad - closeW), y, closeW, btnH, TRUE);

    int editY = y + btnH + pad;
    int editH = std::max(80, h - editY - statusH - pad * 2);
    if (editHwnd_) MoveWindow(editHwnd_, pad, editY, std::max(100, w - pad * 2), editH, TRUE);
    if (statusHwnd_) MoveWindow(statusHwnd_, pad, editY + editH + DipToPx(6, dpi), std::max(100, w - pad * 2), statusH, TRUE);
}

void OcrPopupWindow::RunTier(OcrTier tier) {
    if (!image_.Valid()) return;
    SetWindowTextW(statusHwnd_, (L"正在隔离进程执行 [" + OcrEngine::TierShortName(tier) + L"] 识别...").c_str());
    UpdateWindow(hwnd_);

    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    opts.tier = tier;
    lastResult_ = OcrEngine::RecognizeIsolated(image_, opts);
    UpdateUiFromResult();
}

void OcrPopupWindow::UpdateUiFromResult() {
    if (lastResult_.success) {
        if (lastResult_.fullText.empty()) {
            SetWindowTextW(editHwnd_, L"");
            SetWindowTextW(statusHwnd_,
                (lastResult_.engineName + L" | 耗时 " + std::to_wstring(lastResult_.elapsedMs) +
                 L" ms | 未检测到文字（可点击上方 D / B / A 切换引擎重试）").c_str());
        } else {
            SetWindowTextW(editHwnd_, lastResult_.fullText.c_str());
            ClipboardUtil::CopyText(lastResult_.fullText, hwnd_);
            wchar_t st[256]{};
            swprintf_s(st, L"%s (%s) | 耗时 %u ms | 共 %zu 字 | 已自动复制到剪贴板 | 子进程零残留",
                lastResult_.engineName.c_str(),
                lastResult_.languageUsed.empty() ? L"default" : lastResult_.languageUsed.c_str(),
                lastResult_.elapsedMs,
                lastResult_.fullText.size());
            SetWindowTextW(statusHwnd_, st);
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
    SettingsStore::EnsureOcrIniTemplate();
    std::wstring ini = SettingsStore::GetIniPath();
    ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + ini + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

LRESULT CALLBACK OcrPopupWindow::EditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<OcrPopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE && self && self->hwnd_) {
            PostMessageW(self->hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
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
    case WM_SIZE:
        LayoutControls();
        return 0;

    case WM_CTLCOLOREDIT:
        if (dark_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(236, 240, 245));
            SetBkColor(hdc, RGB(22, 24, 29));
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        break;

    case WM_CTLCOLORSTATIC:
        if (dark_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(175, 185, 200));
            SetBkColor(hdc, RGB(30, 32, 38));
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
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        if (editHwnd_ && origEditProc_) {
            SetWindowLongPtrW(editHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(origEditProc_));
            origEditProc_ = nullptr;
        }
        if (uiFont_) DeleteObject(uiFont_);
        if (monoFont_) DeleteObject(monoFont_);
        if (bgBrush_) DeleteObject(bgBrush_);
        if (editBrush_) DeleteObject(editBrush_);
        image_.Clear();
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
