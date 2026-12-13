#pragma once

#include "core/D2DContext.h"
#include "core/Win11Theme.h"
#include "core/VectorIcons.h"
#include <string>

namespace lite {

struct UIButton {
    int id = 0;
    IconId icon = IconId::None;
    std::wstring label;
    std::wstring tooltip;
    RectF rect{};
    bool active = false;
    bool enabled = true;
    bool isSeparator = false;
    bool dangerTint = false;
    bool accentTint = false;
};

struct UISlider {
    int id = 0;
    std::wstring label;
    RectF trackRect{};
    float minVal = -1.0f;
    float maxVal = 1.0f;
    float value = 0.0f;
    float defaultVal = 0.0f;
    std::wstring suffix;
};

struct ToastState {
    std::wstring text;
    ULONGLONG expireTick = 0;
    bool isError = false;

    void Show(std::wstring msg, DWORD durationMs = 2200, bool error = false) {
        text = std::move(msg);
        expireTick = GetTickCount64() + durationMs;
        isError = error;
    }
    bool Active() const noexcept { return !text.empty() && GetTickCount64() < expireTick; }
};

struct AdaptiveSample {
    ColorF head = ColorF::FromRGBA(74, 200, 240);
    ColorF tail = ColorF::FromRGBA(92, 134, 235);
    ColorF bgMean = ColorF::FromRGBA(24, 32, 44);
    float luma = 0.18f;
};

struct AdaptiveState {
    AdaptiveSample cur{};
    bool initialized = false;

    void Reset() noexcept { initialized = false; }
    bool Step(const AdaptiveSample& target, float dtSeconds) noexcept;
};

struct AdaptiveSurfaceTokens {
    ThemePalette pal{};
    ColorF tail = ColorF::FromRGBA(92, 134, 235);
    ColorF innerRim = ColorF::FromRGBA(74, 200, 240, 44);
    ColorF fillApprox = ColorF::FromRGBA(20, 26, 36);
    float shadowAlpha = 0.38f;
};

struct SpringPill {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f, r = 6.0f;
    float vx = 0.0f, vy = 0.0f, vw = 0.0f, vh = 0.0f;
    float tx = 0.0f, ty = 0.0f, tw = 0.0f, th = 0.0f, tr = 6.0f;
    float alpha = 0.0f, targetAlpha = 0.0f;
    bool initialized = false;

    void Reset() noexcept { *this = {}; }
    void SetTarget(const RectF& rc, float radius, float targetA) noexcept;
    bool Step(float dtSeconds) noexcept;
};

namespace ui {

float RelativeLuminance(const ColorF& c) noexcept;
AdaptiveSample SampleAdaptiveRect(const PixelBuffer& pb, const RectF& rect) noexcept;
AdaptiveSurfaceTokens BuildSmokedAdaptiveTokens(const AdaptiveSample& localBg, const AdaptiveSample& accentSrc, float tintStrength = 0.65f) noexcept;
bool CreateBlurredBackdropBrush(D2DContext& ctx, const PixelBuffer& desktop, ComPtr<ID2D1Bitmap1>& outBmp, ComPtr<ID2D1BitmapBrush>& outBrush);

void DrawCard(D2DContext& ctx, const RectF& rect, float radius, const ThemePalette& pal, bool elevated = true);
void DrawAdaptiveCard(D2DContext& ctx, const RectF& rect, float radius, const AdaptiveSurfaceTokens& tok, ID2D1Brush* backdropBlurBrush = nullptr, const PointF* revealCursor = nullptr, float dpiScale = 1.0f);
void DrawSpringPill(D2DContext& ctx, const SpringPill& pill, const ThemePalette& pal);
void DrawPerimeterComet(D2DContext& ctx, const RectF& rect, float radius, float headU, float tailFrac, const ColorF& headCol, const ColorF& tailCol, float width, float baseAlpha);

void DrawButton(D2DContext& ctx, const UIButton& btn, const ThemePalette& pal, float dpiScale, bool hovered, bool pressed, bool suppressHoverFill = false);
void DrawTooltip(D2DContext& ctx, std::wstring_view text, PointF anchor, const RectF& viewport, const ThemePalette& pal, float dpiScale, const RectF* excludeRect = nullptr);
void DrawAdaptiveTooltip(D2DContext& ctx, std::wstring_view text, PointF anchor, const RectF& viewport, const AdaptiveSurfaceTokens& tok, float dpiScale, const RectF* excludeRect = nullptr, ID2D1Brush* backdropBlurBrush = nullptr);
void DrawToast(D2DContext& ctx, const ToastState& toast, const RectF& viewport, const ThemePalette& pal, float dpiScale, ID2D1Brush* backdropBlurBrush = nullptr);
void DrawSlider(D2DContext& ctx, const UISlider& sl, const ThemePalette& pal, float dpiScale, bool hovered, bool dragging);
void DrawColorSwatch(D2DContext& ctx, const RectF& rect, const ColorF& color, bool selected, const ThemePalette& pal, float dpiScale);
void DrawCheckerboard(D2DContext& ctx, const RectF& rect, float tileSizePx, bool dark);

} // namespace ui
} // namespace lite
