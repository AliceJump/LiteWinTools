#include "snip/Annotations.h"
#include <d2d1effects.h>
#include <cmath>

namespace lite {

RectF AnnotationItem::BoundingBox() const {
    if (type == AnnotationTool::Pen || type == AnnotationTool::Highlighter || type == AnnotationTool::MosaicBrush) {
        if (points.empty()) return { p0.x, p0.y, p0.x, p0.y };
        RectF r{ points[0].x, points[0].y, points[0].x, points[0].y };
        for (const auto& pt : points) {
            r.left = std::min(r.left, pt.x);
            r.top = std::min(r.top, pt.y);
            r.right = std::max(r.right, pt.x);
            r.bottom = std::max(r.bottom, pt.y);
        }
        float pad = (type == AnnotationTool::MosaicBrush)
            ? std::max(10.0f, strokeWidth * 3.2f)
            : ((type == AnnotationTool::Highlighter) ? std::max(7.0f, strokeWidth * 2.25f) : strokeWidth);
        return r.Inflated(pad, pad);
    }
    if (type == AnnotationTool::Step) {
        float rad = std::max(14.0f, strokeWidth * 4.5f);
        return { p0.x - rad, p0.y - rad, p0.x + rad, p0.y + rad };
    }
    if (type == AnnotationTool::Text) {
        if (measuredW > 1.0f && measuredH > 1.0f) {
            return { p0.x - 6.0f, p0.y - 3.0f, p0.x + measuredW + 8.0f, p0.y + measuredH + 4.0f };
        }
        float w = 0.0f;
        for (wchar_t ch : text) w += (ch > 0x7F) ? (fontSize * 1.05f) : (fontSize * 0.62f);
        w = std::max(48.0f, w + 16.0f);
        float h = std::max(fontSize * 1.5f, 30.0f);
        return { p0.x - 6.0f, p0.y - 3.0f, p0.x + w, p0.y + h };
    }
    return RectF{ p0.x, p0.y, p1.x, p1.y }.Normalized();
}

void AnnotationItem::Translate(float dx, float dy) {
    p0.x += dx; p0.y += dy;
    p1.x += dx; p1.y += dy;
    for (auto& pt : points) {
        pt.x += dx;
        pt.y += dy;
    }
}

void AnnotationStore::PushUndoSnapshot() {
    undoHistory_.push_back(items_);
    if (undoHistory_.size() > 100) {
        undoHistory_.erase(undoHistory_.begin());
    }
    redoHistory_.clear();
}

void AnnotationStore::Add(AnnotationItem item) {
    PushUndoSnapshot();
    items_.push_back(std::move(item));
}

bool AnnotationStore::Undo() {
    if (undoHistory_.empty()) return false;
    redoHistory_.push_back(std::move(items_));
    items_ = std::move(undoHistory_.back());
    undoHistory_.pop_back();
    return true;
}

bool AnnotationStore::Redo() {
    if (redoHistory_.empty()) return false;
    undoHistory_.push_back(std::move(items_));
    items_ = std::move(redoHistory_.back());
    redoHistory_.pop_back();
    return true;
}

void AnnotationStore::Clear() {
    items_.clear();
    undoHistory_.clear();
    redoHistory_.clear();
}

int AnnotationStore::NextStepNumber() const {
    int mx = 0;
    for (const auto& it : items_) {
        if (it.type == AnnotationTool::Step) mx = std::max(mx, it.stepNumber);
    }
    return mx + 1;
}

namespace {
float DistPointToSegment(PointF p, PointF a, PointF b) {
    float vx = b.x - a.x, vy = b.y - a.y;
    float len2 = vx * vx + vy * vy;
    if (len2 < 1e-4f) return std::hypot(p.x - a.x, p.y - a.y);
    float t = Clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / len2, 0.0f, 1.0f);
    return std::hypot(p.x - (a.x + t * vx), p.y - (a.y + t * vy));
}
} // namespace

int AnnotationStore::HitTest(PointF imgPt, float tolerance) const {
    for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
        const auto& it = items_[i];
        float tol = std::max(tolerance, it.strokeWidth * 0.75f + 4.0f);
        RectF bb = it.BoundingBox().Inflated(tol, tol);
        if (!bb.Contains(imgPt.x, imgPt.y)) continue;

        if (it.type == AnnotationTool::Line || it.type == AnnotationTool::Arrow) {
            if (DistPointToSegment(imgPt, it.p0, it.p1) <= tol + 4.0f) return i;
            continue;
        }
        if (it.type == AnnotationTool::Pen || it.type == AnnotationTool::Highlighter || it.type == AnnotationTool::MosaicBrush) {
            float strokeTol = (it.type == AnnotationTool::MosaicBrush)
                ? std::max(tol, std::max(10.0f, it.strokeWidth * 3.2f))
                : ((it.type == AnnotationTool::Highlighter) ? std::max(tol, it.strokeWidth * 2.5f) : tol);
            if (it.points.size() == 1) {
                if (std::hypot(imgPt.x - it.points[0].x, imgPt.y - it.points[0].y) <= strokeTol) return i;
            }
            for (size_t k = 1; k < it.points.size(); ++k) {
                if (DistPointToSegment(imgPt, it.points[k - 1], it.points[k]) <= strokeTol) return i;
            }
            continue;
        }
        if (it.type == AnnotationTool::Rect && !it.filled) {
            RectF nr = RectF{ it.p0.x, it.p0.y, it.p1.x, it.p1.y }.Normalized();
            RectF inner = nr.Inflated(-tol, -tol);
            if (inner.Empty() || !inner.Contains(imgPt.x, imgPt.y)) return i;
            continue;
        }
        if (it.type == AnnotationTool::Ellipse && !it.filled) {
            RectF nr = RectF{ it.p0.x, it.p0.y, it.p1.x, it.p1.y }.Normalized();
            float rx = std::max(1.0f, nr.Width() * 0.5f);
            float ry = std::max(1.0f, nr.Height() * 0.5f);
            float cx = (nr.left + nr.right) * 0.5f;
            float cy = (nr.top + nr.bottom) * 0.5f;
            float nx = (imgPt.x - cx) / rx;
            float ny = (imgPt.y - cy) / ry;
            float d = std::hypot(nx, ny);
            float rimTol = tol / std::min(rx, ry);
            if (std::fabs(d - 1.0f) <= std::max(0.18f, rimTol)) return i;
            continue;
        }
        return i;
    }
    return -1;
}

bool AnnotationStore::DeleteAt(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return false;
    PushUndoSnapshot();
    items_.erase(items_.begin() + index);
    return true;
}

namespace {

void RenderMosaicRect(D2DContext& ctx, const RectF& rect, const PixelBuffer& src, int blockSz) {
    if (!src.Valid() || rect.Empty()) return;
    auto* dc = ctx.DC();
    blockSz = Clamp(blockSz, 6, 48);
    int x0 = std::max(0, static_cast<int>(std::floor(rect.left)));
    int y0 = std::max(0, static_cast<int>(std::floor(rect.top)));
    int x1 = std::min(src.width, static_cast<int>(std::ceil(rect.right)));
    int y1 = std::min(src.height, static_cast<int>(std::ceil(rect.bottom)));
    if (x1 <= x0 || y1 <= y0) return;

    dc->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (int by = y0; by < y1; by += blockSz) {
        int byEnd = std::min(y1, by + blockSz);
        for (int bx = x0; bx < x1; bx += blockSz) {
            int bxEnd = std::min(x1, bx + blockSz);
            uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = by; y < byEnd; ++y) {
                const uint8_t* row = src.Row(y);
                for (int x = bx; x < bxEnd; ++x) {
                    const uint8_t* p = row + x * 4;
                    sb += p[0]; sg += p[1]; sr += p[2];
                    ++cnt;
                }
            }
            if (cnt > 0) {
                ColorF avg = ColorF::FromRGBA(
                    static_cast<uint8_t>(sr / cnt),
                    static_cast<uint8_t>(sg / cnt),
                    static_cast<uint8_t>(sb / cnt), 255);
                dc->FillRectangle(D2D1::RectF(
                    static_cast<float>(bx), static_cast<float>(by),
                    static_cast<float>(bxEnd), static_cast<float>(byEnd)),
                    ctx.SolidBrush(avg));
            }
        }
    }
    dc->PopAxisAlignedClip();
}

void RenderBlurRect(D2DContext& ctx, const RectF& rect, ID2D1Bitmap1* srcBmp, float stdDev) {
    if (!srcBmp || rect.Empty()) return;
    auto* dc = ctx.DC();
    float sd = Clamp(stdDev, 4.0f, 32.0f);
    auto bsz = srcBmp->GetSize();

    // Crop source to padded local patch BEFORE GaussianBlur so WARP doesn't blur the entire 4K desktop!
    float pad = sd * 3.0f;
    D2D1_VECTOR_4F cropVec = D2D1::Vector4F(
        Clamp(rect.left - pad, 0.0f, bsz.width),
        Clamp(rect.top - pad, 0.0f, bsz.height),
        Clamp(rect.right + pad, 0.0f, bsz.width),
        Clamp(rect.bottom + pad, 0.0f, bsz.height));
    if (cropVec.z <= cropVec.x || cropVec.w <= cropVec.y) return;

    ComPtr<ID2D1Effect> cropFx;
    ComPtr<ID2D1Effect> blur;
    if (FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.ReleaseAndGetAddressOf())) || !blur) return;
    if (SUCCEEDED(dc->CreateEffect(CLSID_D2D1Crop, cropFx.ReleaseAndGetAddressOf())) && cropFx) {
        cropFx->SetInput(0, srcBmp);
        cropFx->SetValue(D2D1_CROP_PROP_RECT, cropVec);
        blur->SetInputEffect(0, cropFx.Get());
    } else {
        blur->SetInput(0, srcBmp);
    }
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sd);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

    dc->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc->DrawImage(blur.Get(), D2D1::Point2F(0, 0), D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    dc->PopAxisAlignedClip();
}

void RenderMosaicBrushStroke(D2DContext& ctx, const std::vector<PointF>& pts, float strokeWidth, const PixelBuffer& src) {
    if (!src.Valid() || pts.empty()) return;
    auto* dc = ctx.DC();
    float radius = std::max(10.0f, strokeWidth * 3.2f);
    int blockSz = Clamp(static_cast<int>(strokeWidth * 2.2f) + 6, 8, 36);

    RectF bb{ pts[0].x, pts[0].y, pts[0].x, pts[0].y };
    for (const auto& p : pts) {
        bb.left = std::min(bb.left, p.x);
        bb.top = std::min(bb.top, p.y);
        bb.right = std::max(bb.right, p.x);
        bb.bottom = std::max(bb.bottom, p.y);
    }
    bb = bb.Inflated(radius + static_cast<float>(blockSz), radius + static_cast<float>(blockSz));

    int x0 = std::max(0, (static_cast<int>(std::floor(bb.left)) / blockSz) * blockSz);
    int y0 = std::max(0, (static_cast<int>(std::floor(bb.top)) / blockSz) * blockSz);
    int x1 = std::min(src.width, static_cast<int>(std::ceil(bb.right)));
    int y1 = std::min(src.height, static_cast<int>(std::ceil(bb.bottom)));
    if (x1 <= x0 || y1 <= y0) return;

    float hitRad = radius + blockSz * 0.42f;
    for (int by = y0; by < y1; by += blockSz) {
        int byEnd = std::min(src.height, by + blockSz);
        float cy = (by + byEnd) * 0.5f;
        for (int bx = x0; bx < x1; bx += blockSz) {
            int bxEnd = std::min(src.width, bx + blockSz);
            float cx = (bx + bxEnd) * 0.5f;

            bool hit = false;
            if (pts.size() == 1) {
                hit = (std::hypot(cx - pts[0].x, cy - pts[0].y) <= hitRad);
            } else {
                for (size_t k = 1; k < pts.size(); ++k) {
                    if (DistPointToSegment({ cx, cy }, pts[k - 1], pts[k]) <= hitRad) {
                        hit = true;
                        break;
                    }
                }
            }
            if (!hit) continue;

            uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = by; y < byEnd; ++y) {
                const uint8_t* row = src.Row(y);
                for (int x = bx; x < bxEnd; ++x) {
                    const uint8_t* p = row + x * 4;
                    sb += p[0]; sg += p[1]; sr += p[2];
                    ++cnt;
                }
            }
            if (cnt > 0) {
                ColorF avg = ColorF::FromRGBA(
                    static_cast<uint8_t>(sr / cnt),
                    static_cast<uint8_t>(sg / cnt),
                    static_cast<uint8_t>(sb / cnt), 255);
                dc->FillRectangle(D2D1::RectF(
                    static_cast<float>(bx), static_cast<float>(by),
                    static_cast<float>(bxEnd), static_cast<float>(byEnd)),
                    ctx.SolidBrush(avg));
            }
        }
    }
}

} // namespace

void AnnotationStore::RenderItem(
    D2DContext& ctx,
    const AnnotationItem& item,
    const PixelBuffer& sourcePixels,
    ID2D1Bitmap1* sourceBitmap,
    bool selected) {
    auto* dc = ctx.DC();
    if (!dc) return;

    auto* roundStyle = ctx.RoundSolidStroke();
    RectF nr = RectF{ item.p0.x, item.p0.y, item.p1.x, item.p1.y }.Normalized();

    switch (item.type) {
    case AnnotationTool::Rect: {
        auto rr = D2D1::RoundedRect(ToD2D(nr), 3.0f, 3.0f);
        if (item.filled) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(item.color.WithAlpha(0.25f)));
        }
        dc->DrawRoundedRectangle(rr, ctx.SolidBrush(item.color), item.strokeWidth, roundStyle);
        break;
    }
    case AnnotationTool::Ellipse: {
        D2D1_ELLIPSE el = D2D1::Ellipse(
            D2D1::Point2F((nr.left + nr.right) * 0.5f, (nr.top + nr.bottom) * 0.5f),
            nr.Width() * 0.5f, nr.Height() * 0.5f);
        if (item.filled) {
            dc->FillEllipse(el, ctx.SolidBrush(item.color.WithAlpha(0.25f)));
        }
        dc->DrawEllipse(el, ctx.SolidBrush(item.color), item.strokeWidth, roundStyle);
        break;
    }
    case AnnotationTool::Line:
        dc->DrawLine(ToD2D(item.p0), ToD2D(item.p1), ctx.SolidBrush(item.color), item.strokeWidth, roundStyle);
        break;

    case AnnotationTool::Arrow: {
        float dx = item.p1.x - item.p0.x;
        float dy = item.p1.y - item.p0.y;
        float len = std::hypot(dx, dy);
        if (len < 2.0f) break;
        float ux = dx / len;
        float uy = dy / len;
        float headLen = Clamp(item.strokeWidth * 4.2f, 12.0f, std::min(34.0f, len * 0.45f));
        float headW = headLen * 0.58f;
        PointF shaftEnd{ item.p1.x - ux * headLen * 0.72f, item.p1.y - uy * headLen * 0.72f };
        dc->DrawLine(ToD2D(item.p0), ToD2D(shaftEnd), ctx.SolidBrush(item.color), item.strokeWidth, roundStyle);

        PointF base{ item.p1.x - ux * headLen, item.p1.y - uy * headLen };
        PointF left{ base.x - uy * headW, base.y + ux * headW };
        PointF right{ base.x + uy * headW, base.y - ux * headW };

        ComPtr<ID2D1PathGeometry> pg;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
            sink->BeginFigure(ToD2D(item.p1), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(ToD2D(left));
            sink->AddLine(ToD2D(shaftEnd));
            sink->AddLine(ToD2D(right));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            dc->FillGeometry(pg.Get(), ctx.SolidBrush(item.color));
        }
        break;
    }

    case AnnotationTool::Pen:
    case AnnotationTool::Highlighter: {
        if (item.points.size() < 2) break;
        ComPtr<ID2D1PathGeometry> pg;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
            sink->BeginFigure(ToD2D(item.points[0]), D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i + 1 < item.points.size(); ++i) {
                D2D1_POINT_2F mid = D2D1::Point2F(
                    (item.points[i].x + item.points[i + 1].x) * 0.5f,
                    (item.points[i].y + item.points[i + 1].y) * 0.5f);
                sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(ToD2D(item.points[i]), mid));
            }
            sink->AddLine(ToD2D(item.points.back()));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();

            ColorF col = (item.type == AnnotationTool::Highlighter) ? item.color.WithAlpha(0.38f) : item.color;
            float w = (item.type == AnnotationTool::Highlighter) ? std::max(14.0f, item.strokeWidth * 4.5f) : item.strokeWidth;
            dc->DrawGeometry(pg.Get(), ctx.SolidBrush(col), w, roundStyle);
        }
        break;
    }

    case AnnotationTool::Mosaic:
        RenderMosaicRect(ctx, nr, sourcePixels, static_cast<int>(item.strokeWidth * 3.5f) + 4);
        break;

    case AnnotationTool::MosaicBrush:
        RenderMosaicBrushStroke(ctx, item.points, item.strokeWidth, sourcePixels);
        break;

    case AnnotationTool::Blur:
        RenderBlurRect(ctx, nr, sourceBitmap, item.strokeWidth * 3.0f + 5.0f);
        break;

    case AnnotationTool::Redact:
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(nr), 2.0f, 2.0f),
            ctx.SolidBrush(ColorF::FromHex(0x101014, 1.0f)));
        break;

    case AnnotationTool::Text: {
        if (item.text.empty()) break;
        PointF sz = (item.measuredW > 1.0f && item.measuredH > 1.0f)
            ? PointF{ item.measuredW, item.measuredH }
            : ctx.MeasureText(item.text, item.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1600.0f);
        RectF bg{ item.p0.x - 6.0f, item.p0.y - 3.0f, item.p0.x + sz.x + 8.0f, item.p0.y + sz.y + 4.0f };
        // Subtle dark/light backdrop behind text for legibility on any screenshot
        float lum = 0.299f * item.color.r + 0.587f * item.color.g + 0.114f * item.color.b;
        ColorF pillBg = (lum > 0.45f) ? ColorF{ 0.08f, 0.08f, 0.10f, 0.62f } : ColorF{ 1.0f, 1.0f, 1.0f, 0.72f };
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(bg), 5.0f, 5.0f), ctx.SolidBrush(pillBg));

        auto* fmt = ctx.GetCachedTextFormat(item.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt) {
            RectF tr{ item.p0.x, item.p0.y, item.p0.x + sz.x + 12.0f, item.p0.y + sz.y + 8.0f };
            dc->DrawText(item.text.data(), static_cast<UINT32>(item.text.size()), fmt,
                ToD2D(tr), ctx.SolidBrush(item.color));
        }
        break;
    }

    case AnnotationTool::Step: {
        float rad = std::max(14.0f, item.strokeWidth * 4.5f);
        D2D1_ELLIPSE el = D2D1::Ellipse(ToD2D(item.p0), rad, rad);
        dc->FillEllipse(el, ctx.SolidBrush(item.color));
        dc->DrawEllipse(el, ctx.SolidBrush(ColorF::FromHex(0xFFFFFF, 0.92f)), 2.0f);
        std::wstring num = std::to_wstring(item.stepNumber);
        RectF tr{ item.p0.x - rad, item.p0.y - rad, item.p0.x + rad, item.p0.y + rad };
        ctx.DrawTextSimple(num, tr, rad * 1.15f, ColorF::FromHex(0xFFFFFF),
            DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        break;
    }

    default:
        break;
    }

    if (selected) {
        RectF bb = item.BoundingBox().Inflated(4.0f, 4.0f);
        dc->DrawRectangle(ToD2D(bb), ctx.SolidBrush(ColorF::FromHex(0x4CC2FF, 0.95f)), 1.5f);
    }
}

bool AnnotationStore::BakeComposite(
    D2DContext& ctx,
    const PixelBuffer& sourcePixels,
    const RectF& cropRect,
    const std::vector<AnnotationItem>& items,
    const std::vector<PointF>& lassoPoly,
    bool beautifyShadow,
    PixelBuffer& outStraightAlpha) {
    if (!sourcePixels.Valid() || !ctx.IsValid()) return false;
    RectF cr = cropRect.Normalized();
    int cx = Clamp(static_cast<int>(std::floor(cr.left)), 0, sourcePixels.width);
    int cy = Clamp(static_cast<int>(std::floor(cr.top)), 0, sourcePixels.height);
    int cw = Clamp(static_cast<int>(std::ceil(cr.right)) - cx, 1, sourcePixels.width - cx);
    int ch = Clamp(static_cast<int>(std::ceil(cr.bottom)) - cy, 1, sourcePixels.height - cy);

    auto srcBmp = ctx.CreateBitmapFromPixels(sourcePixels);
    if (!srcBmp) return false;

    // Step 1: Render cropped image + annotations (with optional lasso clip)
    PixelBuffer innerImg;
    bool ok = ctx.RenderOffscreen(cw, ch, [&](ID2D1DeviceContext5* dc) {
        ComPtr<ID2D1Layer> lassoLayer;
        bool useLasso = (lassoPoly.size() >= 3);
        if (useLasso) {
            ComPtr<ID2D1PathGeometry> pg;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(pg->Open(sink.ReleaseAndGetAddressOf()))) {
                sink->SetFillMode(D2D1_FILL_MODE_WINDING);
                sink->BeginFigure(D2D1::Point2F(lassoPoly[0].x - cx, lassoPoly[0].y - cy), D2D1_FIGURE_BEGIN_FILLED);
                for (size_t i = 1; i < lassoPoly.size(); ++i) {
                    sink->AddLine(D2D1::Point2F(lassoPoly[i].x - cx, lassoPoly[i].y - cy));
                }
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                dc->CreateLayer(lassoLayer.ReleaseAndGetAddressOf());
                D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
                    D2D1::InfiniteRect(), pg.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                dc->PushLayer(lp, lassoLayer.Get());
            } else {
                useLasso = false;
            }
        }

        dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(-cx), static_cast<float>(-cy)));
        dc->DrawBitmap(srcBmp.Get(),
            D2D1::RectF(0, 0, static_cast<float>(sourcePixels.width), static_cast<float>(sourcePixels.height)),
            1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);

        for (const auto& it : items) {
            RenderItem(ctx, it, sourcePixels, srcBmp.Get(), false);
        }

        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (useLasso) dc->PopLayer();
    }, innerImg);

    if (!ok) return false;
    if (!beautifyShadow) {
        outStraightAlpha = std::move(innerImg);
        return true;
    }

    // Step 2: Apply polished rounded-corner + drop shadow + subtle Win11 gradient backdrop
    int pad = Clamp(std::min(cw, ch) / 14, 24, 56);
    int outW = cw + pad * 2;
    int outH = ch + pad * 2;
    float cornerR = 12.0f;

    auto innerBmp = ctx.CreateBitmapFromPixels(innerImg);
    if (!innerBmp) {
        outStraightAlpha = std::move(innerImg);
        return true;
    }

    return ctx.RenderOffscreen(outW, outH, [&](ID2D1DeviceContext5* dc) {
        // Subtle modern gradient background
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, D2D1::ColorF(0x1E2A47, 1.0f) },
            { 1.0f, D2D1::ColorF(0x1B3B52, 1.0f) }
        };
        ComPtr<ID2D1GradientStopCollection> gsc;
        ComPtr<ID2D1LinearGradientBrush> bgBrush;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, gsc.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(dc->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(static_cast<float>(outW), static_cast<float>(outH))),
                gsc.Get(), bgBrush.ReleaseAndGetAddressOf()))) {
            dc->FillRectangle(D2D1::RectF(0, 0, static_cast<float>(outW), static_cast<float>(outH)), bgBrush.Get());
        }

        // Layered soft shadow under rounded card
        RectF card{ static_cast<float>(pad), static_cast<float>(pad), static_cast<float>(pad + cw), static_cast<float>(pad + ch) };
        for (int i = 6; i >= 1; --i) {
            float spread = static_cast<float>(i) * 3.0f;
            float dy = static_cast<float>(i) * 2.2f;
            RectF sr{ card.left - spread * 0.4f, card.top + dy, card.right + spread * 0.4f, card.bottom + dy + spread * 0.5f };
            float a = 0.09f * (7 - i) / 6.0f;
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(sr), cornerR + spread * 0.3f, cornerR + spread * 0.3f),
                ctx.SolidBrush(ColorF{ 0, 0, 0, a }));
        }

        // Clip rounded rectangle and draw screenshot
        ComPtr<ID2D1RoundedRectangleGeometry> rrGeo;
        ComPtr<ID2D1Layer> clipLayer;
        if (SUCCEEDED(ctx.D2DFactory()->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(ToD2D(card), cornerR, cornerR), rrGeo.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(dc->CreateLayer(clipLayer.ReleaseAndGetAddressOf()))) {
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), rrGeo.Get()), clipLayer.Get());
            dc->DrawBitmap(innerBmp.Get(), ToD2D(card), 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            dc->PopLayer();
            dc->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(card), cornerR, cornerR),
                ctx.SolidBrush(ColorF{ 1, 1, 1, 0.18f }), 1.2f);
        } else {
            dc->DrawBitmap(innerBmp.Get(), ToD2D(card));
        }
    }, outStraightAlpha);
}

} // namespace lite
