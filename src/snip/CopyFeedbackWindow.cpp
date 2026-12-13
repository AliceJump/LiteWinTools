#include "snip/CopyFeedbackWindow.h"
#include "core/Win11Theme.h"
#include <shellapi.h>
#include <algorithm>

namespace lite {

namespace {
constexpr wchar_t kFeedbackClass[] = L"LiteSnip_CopyFeedbackCapsule";
constexpr UINT_PTR kAnimTickTimer = 1;
int g_feedbackCount = 0;
HWND g_activeFeedbackHwnd = nullptr;
} // namespace

int CopyFeedbackWindow::ActiveCount() noexcept {
    return g_feedbackCount;
}

bool CopyFeedbackWindow::Show(
    HINSTANCE hInst,
    std::wstring message,
    std::wstring savedFilePath,
    DWORD holdDurationMs,
    std::function<void()> onClosed) {
    if (message.empty()) return false;
    if (g_activeFeedbackHwnd && IsWindow(g_activeFeedbackHwnd)) {
        DestroyWindow(g_activeFeedbackHwnd);
        g_activeFeedbackHwnd = nullptr;
    }
    auto* w = new CopyFeedbackWindow();
    if (!w->Init(hInst, std::move(message), std::move(savedFilePath), holdDurationMs, std::move(onClosed))) {
        delete w;
        return false;
    }
    return true;
}

bool CopyFeedbackWindow::Init(
    HINSTANCE hInst,
    std::wstring message,
    std::wstring savedFilePath,
    DWORD holdDurationMs,
    std::function<void()> onClosed) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = kFeedbackClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    message_ = std::move(message);
    savedFilePath_ = std::move(savedFilePath);
    holdMs_ = std::max<DWORD>(260, holdDurationMs);
    onClosed_ = std::move(onClosed);
    dark_ = IsSystemDarkMode();

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    RECT workRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) {
        workRc = mi.rcWork;
    }

    float dpi = GetWindowDpiScale(nullptr);
    font_ = CreateFontW(-DipToPx(13.5f, dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");

    int textW = DipToPx(240.0f, dpi);
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
        HGDIOBJ oldF = font_ ? SelectObject(screenDc, font_) : nullptr;
        RECT mrc{ 0, 0, 1200, 100 };
        DrawTextW(screenDc, message_.c_str(), -1, &mrc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        textW = mrc.right - mrc.left;
        if (oldF) SelectObject(screenDc, oldF);
        ReleaseDC(nullptr, screenDc);
    }

    int winW = Clamp(textW + DipToPx(56.0f, dpi), DipToPx(190.0f, dpi), DipToPx(560.0f, dpi));
    int winH = DipToPx(40.0f, dpi);
    int wx = workRc.left + ((workRc.right - workRc.left) - winW) / 2;
    int wy = workRc.top + DipToPx(28.0f, dpi);

    DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED;
    if (savedFilePath_.empty()) {
        exStyle |= WS_EX_TRANSPARENT; // Click-through when pure confirmation toast
    }

    hwnd_ = CreateWindowExW(
        exStyle,
        kFeedbackClass,
        L"",
        WS_POPUP,
        wx, wy, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) {
        if (font_) { DeleteObject(font_); font_ = nullptr; }
        return false;
    }

    currentAlpha_ = 238;
    SetLayeredWindowAttributes(hwnd_, 0, currentAlpha_, LWA_ALPHA);
    ApplyWin11WindowStyle(hwnd_, dark_, false, true);

    startTick_ = GetTickCount64();
    ++g_feedbackCount;
    g_activeFeedbackHwnd = hwnd_;

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kAnimTickTimer, 20, nullptr);
    return true;
}

void CopyFeedbackWindow::RenderGdi(HDC hdc, const RECT& rc) {
    COLORREF bg = dark_
        ? (hovered_ ? RGB(38, 44, 56) : RGB(26, 29, 36))
        : (hovered_ ? RGB(236, 243, 252) : RGB(250, 251, 254));
    COLORREF border = !savedFilePath_.empty()
        ? RGB(76, 194, 255)
        : (dark_ ? RGB(52, 205, 112) : RGB(36, 168, 88));
    COLORREF fg = dark_ ? RGB(242, 246, 252) : RGB(24, 28, 34);

    HBRUSH bgBr = CreateSolidBrush(bg);
    FillRect(hdc, &rc, bgBr);
    DeleteObject(bgBr);

    // Subtle accent left indicator bar + thin border
    RECT bar{ rc.left, rc.top, rc.left + 4, rc.bottom };
    HBRUSH accentBr = CreateSolidBrush(border);
    FillRect(hdc, &bar, accentBr);
    FrameRect(hdc, &rc, accentBr);
    DeleteObject(accentBr);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HGDIOBJ oldF = font_ ? SelectObject(hdc, font_) : nullptr;
    RECT trc{ rc.left + 16, rc.top, rc.right - 12, rc.bottom };
    DrawTextW(hdc, message_.c_str(), -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (oldF) SelectObject(hdc, oldF);
}

LRESULT CALLBACK CopyFeedbackWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    CopyFeedbackWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<CopyFeedbackWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<CopyFeedbackWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CopyFeedbackWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd_, &ps);
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        RenderGdi(hdc, rc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE:
        if (!savedFilePath_.empty() && !hovered_) {
            hovered_ = true;
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd_, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_MOUSELEAVE:
        if (hovered_) {
            hovered_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (!savedFilePath_.empty()) {
            std::wstring selArg = L"/select,\"" + savedFilePath_ + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", selArg.c_str(), nullptr, SW_SHOWNORMAL);
            DestroyWindow(hwnd_);
        }
        return 0;

    case WM_TIMER:
        if (wp == kAnimTickTimer) {
            if (hovered_ && !savedFilePath_.empty()) {
                // Pause fade-out while user hovers the clickable "open file" capsule
                startTick_ = GetTickCount64() - (holdMs_ / 2);
                if (currentAlpha_ != 245) {
                    currentAlpha_ = 245;
                    SetLayeredWindowAttributes(hwnd_, 0, currentAlpha_, LWA_ALPHA);
                }
                return 0;
            }
            ULONGLONG elapsed = GetTickCount64() - startTick_;
            if (elapsed >= holdMs_ + fadeMs_) {
                KillTimer(hwnd_, kAnimTickTimer);
                DestroyWindow(hwnd_);
            } else if (elapsed > holdMs_) {
                float t = static_cast<float>(elapsed - holdMs_) / static_cast<float>(std::max<DWORD>(1, fadeMs_));
                BYTE nextAlpha = static_cast<BYTE>(Clamp(static_cast<int>(238.0f * (1.0f - t)), 0, 238));
                if (nextAlpha != currentAlpha_) {
                    currentAlpha_ = nextAlpha;
                    SetLayeredWindowAttributes(hwnd_, 0, currentAlpha_, LWA_ALPHA);
                }
            }
        }
        return 0;

    case WM_DESTROY: {
        KillTimer(hwnd_, kAnimTickTimer);
        if (font_) { DeleteObject(font_); font_ = nullptr; }
        if (g_activeFeedbackHwnd == hwnd_) g_activeFeedbackHwnd = nullptr;
        --g_feedbackCount;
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
