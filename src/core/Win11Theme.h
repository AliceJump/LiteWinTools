#pragma once

#include "core/Common.h"
#include <windows.h>

namespace lite {

struct ThemePalette {
    bool dark = true;
    ColorF windowBg;
    ColorF canvasBg;
    ColorF surfaceBg;
    ColorF surfaceHover;
    ColorF surfacePressed;
    ColorF surfaceActive;
    ColorF panelBg;
    ColorF border;
    ColorF borderStrong;
    ColorF textPrimary;
    ColorF textSecondary;
    ColorF accent;
    ColorF accentHover;
    ColorF danger;
    ColorF success;
};

bool IsSystemDarkMode() noexcept;
void RefreshThemeCache() noexcept;
ThemePalette GetThemePalette(bool dark) noexcept;

void EnableDarkModeForAppMenus(bool allowDark) noexcept;
void ApplyDarkControlTheme(HWND ctrl, bool dark) noexcept;
void ApplyWin11WindowStyle(HWND hwnd, bool dark, bool micaBackdrop = false, bool roundedCorners = true) noexcept;
float GetWindowDpiScale(HWND hwnd) noexcept;
float GetMonitorDpiScale(HMONITOR mon) noexcept;
int DipToPx(float dip, float dpiScale) noexcept;
float PxToDip(int px, float dpiScale) noexcept;

} // namespace lite
