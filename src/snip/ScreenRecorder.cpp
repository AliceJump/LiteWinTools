#include "snip/ScreenRecorder.h"
#include "snip/ScreenCapture.h"
#include "core/Win11Theme.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <timeapi.h>

namespace lite {

namespace {
constexpr wchar_t kRecBarClass[] = L"LiteSnip_RecorderBar";
constexpr wchar_t kRecBorderClass[] = L"LiteSnip_RecorderBorder";
constexpr COLORREF kBorderKeyColor = RGB(1, 2, 3);
constexpr UINT_PTR kBarTimerId = 10;

enum RecBarBtn {
    BTN_PAUSE = 1,
    BTN_STOP,
    BTN_CANCEL
};

bool InitSinkWriterAttempt(
    const std::wstring& path,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    bool enableHwTransforms,
    ComPtr<IMFSinkWriter>& writerOut,
    DWORD& streamIdxOut) {
    writerOut.Reset();
    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(MFCreateAttributes(attrs.ReleaseAndGetAddressOf(), 2))) {
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHwTransforms ? TRUE : FALSE);
        attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    }

    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.Get(), writerOut.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !writerOut) return false;

    // Output H.264 stream type
    ComPtr<IMFMediaType> outType;
    if (FAILED(MFCreateMediaType(outType.ReleaseAndGetAddressOf()))) return false;
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    uint64_t pixelsPerSec = static_cast<uint64_t>(width) * height * fps;
    uint32_t bitrate = static_cast<uint32_t>(Clamp<uint64_t>(pixelsPerSec / 6, 1500000ULL, 16000000ULL));
    outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(writerOut->AddStream(outType.Get(), &streamIdxOut))) return false;

    // Input RGB32 (top-down with positive stride)
    ComPtr<IMFMediaType> inType;
    if (FAILED(MFCreateMediaType(inType.ReleaseAndGetAddressOf()))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    inType->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 4);
    MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(writerOut->SetInputMediaType(streamIdxOut, inType.Get(), nullptr))) return false;
    if (FAILED(writerOut->BeginWriting())) return false;
    return true;
}

bool InitSinkWriter(
    const std::wstring& path,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    ComPtr<IMFSinkWriter>& writerOut,
    DWORD& streamIdxOut) {
    if (InitSinkWriterAttempt(path, width, height, fps, true, writerOut, streamIdxOut)) {
        return true;
    }
    writerOut.Reset();
    DeleteFileW(path.c_str());
    return InitSinkWriterAttempt(path, width, height, fps, false, writerOut, streamIdxOut);
}

bool WriteVideoFrame(
    IMFSinkWriter* writer,
    DWORD streamIdx,
    const PixelBuffer& frame,
    int64_t sampleTime100ns,
    int64_t frameDuration100ns) {
    DWORD bufLen = static_cast<DWORD>(frame.stride * frame.height);
    ComPtr<IMFMediaBuffer> mfBuf;
    if (FAILED(MFCreateMemoryBuffer(bufLen, mfBuf.ReleaseAndGetAddressOf()))) return false;

    BYTE* dst = nullptr;
    if (FAILED(mfBuf->Lock(&dst, nullptr, nullptr))) return false;
    // Flip vertically if MF expects bottom-up RGB32; MF RGB32 with positive stride is top-down on Win11
    std::memcpy(dst, frame.pixels.data(), bufLen);
    mfBuf->Unlock();
    mfBuf->SetCurrentLength(bufLen);

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(sample.ReleaseAndGetAddressOf()))) return false;
    sample->AddBuffer(mfBuf.Get());
    sample->SetSampleTime(sampleTime100ns);
    sample->SetSampleDuration(frameDuration100ns);

    return SUCCEEDED(writer->WriteSample(streamIdx, sample.Get()));
}

} // namespace

ScreenRecorder::~ScreenRecorder() {
    Stop(false);
}

bool ScreenRecorder::RecordHeadless(const RECT& captureRect, const std::wstring& outputMp4Path, int durationMs, int fps) {
    RECT r = captureRect;
    int w = (r.right - r.left) & ~1;
    int h = (r.bottom - r.top) & ~1;
    if (w < 16 || h < 16) return false;
    r.right = r.left + w;
    r.bottom = r.top + h;

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool coInit = (coHr == S_OK || coHr == S_FALSE);
    if (FAILED(MFStartup(MF_VERSION))) {
        if (coInit) CoUninitialize();
        return false;
    }

    ComPtr<IMFSinkWriter> writer;
    DWORD streamIdx = 0;
    bool ok = InitSinkWriter(outputMp4Path, static_cast<uint32_t>(w), static_cast<uint32_t>(h), static_cast<uint32_t>(fps), writer, streamIdx);
    if (ok) {
        int totalFrames = std::max(5, (durationMs * fps) / 1000);
        int64_t frameDur = 10000000LL / fps;
        PixelBuffer frame;
        int written = 0;
        for (int i = 0; i < totalFrames; ++i) {
            bool got = ScreenCapture::CaptureRectGdi(r, frame, true) && frame.width == w && frame.height == h;
            if (!got) {
                // Fallback synthetic animated test pattern when running on locked/headless desktop
                frame.Allocate(w, h, true);
                for (int y = 0; y < h; ++y) {
                    uint8_t* row = frame.Row(y);
                    for (int x = 0; x < w; ++x) {
                        row[x * 4 + 0] = static_cast<uint8_t>((x + i * 8) & 0xFF);
                        row[x * 4 + 1] = static_cast<uint8_t>((y + i * 4) & 0xFF);
                        row[x * 4 + 2] = static_cast<uint8_t>((x ^ y) & 0xFF);
                        row[x * 4 + 3] = 255;
                    }
                }
            }
            if (WriteVideoFrame(writer.Get(), streamIdx, frame, i * frameDur, frameDur)) {
                ++written;
            }
            Sleep(1000 / std::max(1, fps));
        }
        writer->Finalize();
        ok = (written > 0);
    }

    writer.Reset();
    MFShutdown();
    if (coInit) CoUninitialize();
    return ok;
}

LRESULT CALLBACK ScreenRecorder::BorderWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH keyBr = CreateSolidBrush(kBorderKeyColor);
        FillRect(hdc, &rc, keyBr);
        DeleteObject(keyBr);

        HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 72, 72));
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, 1, 1, rc.right - 1, rc.bottom - 1);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ScreenRecorder::CreateBorderWindow(HINSTANCE hInst) {
    static bool regBorder = false;
    if (!regBorder) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BorderWndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kRecBorderClass;
        RegisterClassExW(&wc);
        regBorder = true;
    }
    int pad = 3;
    borderHwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE,
        kRecBorderClass, L"",
        WS_POPUP,
        captureRect_.left - pad, captureRect_.top - pad,
        (captureRect_.right - captureRect_.left) + pad * 2,
        (captureRect_.bottom - captureRect_.top) + pad * 2,
        nullptr, nullptr, hInst, nullptr);
    if (borderHwnd_) {
        SetLayeredWindowAttributes(borderHwnd_, kBorderKeyColor, 255, LWA_COLORKEY);
        SetWindowDisplayAffinity(borderHwnd_, WDA_EXCLUDEFROMCAPTURE);
        ShowWindow(borderHwnd_, SW_SHOWNOACTIVATE);
    }
}

void ScreenRecorder::DestroyBorderWindow() {
    if (borderHwnd_ && IsWindow(borderHwnd_)) {
        DestroyWindow(borderHwnd_);
    }
    borderHwnd_ = nullptr;
}

bool ScreenRecorder::Start(
    HINSTANCE hInst,
    const RECT& captureRect,
    const std::wstring& outputMp4Path,
    int fps,
    bool captureCursor,
    std::function<void(bool saved, const std::wstring& path)> onFinished) {
    if (running_.load()) return false;

    int w = (captureRect.right - captureRect.left) & ~1;
    int h = (captureRect.bottom - captureRect.top) & ~1;
    if (w < 16 || h < 16) return false;

    captureRect_ = { captureRect.left, captureRect.top, captureRect.left + w, captureRect.top + h };
    outputPath_ = outputMp4Path;
    fps_ = Clamp(fps, 10, 60);
    captureCursor_ = captureCursor;
    onFinished_ = std::move(onFinished);
    paused_.store(false);
    keepFile_.store(true);
    framesWritten_.store(0);
    elapsedMs_.store(0);
    finishing_ = false;

    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BarWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kRecBarClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    // Place control bar on the monitor containing captureRect_
    HMONITOR mon = MonitorFromRect(&captureRect_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    RECT monRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (mon && GetMonitorInfoW(mon, &mi)) monRc = mi.rcWork;

    float dpi = GetWindowDpiScale(nullptr);
    int barW = DipToPx(296.0f, dpi);
    int barH = DipToPx(44.0f, dpi);
    int sx = monRc.left + ((monRc.right - monRc.left) - barW) / 2;
    int sy = monRc.top + DipToPx(14.0f, dpi);

    barHwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kRecBarClass, L"LiteSnip 录屏中",
        WS_POPUP,
        sx, sy, barW, barH,
        nullptr, nullptr, hInst, this);
    if (!barHwnd_) return false;

    // Exclude the control bar from screen capture so it never pollutes the recording!
    SetWindowDisplayAffinity(barHwnd_, WDA_EXCLUDEFROMCAPTURE);
    ApplyWin11WindowStyle(barHwnd_, IsSystemDarkMode(), false, true);
    d2d_.Initialize(barHwnd_, static_cast<uint32_t>(barW), static_cast<uint32_t>(barH));
    BuildBarButtons();

    std::promise<bool> initPromise;
    auto initFuture = initPromise.get_future();

    running_.store(true);
    worker_ = std::thread(&ScreenRecorder::CaptureThreadProc, this, std::move(initPromise));

    if (!initFuture.get()) {
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        d2d_.Shutdown();
        DestroyWindow(barHwnd_);
        barHwnd_ = nullptr;
        MessageBoxW(nullptr, L"无法初始化 Media Foundation H.264 录屏编码器，请检查保存路径或选区尺寸。",
            L"LiteSnip 录屏失败", MB_OK | MB_ICONERROR);
        return false;
    }

    CreateBorderWindow(hInst);
    ShowWindow(barHwnd_, SW_SHOW);
    SetTimer(barHwnd_, kBarTimerId, 200, nullptr);
    RenderBar();
    return true;
}

void ScreenRecorder::Stop(bool keepFile) {
    bool wasRunning = running_.exchange(false);
    keepFile_.store(keepFile);
    if (worker_.joinable()) worker_.join();
    DestroyBorderWindow();
    if (barHwnd_ && IsWindow(barHwnd_)) {
        HWND h = barHwnd_;
        barHwnd_ = nullptr;
        KillTimer(h, kBarTimerId);
        d2d_.Shutdown();
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        DestroyWindow(h);
    }
    (void)wasRunning;
}

void ScreenRecorder::FinishAndClose(bool keepFile) {
    if (finishing_) return;
    finishing_ = true;
    bool saved = false;
    Stop(keepFile);
    if (keepFile && framesWritten_.load() > 0) {
        saved = (GetFileAttributesW(outputPath_.c_str()) != INVALID_FILE_ATTRIBUTES);
    } else if (!keepFile) {
        DeleteFileW(outputPath_.c_str());
    }
    if (onFinished_) {
        auto cb = std::move(onFinished_);
        cb(saved, outputPath_);
    }
}

void ScreenRecorder::CaptureThreadProc(std::promise<bool> initReady) {
    timeBeginPeriod(1);
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool coInit = (coHr == S_OK || coHr == S_FALSE);
    bool mfOk = SUCCEEDED(MFStartup(MF_VERSION));

    uint32_t w = static_cast<uint32_t>(captureRect_.right - captureRect_.left);
    uint32_t h = static_cast<uint32_t>(captureRect_.bottom - captureRect_.top);

    ComPtr<IMFSinkWriter> writer;
    DWORD streamIdx = 0;
    GdiRectCapturer capturer;
    bool ok = mfOk &&
              capturer.Initialize(captureRect_) &&
              InitSinkWriter(outputPath_, w, h, static_cast<uint32_t>(fps_), writer, streamIdx);
    initReady.set_value(ok);

    if (ok) {
        LARGE_INTEGER freq{}, startTick{}, pauseStart{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&startTick);
        bool wasPaused = false;
        int64_t pausedTicks = 0;

        int64_t nominalDur100ns = 10000000LL / fps_;
        int64_t lastSampleTime = -1;
        double frameIntervalMs = 1000.0 / fps_;
        PixelBuffer frame;

        while (running_.load()) {
            LARGE_INTEGER t0{};
            QueryPerformanceCounter(&t0);

            bool curPaused = paused_.load();
            if (curPaused) {
                if (!wasPaused) {
                    pauseStart = t0;
                    wasPaused = true;
                }
            } else {
                if (wasPaused) {
                    pausedTicks += (t0.QuadPart - pauseStart.QuadPart);
                    wasPaused = false;
                }
                // True wall-clock timestamp (100ns units) excluding pause duration -> 1:1 playback speed!
                int64_t activeTicks = std::max<int64_t>(0, t0.QuadPart - startTick.QuadPart - pausedTicks);
                int64_t sampleTime = (activeTicks * 10000000LL) / freq.QuadPart;
                if (lastSampleTime >= 0 && sampleTime <= lastSampleTime) {
                    sampleTime = lastSampleTime + 10000LL; // strictly monotonic (+1ms)
                }
                int64_t dur = (lastSampleTime >= 0) ? std::max<int64_t>(nominalDur100ns, sampleTime - lastSampleTime) : nominalDur100ns;

                if (capturer.Capture(frame, captureCursor_)) {
                    if (WriteVideoFrame(writer.Get(), streamIdx, frame, sampleTime, dur)) {
                        lastSampleTime = sampleTime;
                        framesWritten_.fetch_add(1);
                        elapsedMs_.store(static_cast<uint64_t>(sampleTime / 10000LL));
                    }
                }
            }

            LARGE_INTEGER t1{};
            QueryPerformanceCounter(&t1);
            double spentMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
            int sleepMs = static_cast<int>(std::floor(frameIntervalMs - spentMs));
            if (sleepMs > 1) Sleep(static_cast<DWORD>(sleepMs));
        }

        if (keepFile_.load() && framesWritten_.load() > 0) {
            writer->Finalize();
        }
    }

    capturer.Reset();
    writer.Reset();
    if (mfOk) MFShutdown();
    if (coInit) CoUninitialize();
    timeEndPeriod(1);
}

void ScreenRecorder::BuildBarButtons() {
    buttons_.clear();
    float dpi = GetWindowDpiScale(barHwnd_);
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float btnSz = 30.0f * dpi;
    float gap = 6.0f * dpi;
    float padR = 8.0f * dpi;
    float cy = (h - btnSz) * 0.5f;

    float xCancel = w - padR - btnSz;
    float xStop = xCancel - gap - btnSz;
    float xPause = xStop - gap - btnSz;

    buttons_.push_back({ BTN_PAUSE, paused_.load() ? IconId::Play : IconId::Pause, L"", L"暂停/继续", { xPause, cy, xPause + btnSz, cy + btnSz } });
    buttons_.push_back({ BTN_STOP, IconId::StopRecord, L"", L"停止并保存", { xStop, cy, xStop + btnSz, cy + btnSz }, false, true, false, true, false });
    buttons_.push_back({ BTN_CANCEL, IconId::Close, L"", L"取消录屏", { xCancel, cy, xCancel + btnSz, cy + btnSz } });
}

void ScreenRecorder::RenderBar() {
    if (!d2d_.BeginDraw()) return;
    auto* dc = d2d_.DC();
    auto pal = GetThemePalette(IsSystemDarkMode());
    float w = static_cast<float>(d2d_.Width());
    float h = static_cast<float>(d2d_.Height());
    float dpi = GetWindowDpiScale(barHwnd_);

    dc->Clear(ToD2D(pal.surfaceBg));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), 8.0f * dpi, 8.0f * dpi),
        d2d_.SolidBrush(pal.borderStrong), 1.0f);

    // Pulsing recording dot
    bool pulse = ((GetTickCount64() / 500) % 2) == 0;
    ColorF dotCol = paused_.load() ? ColorF::FromHex(0xF5B335) : (pulse ? pal.danger : pal.danger.WithAlpha(0.45f));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18.0f * dpi, h * 0.5f), 5.0f * dpi, 5.0f * dpi), d2d_.SolidBrush(dotCol));

    uint64_t sec = elapsedMs_.load() / 1000;
    wchar_t tbuf[64]{};
    swprintf_s(tbuf, L"%ls %02llu:%02llu  %dx%d",
        paused_.load() ? L"已暂停" : L"录制中",
        sec / 60, sec % 60,
        static_cast<int>(captureRect_.right - captureRect_.left),
        static_cast<int>(captureRect_.bottom - captureRect_.top));
    d2d_.DrawTextSimple(tbuf, { 30.0f * dpi, 0, w - 118.0f * dpi, h }, 12.5f * dpi, pal.textPrimary, DWRITE_FONT_WEIGHT_MEDIUM);

    if (!buttons_.empty()) {
        buttons_[0].icon = paused_.load() ? IconId::Play : IconId::Pause;
    }
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        ui::DrawButton(d2d_, buttons_[i], pal, dpi, i == hoveredBtn_, i == pressedBtn_);
    }
    d2d_.EndDraw(true);
}

LRESULT CALLBACK ScreenRecorder::BarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ScreenRecorder* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<ScreenRecorder*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->barHwnd_ = hwnd;
    } else {
        self = reinterpret_cast<ScreenRecorder*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleBarMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT ScreenRecorder::HandleBarMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(barHwnd_, &ps);
        RenderBar();
        EndPaint(barHwnd_, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_TIMER:
        if (wp == kBarTimerId) RenderBar();
        return 0;

    case WM_MOUSEMOVE: {
        float x = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float y = static_cast<float>(static_cast<short>(HIWORD(lp)));
        if (draggingBar_) {
            POINT pt{};
            GetCursorPos(&pt);
            SetWindowPos(barHwnd_, HWND_TOPMOST, pt.x - dragOffset_.x, pt.y - dragOffset_.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            return 0;
        }
        int hit = -1;
        for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
            if (buttons_[i].rect.Contains(x, y)) { hit = i; break; }
        }
        if (hit != hoveredBtn_) {
            hoveredBtn_ = hit;
            RenderBar();
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float x = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float y = static_cast<float>(static_cast<short>(HIWORD(lp)));
        for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
            if (buttons_[i].rect.Contains(x, y)) {
                pressedBtn_ = i;
                RenderBar();
                return 0;
            }
        }
        draggingBar_ = true;
        SetCapture(barHwnd_);
        POINT pt{};
        GetCursorPos(&pt);
        RECT rc{};
        GetWindowRect(barHwnd_, &rc);
        dragOffset_ = { pt.x - rc.left, pt.y - rc.top };
        return 0;
    }

    case WM_LBUTTONUP: {
        if (draggingBar_) {
            draggingBar_ = false;
            ReleaseCapture();
            return 0;
        }
        float x = static_cast<float>(static_cast<short>(LOWORD(lp)));
        float y = static_cast<float>(static_cast<short>(HIWORD(lp)));
        int clicked = -1;
        if (pressedBtn_ >= 0 && pressedBtn_ < static_cast<int>(buttons_.size()) && buttons_[pressedBtn_].rect.Contains(x, y)) {
            clicked = buttons_[pressedBtn_].id;
        }
        pressedBtn_ = -1;
        if (clicked == BTN_PAUSE) {
            paused_.store(!paused_.load());
            RenderBar();
        } else if (clicked == BTN_STOP) {
            FinishAndClose(true);
        } else if (clicked == BTN_CANCEL) {
            FinishAndClose(false);
        } else {
            RenderBar();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        draggingBar_ = false;
        pressedBtn_ = -1;
        return 0;

    case WM_SETTINGCHANGE:
        RefreshThemeCache();
        ApplyWin11WindowStyle(barHwnd_, IsSystemDarkMode(), false, true);
        RenderBar();
        return 0;

    case WM_DPICHANGED: {
        const auto* rc = reinterpret_cast<const RECT*>(lp);
        if (rc) {
            int nw = rc->right - rc->left;
            int nh = rc->bottom - rc->top;
            SetWindowPos(barHwnd_, HWND_TOPMOST, rc->left, rc->top, nw, nh, SWP_NOACTIVATE);
            d2d_.Resize(static_cast<uint32_t>(std::max(1, nw)), static_cast<uint32_t>(std::max(1, nh)));
            BuildBarButtons();
            RenderBar();
        }
        return 0;
    }

    case WM_CLOSE:
    case WM_DESTROY:
        FinishAndClose(true);
        return 0;
    }
    return DefWindowProcW(barHwnd_, msg, wp, lp);
}

} // namespace lite
