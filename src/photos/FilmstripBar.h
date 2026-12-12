#pragma once

#include "core/Common.h"
#include "core/D2DContext.h"
#include "core/Win11Theme.h"
#include "photos/FolderScanner.h"
#include <unordered_map>
#include <list>
#include <atomic>
#include <mutex>
#include <thread>
#include <condition_variable>

namespace lite {

constexpr UINT WM_FILMSTRIP_THUMB_READY = WM_APP + 50;

class FilmstripBar {
public:
    FilmstripBar();
    ~FilmstripBar();

    void SetOwnerHwnd(HWND hwnd) noexcept { ownerHwnd_.store(hwnd); }
    void ResetForFolder();
    void InvalidatePath(const std::wstring& path);
    void ReleaseGpuResources();
    void Shutdown();
    void EnsureVisible(int currentIndex, float stripWidth, float dpiScale);

    // Returns index clicked or -1
    int HitTest(PointF pt, const RectF& barRect, int totalCount, float dpiScale) const;
    void ScrollBy(float deltaPx, int totalCount, float stripWidth, float dpiScale);

    void Render(
        D2DContext& ctx,
        const RectF& barRect,
        const FolderScanner& scanner,
        const ThemePalette& pal,
        float dpiScale,
        int hoveredIdx);

private:
    struct ThumbEntry {
        PixelBuffer cpuPixels;
        std::string svgUtf8;
        int svgW = 0;
        int svgH = 0;
        ComPtr<ID2D1Bitmap1> gpuBitmap;
        bool failed = false;
    };

    void WorkerLoop();
    void RequestThumb(const std::wstring& path);
    void EvictIfNeededLocked();

    std::atomic<HWND> ownerHwnd_{ nullptr };
    float scrollX_ = 0.0f;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::list<std::wstring> lruOrder_;
    std::unordered_map<std::wstring, std::pair<ThumbEntry, std::list<std::wstring>::iterator>> cache_;
    std::vector<std::wstring> pendingQueue_;
    bool stop_ = false;
    std::thread worker_;
    static constexpr size_t kMaxCachedThumbs = 64;
};

} // namespace lite
