#include "photos/FilmstripBar.h"
#include "core/ImageCodec.h"
#include <shlwapi.h>
#include <algorithm>
#include <cmath>

namespace lite {

namespace {
float ItemWidth(float dpi) { return 78.0f * dpi; }
float ItemGap(float dpi) { return 6.0f * dpi; }
float ItemPitch(float dpi) { return ItemWidth(dpi) + ItemGap(dpi); }
} // namespace

FilmstripBar::FilmstripBar() {
    worker_ = std::thread(&FilmstripBar::WorkerLoop, this);
}

FilmstripBar::~FilmstripBar() {
    Shutdown();
}

void FilmstripBar::Shutdown() {
    ownerHwnd_.store(nullptr);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        stop_ = true;
        pendingQueue_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    ResetForFolder();
}

void FilmstripBar::ResetForFolder() {
    std::lock_guard<std::mutex> lk(mutex_);
    cache_.clear();
    lruOrder_.clear();
    pendingQueue_.clear();
    scrollX_ = 0.0f;
}

void FilmstripBar::InvalidatePath(const std::wstring& path) {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = cache_.find(path);
    if (it != cache_.end()) {
        lruOrder_.erase(it->second.second);
        cache_.erase(it);
    }
}

void FilmstripBar::ReleaseGpuResources() {
    std::lock_guard<std::mutex> lk(mutex_);
    // Evict entries that no longer have CPU/SVG source so they re-request cleanly after D2D device lost
    for (auto it = cache_.begin(); it != cache_.end(); ) {
        it->second.first.gpuBitmap.Reset();
        if (!it->second.first.cpuPixels.Valid() && it->second.first.svgUtf8.empty() && !it->second.first.failed) {
            lruOrder_.erase(it->second.second);
            it = cache_.erase(it);
        } else {
            ++it;
        }
    }
}

void FilmstripBar::EnsureVisible(int currentIndex, float stripWidth, float dpiScale) {
    if (currentIndex < 0 || stripWidth <= 0) return;
    float pitch = ItemPitch(dpiScale);
    float itemCenter = currentIndex * pitch + ItemWidth(dpiScale) * 0.5f + 12.0f * dpiScale;
    float targetScroll = itemCenter - stripWidth * 0.5f;
    scrollX_ = std::max(0.0f, targetScroll);
}

void FilmstripBar::ScrollBy(float deltaPx, int totalCount, float stripWidth, float dpiScale) {
    float contentW = totalCount * ItemPitch(dpiScale) + 24.0f * dpiScale;
    float maxScroll = std::max(0.0f, contentW - stripWidth);
    scrollX_ = Clamp(scrollX_ + deltaPx, 0.0f, maxScroll);
}

int FilmstripBar::HitTest(PointF pt, const RectF& barRect, int totalCount, float dpiScale) const {
    if (!barRect.Contains(pt.x, pt.y) || totalCount <= 0) return -1;
    float pitch = ItemPitch(dpiScale);
    float localX = pt.x - barRect.left + scrollX_ - 12.0f * dpiScale;
    if (localX < 0) return -1;
    int idx = static_cast<int>(localX / pitch);
    if (idx < 0 || idx >= totalCount) return -1;
    float inCell = localX - idx * pitch;
    if (inCell <= ItemWidth(dpiScale)) return idx;
    return -1;
}

void FilmstripBar::EvictIfNeededLocked() {
    while (cache_.size() > kMaxCachedThumbs && !lruOrder_.empty()) {
        const std::wstring& oldest = lruOrder_.back();
        cache_.erase(oldest);
        lruOrder_.pop_back();
    }
}

void FilmstripBar::RequestThumb(const std::wstring& path) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (cache_.find(path) != cache_.end()) return;
        if (std::find(pendingQueue_.begin(), pendingQueue_.end(), path) != pendingQueue_.end()) return;
        if (pendingQueue_.size() > 24) pendingQueue_.erase(pendingQueue_.begin());
        pendingQueue_.push_back(path);
    }
    cv_.notify_one();
}

void FilmstripBar::WorkerLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        std::wstring path;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            cv_.wait(lk, [&]() { return stop_ || !pendingQueue_.empty(); });
            if (stop_) break;
            path = std::move(pendingQueue_.back()); // LIFO: prioritize currently visible items
            pendingQueue_.pop_back();
            if (cache_.find(path) != cache_.end()) continue;
        }

        ThumbEntry entry{};
        auto ext = ImageCodec::GetExtensionLower(path);
        if (ext == L".svg") {
            DecodedImage svgDec;
            if (ImageCodec::LoadImageFile(path, svgDec, 120, false) && svgDec.isSvg && !svgDec.svgUtf8.empty()) {
                entry.svgUtf8 = std::move(svgDec.svgUtf8);
                entry.svgW = std::max(1, svgDec.Width());
                entry.svgH = std::max(1, svgDec.Height());
            } else {
                entry.failed = true;
            }
        } else if (!ImageCodec::LoadThumbnail(path, 120, entry.cpuPixels)) {
            entry.failed = true;
        }

        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!stop_) {
                lruOrder_.push_front(path);
                cache_[path] = { std::move(entry), lruOrder_.begin() };
                EvictIfNeededLocked();
            }
        }
        HWND owner = ownerHwnd_.load();
        if (owner && IsWindow(owner)) {
            PostMessageW(owner, WM_FILMSTRIP_THUMB_READY, 0, 0);
        }
    }
}

void FilmstripBar::Render(
    D2DContext& ctx,
    const RectF& barRect,
    const FolderScanner& scanner,
    const ThemePalette& pal,
    float dpiScale,
    int hoveredIdx) {
    auto* dc = ctx.DC();
    if (!dc || barRect.Empty()) return;

    dc->FillRectangle(ToD2D(barRect), ctx.SolidBrush(pal.panelBg.WithAlpha(0.95f)));
    dc->DrawLine(D2D1::Point2F(barRect.left, barRect.top), D2D1::Point2F(barRect.right, barRect.top),
        ctx.SolidBrush(pal.border), 1.0f);

    int total = scanner.Count();
    if (total <= 0) return;

    float pitch = ItemPitch(dpiScale);
    float itemW = ItemWidth(dpiScale);
    float padY = 8.0f * dpiScale;
    float itemH = barRect.Height() - padY * 2;
    float contentW = total * pitch + 24.0f * dpiScale;
    float maxScroll = std::max(0.0f, contentW - barRect.Width());
    scrollX_ = Clamp(scrollX_, 0.0f, maxScroll);

    int firstVis = std::max(0, static_cast<int>(std::floor((scrollX_ - 12.0f * dpiScale) / pitch)) - 1);
    int lastVis = std::min(total - 1, static_cast<int>(std::ceil((scrollX_ + barRect.Width()) / pitch)) + 1);

    dc->PushAxisAlignedClip(ToD2D(barRect), D2D1_ANTIALIAS_MODE_ALIASED);

    for (int i = firstVis; i <= lastVis; ++i) {
        const auto* e = scanner.EntryAt(i);
        if (!e) continue;

        float x = barRect.left + 12.0f * dpiScale + i * pitch - scrollX_;
        RectF tile{ x, barRect.top + padY, x + itemW, barRect.top + padY + itemH };
        bool isCur = (i == scanner.CurrentIndex());
        bool isHov = (i == hoveredIdx);

        auto rr = D2D1::RoundedRect(ToD2D(tile), 6.0f * dpiScale, 6.0f * dpiScale);
        dc->FillRoundedRectangle(rr, ctx.SolidBrush(isCur ? pal.surfaceActive : pal.surfaceBg));

        ComPtr<ID2D1Bitmap1> bmp;
        bool needLoad = false;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = cache_.find(e->path);
            if (it == cache_.end()) {
                needLoad = true;
            } else {
                // Touch LRU
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.second);
                auto& entry = it->second.first;
                if (!entry.failed) {
                    if (!entry.gpuBitmap && entry.cpuPixels.Valid()) {
                        entry.gpuBitmap = ctx.CreateBitmapFromPixels(entry.cpuPixels);
                        entry.cpuPixels.Clear(); // Free CPU copy immediately after GPU upload!
                    } else if (!entry.gpuBitmap && !entry.svgUtf8.empty() && ctx.DC()) {
                        ComPtr<IStream> st;
                        st.Attach(SHCreateMemStream(
                            reinterpret_cast<const BYTE*>(entry.svgUtf8.data()),
                            static_cast<UINT>(entry.svgUtf8.size())));
                        ComPtr<ID2D1SvgDocument> svgDoc;
                        if (st && SUCCEEDED(ctx.DC()->CreateSvgDocument(
                                st.Get(),
                                D2D1::SizeF(static_cast<float>(entry.svgW), static_cast<float>(entry.svgH)),
                                svgDoc.ReleaseAndGetAddressOf())) && svgDoc) {
                            double sc = 120.0 / static_cast<double>(std::max(entry.svgW, entry.svgH));
                            int tw = std::max(1, static_cast<int>(std::lround(entry.svgW * sc)));
                            int th = std::max(1, static_cast<int>(std::lround(entry.svgH * sc)));
                            // Rasterize via a separate offscreen D2D bitmap target directly inside BeginDraw is unsafe;
                            // create compatible render target so we don't nest BeginDraw on main DC!
                            ComPtr<ID2D1BitmapRenderTarget> compatRt;
                            if (SUCCEEDED(ctx.DC()->CreateCompatibleRenderTarget(
                                    D2D1::SizeF(static_cast<float>(tw), static_cast<float>(th)),
                                    compatRt.ReleaseAndGetAddressOf())) && compatRt) {
                                ComPtr<ID2D1DeviceContext5> compatDc5;
                                if (SUCCEEDED(compatRt.As(compatDc5)) && compatDc5) {
                                    compatDc5->BeginDraw();
                                    compatDc5->Clear(D2D1::ColorF(0, 0, 0, 0));
                                    compatDc5->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(sc), static_cast<float>(sc)));
                                    compatDc5->DrawSvgDocument(svgDoc.Get());
                                    if (SUCCEEDED(compatDc5->EndDraw())) {
                                        ComPtr<ID2D1Bitmap> outBmp;
                                        if (SUCCEEDED(compatRt->GetBitmap(outBmp.ReleaseAndGetAddressOf())) && outBmp) {
                                            outBmp.As(entry.gpuBitmap);
                                        }
                                    }
                                }
                            }
                        }
                        entry.svgUtf8.clear();
                        entry.svgUtf8.shrink_to_fit();
                        if (!entry.gpuBitmap) entry.failed = true;
                    }
                    bmp = entry.gpuBitmap;
                }
            }
        }
        if (needLoad) RequestThumb(e->path);

        if (bmp) {
            auto bsz = bmp->GetSize();
            if (bsz.width > 0 && bsz.height > 0) {
                RectF inner = tile.Inflated(-2.5f * dpiScale, -2.5f * dpiScale);
                float scale = std::min(inner.Width() / bsz.width, inner.Height() / bsz.height);
                float dw = bsz.width * scale;
                float dh = bsz.height * scale;
                RectF dst{
                    (inner.left + inner.right - dw) * 0.5f,
                    (inner.top + inner.bottom - dh) * 0.5f,
                    (inner.left + inner.right + dw) * 0.5f,
                    (inner.top + inner.bottom + dh) * 0.5f
                };
                dc->DrawBitmap(bmp.Get(), ToD2D(dst), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
            }
        } else {
            std::wstring extTag = e->extLower;
            if (!extTag.empty() && extTag[0] == L'.') extTag.erase(0, 1);
            ctx.DrawTextSimple(extTag, tile, 11.0f * dpiScale, pal.textSecondary, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        if (isCur) {
            dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.accent), 2.2f * dpiScale);
        } else if (isHov) {
            dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.borderStrong), 1.2f * dpiScale);
        } else {
            dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.border), 1.0f);
        }
    }

    dc->PopAxisAlignedClip();
}

} // namespace lite
