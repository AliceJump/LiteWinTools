#include "core/Win11Theme.h"
#include <dwmapi.h>

namespace lite {

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

bool IsSystemDarkMode() noexcept {
    DWORD val = 0;
    DWORD cb = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD, nullptr, &val, &cb) == ERROR_SUCCESS) {
        return val == 0;
    }
    return true;
}

ColorF GetSystemAccentColor() noexcept {
    DWORD color = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque))) {
        uint8_t r = static_cast<uint8_t>((color >> 16) & 0xFF);
        uint8_t g = static_cast<uint8_t>((color >> 8) & 0xFF);
        uint8_t b = static_cast<uint8_t>(color & 0xFF);
        if (r + g + b > 30) {
            return ColorF::FromRGBA(r, g, b, 255);
        }
    }
    return ColorF::FromHex(0x4CC2FF, 1.0f);
}

ThemePalette GetThemePalette(bool dark) noexcept {
    ThemePalette p{};
    p.dark = dark;
    ColorF sysAccent = GetSystemAccentColor();
    if (dark) {
        p.windowBg       = ColorF::FromHex(0x1C1C1E, 1.0f);
        p.canvasBg       = ColorF::FromHex(0x141416, 1.0f);
        p.surfaceBg      = ColorF::FromHex(0x28282C, 0.94f);
        p.surfaceHover   = ColorF::FromHex(0x38383E, 0.96f);
        p.surfacePressed = ColorF::FromHex(0x45454D, 0.98f);
        p.surfaceActive  = ColorF::FromHex(0x0078D4, 0.38f);
        p.panelBg        = ColorF::FromHex(0x222226, 0.96f);
        p.border         = ColorF::FromRGBA(255, 255, 255, 28);
        p.borderStrong   = ColorF::FromRGBA(255, 255, 255, 58);
        p.textPrimary    = ColorF::FromHex(0xF5F5F7, 1.0f);
        p.textSecondary  = ColorF::FromHex(0xA6A6B0, 1.0f);
        p.accent         = ColorF::FromHex(0x4CC2FF, 1.0f);
        p.accentHover    = ColorF::FromHex(0x6CD0FF, 1.0f);
        p.danger         = ColorF::FromHex(0xFF5F5E, 1.0f);
        p.success        = ColorF::FromHex(0x4AD97F, 1.0f);
        (void)sysAccent;
    } else {
        p.windowBg       = ColorF::FromHex(0xF3F3F5, 1.0f);
        p.canvasBg       = ColorF::FromHex(0xEAEAEE, 1.0f);
        p.surfaceBg      = ColorF::FromHex(0xFFFFFF, 0.94f);
        p.surfaceHover   = ColorF::FromHex(0xEDEDf2, 0.98f);
        p.surfacePressed = ColorF::FromHex(0xDFDFE6, 1.0f);
        p.surfaceActive  = ColorF::FromHex(0x0067C0, 0.16f);
        p.panelBg        = ColorF::FromHex(0xFBFBFD, 0.97f);
        p.border         = ColorF::FromRGBA(0, 0, 0, 24);
        p.borderStrong   = ColorF::FromRGBA(0, 0, 0, 48);
        p.textPrimary    = ColorF::FromHex(0x18181C, 1.0f);
        p.textSecondary  = ColorF::FromHex(0x60606A, 1.0f);
        p.accent         = ColorF::FromHex(0x0067C0, 1.0f);
        p.accentHover    = ColorF::FromHex(0x0053A0, 1.0f);
        p.danger         = ColorF::FromHex(0xD13438, 1.0f);
        p.success        = ColorF::FromHex(0x107C10, 1.0f);
    }
    return p;
}

void EnableDarkModeForAppMenus(bool allowDark) noexcept {
    // Win10 1903+ / Win11 native dark context menus via uxtheme.dll ordinals 135 & 136
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    auto flushMenus = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(allowDark ? 2 : 0); // 2 = ForceDark, 1 = AllowDark
    if (flushMenus) flushMenus();
}

void ApplyWin11WindowStyle(HWND hwnd, bool dark, bool micaBackdrop, bool roundedCorners) noexcept {
    if (!hwnd) return;
    BOOL useDark = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));

    if (roundedCorners) {
        DWORD pref = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
    }
    if (micaBackdrop) {
        DWORD backdrop = 2; // DWMSBT_MAINWINDOW (Mica)
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    }
}

float GetWindowDpiScale(HWND hwnd) noexcept {
    UINT dpi = 96;
    if (hwnd) {
        dpi = GetDpiForWindow(hwnd);
    } else {
        dpi = GetDpiForSystem();
    }
    return dpi > 0 ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
}

int DipToPx(float dip, float dpiScale) noexcept {
    return static_cast<int>(std::lround(dip * dpiScale));
}

float PxToDip(int px, float dpiScale) noexcept {
    return static_cast<float>(px) / (dpiScale > 0.0f ? dpiScale : 1.0f);
}

} // namespace lite
