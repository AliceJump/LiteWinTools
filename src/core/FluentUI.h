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

namespace ui {

void DrawCard(D2DContext& ctx, const RectF& rect, float radius, const ThemePalette& pal, bool elevated = true);
void DrawButton(D2DContext& ctx, const UIButton& btn, const ThemePalette& pal, float dpiScale, bool hovered, bool pressed);
void DrawTooltip(D2DContext& ctx, std::wstring_view text, PointF anchor, const RectF& viewport, const ThemePalette& pal, float dpiScale);
void DrawToast(D2DContext& ctx, const ToastState& toast, const RectF& viewport, const ThemePalette& pal, float dpiScale);
void DrawSlider(D2DContext& ctx, const UISlider& sl, const ThemePalette& pal, float dpiScale, bool hovered, bool dragging);
void DrawColorSwatch(D2DContext& ctx, const RectF& rect, const ColorF& color, bool selected, const ThemePalette& pal, float dpiScale);
void DrawCheckerboard(D2DContext& ctx, const RectF& rect, float tileSizePx, bool dark);

} // namespace ui
} // namespace lite
