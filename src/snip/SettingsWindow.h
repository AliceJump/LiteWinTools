#pragma once

#include "core/Common.h"
#include "core/Settings.h"
#include "core/OcrEngine.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lite {

class SettingsWindow {
public:
    static constexpr UINT WM_APP_TRAY_RELOAD_SETTINGS = WM_APP + 3;

    static int RunModal(
        HINSTANCE hInst,
        int initialTab = 0,
        const std::wstring& verifyOutPng = L"",
        UINT verifyCloseMs = 0);

    static std::wstring FormatHotkeyChord(uint32_t mod, uint32_t vk);

private:
    struct HotkeySlot {
        const wchar_t* label = L"";
        uint32_t mod = MOD_ALT;
        uint32_t vk = 'A';
        uint32_t origMod = MOD_ALT;
        uint32_t origVk = 'A';
        HWND lblHwnd = nullptr;
        HWND editHwnd = nullptr;
        HWND stateHwnd = nullptr;
        WNDPROC origProc = nullptr;
    };

    SettingsWindow() = default;
    ~SettingsWindow() = default;

    bool Init(HINSTANCE hInst, int initialTab, const std::wstring& verifyOutPng, UINT verifyCloseMs);
    void ApplyThemeBrushes();
    void RecreateFonts(float dpi);
    void SwitchTab(int tabIndex);
    void LayoutControls();
    void RefreshHotkeyConflicts();
    void ResetDefaultHotkeys();
    void BrowseSaveFolder();
    void StartAsyncApiTest();
    void CancelApiTest();
    bool SaveAllSettings();
    void CaptureVerifySnapshot();

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK HotkeyEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    int activeTab_ = 0;
    bool dark_ = true;
    bool done_ = false;
    bool keyMasked_ = true;

    SnipSettings snip_;
    OcrConfig ocr_;
    std::vector<std::wstring> formatOptions_;
    bool origAutoRun_ = false;

    HFONT titleFont_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;

    // Top tab switcher
    HWND btnTabCapture_ = nullptr;
    HWND btnTabHotkeys_ = nullptr;
    HWND btnTabOcr_ = nullptr;

    // Tab 0: Capture & Recording
    HWND lblSaveDir_ = nullptr;
    HWND edtSaveDir_ = nullptr;
    HWND btnBrowseDir_ = nullptr;
    HWND btnOpenDir_ = nullptr;
    HWND lblFormat_ = nullptr;
    HWND cmbFormat_ = nullptr;
    HWND lblJpegQ_ = nullptr;
    HWND edtJpegQ_ = nullptr;
    HWND lblFps_ = nullptr;
    HWND cmbFps_ = nullptr;
    HWND chkAutoRun_ = nullptr;
    HWND chkHijackSys_ = nullptr;
    HWND chkInstantCopy_ = nullptr;
    HWND chkCopyFeedback_ = nullptr;
    HWND chkAutoCopy_ = nullptr;
    HWND chkAutoSave_ = nullptr;
    HWND chkBeautify_ = nullptr;
    HWND chkRecCursor_ = nullptr;
    HWND chkRecCopyFile_ = nullptr;

    // Tab 1: Global Hotkeys
    HWND lblHkHint_ = nullptr;
    HotkeySlot hkSlots_[5]{};
    HWND btnResetHotkeys_ = nullptr;

    // Tab 2: OCR & Vision API
    HWND lblOcrTier_ = nullptr;
    HWND cmbOcrTier_ = nullptr;
    HWND lblOcrLang_ = nullptr;
    HWND edtOcrLang_ = nullptr;
    HWND chkCleanCjk_ = nullptr;
    HWND lblTierBStatus_ = nullptr;
    HWND lblApiUrl_ = nullptr;
    HWND edtApiUrl_ = nullptr;
    HWND lblApiModel_ = nullptr;
    HWND edtApiModel_ = nullptr;
    HWND lblApiKey_ = nullptr;
    HWND edtApiKey_ = nullptr;
    HWND btnToggleKey_ = nullptr;
    HWND lblApiTimeout_ = nullptr;
    HWND edtApiTimeout_ = nullptr;
    HWND lblApiPrompt_ = nullptr;
    HWND edtApiPrompt_ = nullptr;
    HWND btnTestApi_ = nullptr;
    HWND edtApiTestOut_ = nullptr;

    // Bottom footer
    HWND btnOpenIni_ = nullptr;
    HWND lblFooterStatus_ = nullptr;
    HWND btnSave_ = nullptr;
    HWND btnCancel_ = nullptr;

    // Async API probe state
    std::atomic<bool> apiCancel_{ false };
    bool apiTesting_ = false;
    std::mutex apiMutex_;
    OcrResult apiTestResult_;
    std::thread apiThread_;

    std::wstring verifyOutPng_;
    bool verifyPending_ = false;
};

} // namespace lite
