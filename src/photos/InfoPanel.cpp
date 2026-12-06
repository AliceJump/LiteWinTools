#include "photos/InfoPanel.h"
#include "core/MemoryGuard.h"
#include <cmath>
#include <numeric>

namespace lite {

namespace {

void DrawHistogramChannel(
    D2DContext& ctx,
    const std::array<uint32_t, 256>& bins,
    uint32_t maxVal,
    const RectF& rc,
    const ColorF& fillCol,
    const ColorF& strokeCol) {
    if (maxVal == 0) return;
    ComPtr<ID2D1PathGeometry> pg;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(ctx.D2DFactory()->CreatePathGeometry(pg.ReleaseAndGetAddressOf())) ||
        FAILED(pg->Open(sink.ReleaseAndGetAddressOf())))
        return;

    float w = rc.Width();
    float h = rc.Height();
    double logMax = std::log1p(static_cast<double>(maxVal));

    sink->BeginFigure(D2D1::Point2F(rc.left, rc.bottom), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 0; i < 256; i += 2) {
        uint32_t v = (bins[i] + bins[i + 1]) / 2;
        float norm = logMax > 0 ? static_cast<float>(std::log1p(static_cast<double>(v)) / logMax) : 0.0f;
        float x = rc.left + (static_cast<float>(i) / 255.0f) * w;
        float y = rc.bottom - norm * h;
        sink->AddLine(D2D1::Point2F(x, y));
    }
    sink->AddLine(D2D1::Point2F(rc.right, rc.bottom));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();

    auto* dc = ctx.DC();
    dc->FillGeometry(pg.Get(), ctx.SolidBrush(fillCol));
    dc->DrawGeometry(pg.Get(), ctx.SolidBrush(strokeCol), 1.0f);
}

std::wstring AspectRatioStr(int w, int h) {
    if (w <= 0 || h <= 0) return L"-";
    int g = std::gcd(w, h);
    int rw = w / g, rh = h / g;
    if (rw <= 32 && rh <= 32) {
        return std::to_wstring(rw) + L":" + std::to_wstring(rh);
    }
    wchar_t buf[32]{};
    swprintf_s(buf, L"%.2f:1", static_cast<double>(w) / static_cast<double>(h));
    return buf;
}

} // namespace

void InfoPanel::Render(
    D2DContext& ctx,
    const RectF& panelRect,
    const ImageMetadata& meta,
    const ImageHistogram& hist,
    const ThemePalette& pal,
    float dpiScale) {
    auto* dc = ctx.DC();
    if (!dc || panelRect.Empty()) return;

    dc->FillRectangle(ToD2D(panelRect), ctx.SolidBrush(pal.panelBg));
    dc->DrawLine(D2D1::Point2F(panelRect.left, panelRect.top), D2D1::Point2F(panelRect.left, panelRect.bottom),
        ctx.SolidBrush(pal.border), 1.0f);

    dc->PushAxisAlignedClip(ToD2D(panelRect), D2D1_ANTIALIAS_MODE_ALIASED);

    float pad = 16.0f * dpiScale;
    float x0 = panelRect.left + pad;
    float x1 = panelRect.right - pad;
    float y = panelRect.top + 14.0f * dpiScale;

    ctx.DrawTextSimple(L"图像信息 & EXIF", { x0, y, x1, y + 24.0f * dpiScale }, 15.0f * dpiScale,
        pal.textPrimary, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    y += 32.0f * dpiScale;

    // Live RGB & Luminance Histogram
    if (hist.valid) {
        float histH = 88.0f * dpiScale;
        RectF hBox{ x0, y, x1, y + histH };
        auto rr = D2D1::RoundedRect(ToD2D(hBox), 8.0f * dpiScale, 8.0f * dpiScale);
        dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.canvasBg));
        dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.border), 1.0f);

        RectF inner = hBox.Inflated(-4.0f * dpiScale, -6.0f * dpiScale);
        DrawHistogramChannel(ctx, hist.r, hist.maxChannel, inner, ColorF::FromHex(0xFF453A, 0.28f), ColorF::FromHex(0xFF453A, 0.72f));
        DrawHistogramChannel(ctx, hist.g, hist.maxChannel, inner, ColorF::FromHex(0x32D74B, 0.25f), ColorF::FromHex(0x32D74B, 0.72f));
        DrawHistogramChannel(ctx, hist.b, hist.maxChannel, inner, ColorF::FromHex(0x0A84FF, 0.28f), ColorF::FromHex(0x0A84FF, 0.78f));
        DrawHistogramChannel(ctx, hist.luma, hist.maxLuma, inner, ColorF{ 1, 1, 1, 0.08f }, pal.textPrimary.WithAlpha(0.55f));
        y += histH + 14.0f * dpiScale;
    }

    auto drawRow = [&](const wchar_t* key, const std::wstring& val) {
        if (val.empty() || y > panelRect.bottom - 20.0f * dpiScale) return;
        float rowH = 22.0f * dpiScale;
        float keyW = 76.0f * dpiScale;
        ctx.DrawTextSimple(key, { x0, y, x0 + keyW, y + rowH }, 12.0f * dpiScale, pal.textSecondary);
        ctx.DrawTextSimple(val, { x0 + keyW, y, x1, y + rowH }, 12.0f * dpiScale, pal.textPrimary,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        y += rowH + 2.0f * dpiScale;
    };

    auto drawSection = [&](const wchar_t* title) {
        if (y > panelRect.bottom - 30.0f * dpiScale) return;
        y += 6.0f * dpiScale;
        dc->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), ctx.SolidBrush(pal.border), 1.0f);
        y += 8.0f * dpiScale;
        ctx.DrawTextSimple(title, { x0, y, x1, y + 20.0f * dpiScale }, 11.5f * dpiScale, pal.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        y += 22.0f * dpiScale;
    };

    drawRow(L"文件名", meta.fileName);
    drawRow(L"格式", meta.formatName);
    if (meta.width > 0 && meta.height > 0) {
        double mp = (static_cast<double>(meta.width) * meta.height) / 1000000.0;
        wchar_t dbuf[96]{};
        swprintf_s(dbuf, L"%d × %d (%.2f MP)", meta.width, meta.height, mp);
        drawRow(L"尺寸", dbuf);
        drawRow(L"宽高比", AspectRatioStr(meta.width, meta.height));
    }
    if (meta.fileSize > 0) drawRow(L"大小", FormatFileSize(meta.fileSize));
    if (meta.frameCount > 1) drawRow(L"帧/页数", std::to_wstring(meta.frameCount));
    if (meta.dpiX > 0) {
        wchar_t dpib[32]{};
        swprintf_s(dpib, L"%.0f × %.0f", meta.dpiX, meta.dpiY);
        drawRow(L"DPI", dpib);
    }
    drawRow(L"修改时间", meta.modifiedTime);

    bool hasExif = !meta.cameraMake.empty() || !meta.cameraModel.empty() || !meta.dateTaken.empty() ||
                   !meta.focalLength.empty() || !meta.aperture.empty() || !meta.exposureTime.empty() ||
                   !meta.isoSpeed.empty() || !meta.lensModel.empty();
    if (hasExif) {
        drawSection(L"拍摄参数 (EXIF)");
        std::wstring cam = meta.cameraMake;
        if (!meta.cameraModel.empty()) {
            if (!cam.empty() && meta.cameraModel.find(cam) == std::wstring::npos) cam += L" ";
            else cam.clear();
            cam += meta.cameraModel;
        }
        drawRow(L"相机", cam);
        drawRow(L"镜头", meta.lensModel);
        drawRow(L"拍摄时间", meta.dateTaken);
        drawRow(L"焦距", meta.focalLength);
        drawRow(L"光圈", meta.aperture);
        drawRow(L"快门", meta.exposureTime);
        drawRow(L"感光度", meta.isoSpeed);
        drawRow(L"曝光补偿", meta.exposureBias);
        drawRow(L"色彩空间", meta.colorSpace);
    }

    drawSection(L"性能与轻量化");
    auto mem = GetProcessMemoryStats();
    wchar_t mbuf[64]{};
    swprintf_s(mbuf, L"%.1f MB (关闭即归零)", mem.privateBytes / (1024.0 * 1024.0));
    drawRow(L"私有内存", mbuf);

    dc->PopAxisAlignedClip();
}

} // namespace lite
