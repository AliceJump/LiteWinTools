#include "snip/Annotations.h"
#include <d2d1effects.h>
#include <cmath>

namespace lite {

RectF AnnotationItem::BoundingBox() const {
    if (type == AnnotationTool::Pen || type == AnnotationTool::Highlighter) {
        if (points.empty()) return { p0.x, p0.y, p0.x, p0.y };
        RectF r{ points[0].x, points[0].y, points[0].x, points[0].y };
        for (const auto& pt : points) {
            r.left = std::min(r.left, pt.x);
            r.top = std::min(r.top, pt.y);
            r.right = std::max(r.right, pt.x);
            r.bottom = std::max(r.bottom, pt.y);
        }
        return r.Inflated(strokeWidth, strokeWidth);
    }
    if (type == AnnotationTool::Step) {
        float rad = std::max(14.0f, strokeWidth * 4.5f);
        return { p0.x - rad, p0.y - rad, p0.x + rad, p0.y + rad };
    }
    if (type == AnnotationTool::Text) {
        float w = std::max(60.0f, static_cast<float>(text.size()) * fontSize * 0.65f + 16.0f);
        float h = std::max(fontSize * 1.5f, 30.0f);
        return { p0.x, p0.y, p0.x + w, p0.y + h };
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

void AnnotationStore::Add(AnnotationItem item) {
    items_.push_back(std::move(item));
    redoStack_.clear();
}

bool AnnotationStore::Undo() {
    if (items_.empty()) return false;
    redoStack_.push_back(std::move(items_.back()));
    items_.pop_back();
    return true;
}

bool AnnotationStore::Redo() {
    if (redoStack_.empty()) return false;
    items_.push_back(std::move(redoStack_.back()));
    redoStack_.pop_back();
    return true;
}

void AnnotationStore::Clear() {
    items_.clear();
    redoStack_.clear();
}

int AnnotationStore::NextStepNumber() const {
    int mx = 0;
    for (const auto& it : items_) {
        if (it.type == AnnotationTool::Step) mx = std::max(mx, it.stepNumber);
    }
    return mx + 1;
}

int AnnotationStore::HitTest(PointF imgPt, float tolerance) const {
    for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
        RectF bb = items_[i].BoundingBox().Inflated(tolerance, tolerance);
        if (bb.Contains(imgPt.x, imgPt.y)) return i;
    }
    return -1;
}

bool AnnotationStore::DeleteAt(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return false;
    items_.erase(items_.begin() + index);
    redoStack_.clear();
    return true;
}

namespace {

ComPtr<ID2D1StrokeStyle> MakeRoundStyle(ID2D1Factory6* factory) {
    ComPtr<ID2D1StrokeStyle> st;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f);
    factory->CreateStrokeStyle(props, nullptr, 0, st.ReleaseAndGetAddressOf());
    return st;
}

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
    ComPtr<ID2D1Effect> blur;
    if (FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.ReleaseAndGetAddressOf())) || !blur) return;
    blur->SetInput(0, srcBmp);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, Clamp(stdDev, 4.0f, 32.0f));
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

    dc->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc->DrawImage(blur.Get(), D2D1::Point2F(0, 0), D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    dc->PopAxisAlignedClip();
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

    auto roundStyle = MakeRoundStyle(ctx.D2DFactory());
    RectF nr = RectF{ item.p0.x, item.p0.y, item.p1.x, item.p1.y }.Normalized();

    switch (item.type) {
    case AnnotationTool::Rect: {
        auto rr = D2D1::RoundedRect(ToD2D(nr), 3.0f, 3.0f);
        if (item.filled) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(item.color.WithAlpha(0.25f)));
        }
        dc->DrawRoundedRectangle(rr, ctx.SolidBrush(item.color), item.strokeWidth, roundStyle.Get());
        break;
    }
    case AnnotationTool::Ellipse: {
        D2D1_ELLIPSE el = D2D1::Ellipse(
            D2D1::Point2F((nr.left + nr.right) * 0.5f, (nr.top + nr.bottom) * 0.5f),
            nr.Width() * 0.5f, nr.Height() * 0.5f);
        if (item.filled) {
            dc->FillEllipse(el, ctx.SolidBrush(item.color.WithAlpha(0.25f)));
        }
        dc->DrawEllipse(el, ctx.SolidBrush(item.color), item.strokeWidth, roundStyle.Get());
        break;
    }
    case AnnotationTool::Line:
        dc->DrawLine(ToD2D(item.p0), ToD2D(item.p1), ctx.SolidBrush(item.color), item.strokeWidth, roundStyle.Get());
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
        dc->DrawLine(ToD2D(item.p0), ToD2D(shaftEnd), ctx.SolidBrush(item.color), item.strokeWidth, roundStyle.Get());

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
            dc->DrawGeometry(pg.Get(), ctx.SolidBrush(col), w, roundStyle.Get());
        }
        break;
    }

    case AnnotationTool::Mosaic:
        RenderMosaicRect(ctx, nr, sourcePixels, static_cast<int>(item.strokeWidth * 3.5f) + 4);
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
        PointF sz = ctx.MeasureText(item.text, item.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1600.0f);
        RectF bg{ item.p0.x - 6.0f, item.p0.y - 3.0f, item.p0.x + sz.x + 8.0f, item.p0.y + sz.y + 4.0f };
        // Subtle dark/light backdrop behind text for legibility on any screenshot
        float lum = 0.299f * item.color.r + 0.587f * item.color.g + 0.114f * item.color.b;
        ColorF pillBg = (lum > 0.45f) ? ColorF{ 0.08f, 0.08f, 0.10f, 0.62f } : ColorF{ 1.0f, 1.0f, 1.0f, 0.72f };
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(bg), 5.0f, 5.0f), ctx.SolidBrush(pillBg));

        auto fmt = ctx.CreateTextFormat(item.fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (fmt) {
            RectF tr{ item.p0.x, item.p0.y, item.p0.x + sz.x + 12.0f, item.p0.y + sz.y + 8.0f };
            dc->DrawText(item.text.data(), static_cast<UINT32>(item.text.size()), fmt.Get(),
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
