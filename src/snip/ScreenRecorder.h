#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/FluentUI.h"
#include <atomic>
#include <thread>
#include <future>
#include <functional>

namespace lite {

class ScreenRecorder {
public:
    ScreenRecorder() = default;
    ~ScreenRecorder();

    // Starts recording the given screen rectangle to outputMp4Path; shows floating control bar
    bool Start(
        HINSTANCE hInst,
        const RECT& captureRect,
        const std::wstring& outputMp4Path,
        int fps = 30,
        bool captureCursor = true,
        std::function<void(bool saved, const std::wstring& path)> onFinished = nullptr);

    // Headless synchronous record helper for self-test verification
    static bool RecordHeadless(const RECT& captureRect, const std::wstring& outputMp4Path, int durationMs, int fps = 24);

    void Stop(bool keepFile = true);
    bool IsRecording() const noexcept { return running_.load(); }

private:
    void CaptureThreadProc(std::promise<bool> initReady);
    void CreateBorderWindow(HINSTANCE hInst);
    void DestroyBorderWindow();
    void BuildBarButtons();
    void RenderBar();
    void FinishAndClose(bool keepFile);

    static LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK BorderWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleBarMessage(UINT msg, WPARAM wp, LPARAM lp);

    HWND barHwnd_ = nullptr;
    HWND borderHwnd_ = nullptr;
    D2DContext d2d_;
    std::vector<UIButton> buttons_;
    int hoveredBtn_ = -1;
    int pressedBtn_ = -1;
    bool draggingBar_ = false;
    bool finishing_ = false;
    POINT dragOffset_{};

    RECT captureRect_{};
    std::wstring outputPath_;
    int fps_ = 30;
    bool captureCursor_ = true;

    std::atomic<bool> running_{ false };
    std::atomic<bool> paused_{ false };
    std::atomic<bool> keepFile_{ true };
    std::atomic<uint64_t> framesWritten_{ 0 };
    std::atomic<uint64_t> elapsedMs_{ 0 };
    std::thread worker_;
    std::function<void(bool, const std::wstring&)> onFinished_;
};

} // namespace lite
