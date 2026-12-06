#include "core/FluentUI.h"
#include <cmath>

namespace lite::ui {

void DrawCard(D2DContext& ctx, const RectF& rect, float radius, const ThemePalette& pal, bool elevated) {
    auto* dc = ctx.DC();
    if (!dc) return;

    if (elevated) {
        // Subtle multi-layer drop shadow for modern Win11 floating surfaces
        for (int i = 3; i >= 1; --i) {
            float off = static_cast<float>(i) * 1.6f;
            RectF sr{ rect.left - off * 0.5f, rect.top + off * 0.6f, rect.right + off * 0.5f, rect.bottom + off * 1.3f };
            float a = (pal.dark ? 0.16f : 0.08f) * (4 - i) / 3.0f;
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(sr), radius + off * 0.4f, radius + off * 0.4f),
                ctx.SolidBrush(ColorF{ 0, 0, 0, a }));
        }
    }

    auto rr = D2D1::RoundedRect(ToD2D(rect), radius, radius);
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceBg));
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.borderStrong), 1.0f);
}

void DrawButton(D2DContext& ctx, const UIButton& btn, const ThemePalette& pal, float dpiScale, bool hovered, bool pressed) {
    auto* dc = ctx.DC();
    if (!dc) return;

    if (btn.isSeparator) {
        float cx = (btn.rect.left + btn.rect.right) * 0.5f;
        float pad = 6.0f * dpiScale;
        dc->DrawLine(
            D2D1::Point2F(cx, btn.rect.top + pad),
            D2D1::Point2F(cx, btn.rect.bottom - pad),
            ctx.SolidBrush(pal.borderStrong), 1.0f);
        return;
    }

    float r = 6.0f * dpiScale;
    auto rr = D2D1::RoundedRect(ToD2D(btn.rect), r, r);

    if (btn.enabled) {
        if (btn.accentTint) {
            ColorF bg = pressed ? pal.accent.WithAlpha(0.85f) : (hovered ? pal.accentHover : pal.accent);
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(bg));
        } else if (btn.active) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceActive));
            dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.accent.WithAlpha(0.85f)), 1.0f);
        } else if (pressed) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfacePressed));
        } else if (hovered) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceHover));
        }
    }

    ColorF fg = pal.textPrimary;
    if (!btn.enabled) fg = pal.textSecondary.WithAlpha(0.45f);
    else if (btn.accentTint) fg = pal.dark ? ColorF::FromHex(0x101014) : ColorF::FromHex(0xFFFFFF);
    else if (btn.dangerTint && hovered) fg = pal.danger;
    else if (btn.active) fg = pal.accent;

    if (btn.icon != IconId::None && !btn.label.empty()) {
        float iconSz = 16.0f * dpiScale;
        float padX = 8.0f * dpiScale;
        RectF ir{ btn.rect.left + padX, (btn.rect.top + btn.rect.bottom - iconSz) * 0.5f,
                  btn.rect.left + padX + iconSz, (btn.rect.top + btn.rect.bottom + iconSz) * 0.5f };
        DrawVectorIcon(ctx, btn.icon, ir, fg);
        RectF tr{ ir.right + 5.0f * dpiScale, btn.rect.top, btn.rect.right - padX, btn.rect.bottom };
        ctx.DrawTextSimple(btn.label, tr, 12.5f * dpiScale, fg, DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else if (btn.icon != IconId::None) {
        float iconSz = std::min(btn.rect.Width(), btn.rect.Height()) * 0.56f;
        RectF ir{
            (btn.rect.left + btn.rect.right - iconSz) * 0.5f,
            (btn.rect.top + btn.rect.bottom - iconSz) * 0.5f,
            (btn.rect.left + btn.rect.right + iconSz) * 0.5f,
            (btn.rect.top + btn.rect.bottom + iconSz) * 0.5f
        };
        DrawVectorIcon(ctx, btn.icon, ir, fg);
    } else if (!btn.label.empty()) {
        ctx.DrawTextSimple(btn.label, btn.rect, 12.5f * dpiScale, fg, DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
}

void DrawTooltip(D2DContext& ctx, std::wstring_view text, PointF anchor, const RectF& viewport, const ThemePalette& pal, float dpiScale) {
    if (text.empty() || !ctx.DC()) return;
    float fontSz = 12.0f * dpiScale;
    PointF sz = ctx.MeasureText(text, fontSz, DWRITE_FONT_WEIGHT_NORMAL, 360.0f * dpiScale);
    float padX = 9.0f * dpiScale;
    float padY = 5.0f * dpiScale;
    float w = sz.x + padX * 2;
    float h = sz.y + padY * 2;

    float x = anchor.x - w * 0.5f;
    float y = anchor.y + 8.0f * dpiScale;
    if (y + h > viewport.bottom - 6.0f * dpiScale) y = anchor.y - h - 10.0f * dpiScale;
    x = Clamp(x, viewport.left + 6.0f * dpiScale, std::max(viewport.left + 6.0f * dpiScale, viewport.right - w - 6.0f * dpiScale));
    y = Clamp(y, viewport.top + 6.0f * dpiScale, std::max(viewport.top + 6.0f * dpiScale, viewport.bottom - h - 6.0f * dpiScale));

    RectF rc{ x, y, x + w, y + h };
    DrawCard(ctx, rc, 6.0f * dpiScale, pal, true);
    ctx.DrawTextSimple(text, rc, fontSz, pal.textPrimary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void DrawToast(D2DContext& ctx, const ToastState& toast, const RectF& viewport, const ThemePalette& pal, float dpiScale) {
    if (!toast.Active() || !ctx.DC()) return;
    float fontSz = 13.0f * dpiScale;
    PointF sz = ctx.MeasureText(toast.text, fontSz, DWRITE_FONT_WEIGHT_MEDIUM, 520.0f * dpiScale);
    float padX = 16.0f * dpiScale;
    float padY = 9.0f * dpiScale;
    float w = sz.x + padX * 2;
    float h = sz.y + padY * 2;
    float cx = (viewport.left + viewport.right) * 0.5f;
    float y = viewport.top + 56.0f * dpiScale;

    RectF rc{ cx - w * 0.5f, y, cx + w * 0.5f, y + h };
    auto* dc = ctx.DC();
    auto rr = D2D1::RoundedRect(ToD2D(rc), h * 0.5f, h * 0.5f);
    ColorF bg = toast.isError ? pal.danger.WithAlpha(0.92f) : pal.surfaceBg.WithAlpha(0.96f);
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(bg));
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(toast.isError ? pal.danger : pal.accent.WithAlpha(0.75f)), 1.2f);
    ctx.DrawTextSimple(toast.text, rc, fontSz, toast.isError ? ColorF::FromHex(0xFFFFFF) : pal.textPrimary,
        DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void DrawSlider(D2DContext& ctx, const UISlider& sl, const ThemePalette& pal, float dpiScale, bool hovered, bool dragging) {
    auto* dc = ctx.DC();
    if (!dc) return;

    float cy = (sl.trackRect.top + sl.trackRect.bottom) * 0.5f;
    float trackH = 4.0f * dpiScale;
    float t = (sl.maxVal > sl.minVal) ? Clamp((sl.value - sl.minVal) / (sl.maxVal - sl.minVal), 0.0f, 1.0f) : 0.0f;
    float knobX = Lerp(sl.trackRect.left, sl.trackRect.right, t);

    // Label & value above track
    RectF lblRc{ sl.trackRect.left, sl.trackRect.top - 18.0f * dpiScale, sl.trackRect.right - 46.0f * dpiScale, sl.trackRect.top };
    ctx.DrawTextSimple(sl.label, lblRc, 12.0f * dpiScale, pal.textPrimary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    wchar_t vbuf[32]{};
    if (std::fabs(sl.maxVal - sl.minVal) <= 4.0f && sl.suffix.empty()) {
        swprintf_s(vbuf, L"%+.0f%%", sl.value * 100.0f);
    } else {
        swprintf_s(vbuf, L"%.0f%ls", sl.value, sl.suffix.c_str());
    }
    RectF valRc{ sl.trackRect.right - 52.0f * dpiScale, sl.trackRect.top - 18.0f * dpiScale, sl.trackRect.right, sl.trackRect.top };
    ctx.DrawTextSimple(vbuf, valRc, 11.5f * dpiScale, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Base track
    RectF base{ sl.trackRect.left, cy - trackH * 0.5f, sl.trackRect.right, cy + trackH * 0.5f };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(base), trackH * 0.5f, trackH * 0.5f),
        ctx.SolidBrush(pal.borderStrong));

    // Active fill (from defaultVal to value for bipolar sliders, or left to value)
    float defT = (sl.maxVal > sl.minVal) ? Clamp((sl.defaultVal - sl.minVal) / (sl.maxVal - sl.minVal), 0.0f, 1.0f) : 0.0f;
    float x0 = Lerp(sl.trackRect.left, sl.trackRect.right, defT);
    RectF active{ std::min(x0, knobX), cy - trackH * 0.5f, std::max(x0, knobX), cy + trackH * 0.5f };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(active), trackH * 0.5f, trackH * 0.5f),
        ctx.SolidBrush(pal.accent));

    // Thumb
    float outerR = (dragging ? 8.5f : (hovered ? 8.0f : 7.0f)) * dpiScale;
    float innerR = (dragging ? 4.0f : (hovered ? 5.0f : 4.5f)) * dpiScale;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), outerR, outerR), ctx.SolidBrush(pal.surfaceBg));
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), outerR, outerR), ctx.SolidBrush(pal.borderStrong), 1.0f);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), innerR, innerR), ctx.SolidBrush(pal.accent));
}

void DrawColorSwatch(D2DContext& ctx, const RectF& rect, const ColorF& color, bool selected, const ThemePalette& pal, float dpiScale) {
    auto* dc = ctx.DC();
    if (!dc) return;
    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;
    float r = std::min(rect.Width(), rect.Height()) * 0.36f;
    if (selected) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + 3.0f * dpiScale, r + 3.0f * dpiScale),
            ctx.SolidBrush(pal.accent), 2.0f * dpiScale);
    }
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), ctx.SolidBrush(color));
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), ctx.SolidBrush(pal.borderStrong), 1.0f);
}

void DrawCheckerboard(D2DContext& ctx, const RectF& rect, float tileSizePx, bool dark) {
    auto* dc = ctx.DC();
    if (!dc || rect.Empty()) return;
    ColorF c1 = dark ? ColorF::FromHex(0x242428) : ColorF::FromHex(0xE0E0E5);
    ColorF c2 = dark ? ColorF::FromHex(0x2E2E34) : ColorF::FromHex(0xF5F5F8);
    dc->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(ToD2D(rect), ctx.SolidBrush(c1));

    auto* b2 = ctx.SolidBrush(c2);
    float tile = std::max(6.0f, tileSizePx);
    int cols = static_cast<int>(std::ceil(rect.Width() / tile));
    int rows = static_cast<int>(std::ceil(rect.Height() / tile));
    // Cap draw calls when zoomed way out
    if (cols * rows > 4000) {
        tile = std::sqrt((rect.Width() * rect.Height()) / 2500.0f);
        cols = static_cast<int>(std::ceil(rect.Width() / tile));
        rows = static_cast<int>(std::ceil(rect.Height() / tile));
    }
    for (int r = 0; r < rows; ++r) {
        float y = rect.top + r * tile;
        for (int c = (r & 1); c < cols; c += 2) {
            float x = rect.left + c * tile;
            dc->FillRectangle(D2D1::RectF(x, y, x + tile, y + tile), b2);
        }
    }
    dc->PopAxisAlignedClip();
}

} // namespace lite::ui
