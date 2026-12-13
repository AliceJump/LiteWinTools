#include "snip/TrayHost.h"
#include "core/Common.h"
#include "core/MemoryGuard.h"
#include "core/Settings.h"
#include <shellapi.h>

namespace lite {

namespace {

constexpr wchar_t kTrayClassName[] = L"LiteSnip_TrayHostWindow";
constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_APP_TRIGGER_CAPTURE = WM_APP + 2;
constexpr UINT WM_APP_RELOAD_SETTINGS = WM_APP + 3;
constexpr UINT WM_APP_PIN_UNLOCK_GHOST = WM_APP + 33;
constexpr UINT_PTR kTrimTimerId = 1;

HHOOK g_kbHook = nullptr;
HWND g_trayHwnd = nullptr;
ULONGLONG g_lastHookTriggerTick = 0;

bool g_lwinDown = false;
bool g_rwinDown = false;
bool g_lshiftDown = false;
bool g_rshiftDown = false;
bool g_lctrlDown = false;
bool g_rctrlDown = false;
bool g_laltDown = false;
bool g_raltDown = false;
bool g_swallowNextSUp = false;
bool g_swallowNextTUp = false;
bool g_swallowNextPrtScUp = false;

enum HotkeyId {
    HK_REGION = 1,
    HK_FULLSCREEN = 2,
    HK_DELAY3 = 3,
    HK_RECORD = 4,
    HK_OCR = 5
};

enum TrayCmd {
    TC_CAPTURE = 2001,
    TC_WINDOW,
    TC_LASSO,
    TC_OCR,
    TC_MONITOR,
    TC_FULLSCREEN,
    TC_DELAY3,
    TC_DELAY5,
    TC_RECORD,
    TC_EDITOR,
    TC_EDIT_CLIPBOARD,
    TC_UNLOCK_PINS,
    TC_OPEN_DIR,
    TC_SETTINGS_GUI,
    TC_OCR_TIER_AUTO,
    TC_OCR_TIER_A,
    TC_OCR_TIER_B,
    TC_OCR_TIER_D,
    TC_OCR_OPEN_INI,
    TC_OPT_AUTOCOPY,
    TC_OPT_INSTANT_COPY,
    TC_OPT_AUTOSAVE,
    TC_OPT_BEAUTIFY,
    TC_OPT_HIJACK_SYS,
    TC_OPT_AUTORUN,
    TC_MEMORY_INFO,
    TC_EXIT
};

struct TrayState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    NOTIFYICONDATAW nid{};
    UINT wmTaskbarCreated = 0;
    SnipSettings settings;
};

void SpawnWorker(const std::wstring& args) {
    std::wstring exe = GetExePath();
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void ShowBalloon(TrayState& st, const wchar_t* title, const wchar_t* msg) {
    st.nid.uFlags = NIF_INFO;
    wcsncpy_s(st.nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(st.nid.szInfo, msg, _TRUNCATE);
    st.nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &st.nid);
}

std::wstring FormatTrayHotkey(uint32_t mod, uint32_t vk) {
    std::wstring s;
    if (mod & MOD_CONTROL) s += L"Ctrl+";
    if (mod & MOD_ALT)     s += L"Alt+";
    if (mod & MOD_SHIFT)   s += L"Shift+";
    if (mod & MOD_WIN)     s += L"Win+";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        s.push_back(static_cast<wchar_t>(vk));
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        s += L"F" + std::to_wstring(vk - VK_F1 + 1);
    } else {
        wchar_t buf[16]{};
        swprintf_s(buf, L"0x%02X", vk);
        s += buf;
    }
    return s;
}

void RegisterAllHotkeys(TrayState& st, bool notifyConflicts) {
    UnregisterHotKey(st.hwnd, HK_REGION);
    UnregisterHotKey(st.hwnd, HK_FULLSCREEN);
    UnregisterHotKey(st.hwnd, HK_DELAY3);
    UnregisterHotKey(st.hwnd, HK_RECORD);
    UnregisterHotKey(st.hwnd, HK_OCR);

    std::wstring conflicts;
    auto regOne = [&](int id, uint32_t mod, uint32_t vk, const wchar_t* name) {
        if (!RegisterHotKey(st.hwnd, id, mod | MOD_NOREPEAT, vk)) {
            if (!conflicts.empty()) conflicts += L"、";
            conflicts += std::wstring(name) + L"(" + FormatTrayHotkey(mod, vk) + L")";
        }
    };
    regOne(HK_REGION, st.settings.hkRegionMod, st.settings.hkRegionVk, L"区域截图");
    regOne(HK_FULLSCREEN, st.settings.hkFullMod, st.settings.hkFullVk, L"全屏");
    regOne(HK_DELAY3, st.settings.hkDelayMod, st.settings.hkDelayVk, L"延时");
    regOne(HK_RECORD, st.settings.hkRecordMod, st.settings.hkRecordVk, L"录屏");
    regOne(HK_OCR, st.settings.hkOcrMod, st.settings.hkOcrVk, L"OCR");

    if (notifyConflicts && !conflicts.empty()) {
        std::wstring msg = L"以下全局快捷键已被其他程序占用：" + conflicts + L"\n仍可使用 Win+Shift+S / PrintScreen 或托盘菜单。";
        ShowBalloon(st, L"LiteSnip 快捷键冲突提示", msg.c_str());
    }
}

void SuppressStartMenuPopup() {
    // Sending a harmless VK_NONAME (0xFC) input while Win is down prevents Windows from popping
    // the Start menu when Win is later released, without interfering with Win+S search.
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0xFC;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0xFC;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void ResetHookKeyStates() {
    g_lwinDown = g_rwinDown = false;
    g_lshiftDown = g_rshiftDown = false;
    g_lctrlDown = g_rctrlDown = false;
    g_laltDown = g_raltDown = false;
    g_swallowNextSUp = g_swallowNextTUp = g_swallowNextPrtScUp = false;
}

// Returns 0 or 1 if value exists, or 2 if the registry value did not exist
int QueryWindowsPrintScreenSnipValue() {
    DWORD val = 0;
    DWORD cb = sizeof(val);
    LONG r = RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard",
        L"PrintScreenKeyForSnippingEnabled", RRF_RT_REG_DWORD, nullptr, &val, &cb);
    if (r == ERROR_SUCCESS) return val ? 1 : 0;
    return 2;
}

void ApplyWindowsPrintScreenSnipValue(int state) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Keyboard", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        if (state == 2) {
            RegDeleteValueW(hKey, L"PrintScreenKeyForSnippingEnabled");
        } else {
            DWORD val = (state != 0) ? 1u : 0u;
            RegSetValueExW(hKey, L"PrintScreenKeyForSnippingEnabled", 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&val), sizeof(val));
        }
        RegCloseKey(hKey);
    }
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
        reinterpret_cast<LPARAM>(L"Policy"), SMTO_ABORTIFHUNG, 500, nullptr);
}

void RestoreWindowsPrintScreenSnip(TrayState& st) {
    if (st.settings.origPrintScreenSnip >= 0 && st.settings.origPrintScreenSnip <= 2) {
        ApplyWindowsPrintScreenSnipValue(st.settings.origPrintScreenSnip);
        st.settings.origPrintScreenSnip = -1;
        SettingsStore::SaveSnip(st.settings);
    }
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if ((kb->flags & LLKHF_INJECTED) != 0) {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        const bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool isUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

        if (isDown || isUp) {
            switch (kb->vkCode) {
            case VK_LWIN:     g_lwinDown = isDown; break;
            case VK_RWIN:     g_rwinDown = isDown; break;
            case VK_LSHIFT:   g_lshiftDown = isDown; break;
            case VK_RSHIFT:   g_rshiftDown = isDown; break;
            case VK_SHIFT:    g_lshiftDown = isDown; break;
            case VK_LCONTROL: g_lctrlDown = isDown; break;
            case VK_RCONTROL: g_rctrlDown = isDown; break;
            case VK_CONTROL:  g_lctrlDown = isDown; break;
            case VK_LMENU:    g_laltDown = isDown; break;
            case VK_RMENU:    g_raltDown = isDown; break;
            case VK_MENU:     g_laltDown = isDown; break;
            default: break;
            }
        }

        if (isDown) {
            // Reconcile against GetAsyncKeyState so missed KEYUP (e.g. Win+L lock screen / UAC) never leaves a modifier stuck!
            bool asyncWin   = (((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0);
            bool asyncShift = ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
            bool asyncCtrl  = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
            bool asyncAlt   = ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
            if (!asyncWin)   { g_lwinDown = g_rwinDown = false; }
            if (!asyncShift) { g_lshiftDown = g_rshiftDown = false; }
            if (!asyncCtrl)  { g_lctrlDown = g_rctrlDown = false; }
            if (!asyncAlt)   { g_laltDown = g_raltDown = false; }

            bool winDown   = asyncWin   || g_lwinDown   || g_rwinDown;
            bool shiftDown = asyncShift || g_lshiftDown || g_rshiftDown;
            bool ctrlDown  = asyncCtrl  || g_lctrlDown  || g_rctrlDown;
            bool altDown   = asyncAlt   || g_laltDown   || g_raltDown;

            if (kb->vkCode == 'S' && winDown && shiftDown && !ctrlDown && !altDown) {
                SuppressStartMenuPopup();
                g_swallowNextSUp = true;
                ULONGLONG now = GetTickCount64();
                if (now - g_lastHookTriggerTick >= 350 && g_trayHwnd) {
                    g_lastHookTriggerTick = now;
                    PostMessageW(g_trayHwnd, WM_APP_TRIGGER_CAPTURE, 0, 0);
                }
                return 1;
            }

            if (kb->vkCode == 'T' && winDown && shiftDown && !ctrlDown && !altDown) {
                SuppressStartMenuPopup();
                g_swallowNextTUp = true;
                ULONGLONG now = GetTickCount64();
                if (now - g_lastHookTriggerTick >= 350 && g_trayHwnd) {
                    g_lastHookTriggerTick = now;
                    PostMessageW(g_trayHwnd, WM_APP_TRIGGER_CAPTURE, 3, 0);
                }
                return 1;
            }

            if (kb->vkCode == VK_SNAPSHOT && !winDown) {
                g_swallowNextPrtScUp = true;
                ULONGLONG now = GetTickCount64();
                if (now - g_lastHookTriggerTick >= 350 && g_trayHwnd) {
                    g_lastHookTriggerTick = now;
                    WPARAM mode = altDown ? 1 : (ctrlDown ? 2 : 0);
                    PostMessageW(g_trayHwnd, WM_APP_TRIGGER_CAPTURE, mode, 0);
                }
                return 1;
            }
        } else if (isUp) {
            if (kb->vkCode == 'S' && g_swallowNextSUp) {
                g_swallowNextSUp = false;
                return 1;
            }
            if (kb->vkCode == 'T' && g_swallowNextTUp) {
                g_swallowNextTUp = false;
                return 1;
            }
            if (kb->vkCode == VK_SNAPSHOT && g_swallowNextPrtScUp) {
                g_swallowNextPrtScUp = false;
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void UpdateSystemHotkeyHook(TrayState& st) {
    ResetHookKeyStates();
    if (st.settings.hijackSystemHotkeys) {
        if (st.settings.origPrintScreenSnip < 0) {
            st.settings.origPrintScreenSnip = QueryWindowsPrintScreenSnipValue();
            SettingsStore::SaveSnip(st.settings);
        }
        ApplyWindowsPrintScreenSnipValue(0);
        if (!g_kbHook) {
            g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, st.hInst, 0);
        }
    } else {
        if (g_kbHook) {
            UnhookWindowsHookEx(g_kbHook);
            g_kbHook = nullptr;
        }
        RestoreWindowsPrintScreenSnip(st);
    }
}

bool IsAutoRunEnabled() {
    return SettingsStore::IsSnipAutoRunEnabled();
}

void SetAutoRunEnabled(bool enable) {
    SettingsStore::SetSnipAutoRunEnabled(enable);
}

void AddTrayIcon(TrayState& st) {
    ZeroMemory(&st.nid, sizeof(st.nid));
    st.nid.cbSize = sizeof(st.nid);
    st.nid.hWnd = st.hwnd;
    st.nid.uID = 1;
    st.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    st.nid.uCallbackMessage = WM_TRAYICON;
    st.nid.hIcon = static_cast<HICON>(LoadImageW(st.hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    if (!st.nid.hIcon) st.nid.hIcon = LoadIconW(st.hInst, MAKEINTRESOURCEW(101));
    if (!st.nid.hIcon) st.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(st.nid.szTip, L"LiteSnip 极速截图 (Win+Shift+S / PrtSc / Alt+A)", _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &st.nid);
}

void ShowTrayMenu(TrayState& st) {
    st.settings = SettingsStore::LoadSnip();
    OcrConfig ocrCfg = SettingsStore::LoadOcr();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, TC_CAPTURE, (L"区域/窗口截图  (Win+Shift+S / PrtSc / " + FormatTrayHotkey(st.settings.hkRegionMod, st.settings.hkRegionVk) + L")").c_str());
    AppendMenuW(menu, MF_STRING, TC_WINDOW, L"智能窗口截图  (Alt+PrtSc)");
    AppendMenuW(menu, MF_STRING, TC_LASSO, L"自由套索截图");
    AppendMenuW(menu, MF_STRING, TC_OCR, (L"框选 OCR 提字  (Win+Shift+T / " + FormatTrayHotkey(st.settings.hkOcrMod, st.settings.hkOcrVk) + L")").c_str());
    AppendMenuW(menu, MF_STRING, TC_MONITOR, L"当前显示器截图  (选区按空格 / 双击桌面)");
    AppendMenuW(menu, MF_STRING, TC_FULLSCREEN, (L"全屏截图  (Ctrl+PrtSc / " + FormatTrayHotkey(st.settings.hkFullMod, st.settings.hkFullVk) + L")").c_str());
    AppendMenuW(menu, MF_STRING, TC_DELAY3, (L"延时 3 秒截图  (" + FormatTrayHotkey(st.settings.hkDelayMod, st.settings.hkDelayVk) + L")").c_str());
    AppendMenuW(menu, MF_STRING, TC_DELAY5, L"延时 5 秒截图");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, TC_RECORD, (L"区域录屏 (H.264 MP4)  (" + FormatTrayHotkey(st.settings.hkRecordMod, st.settings.hkRecordVk) + L")").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, TC_EDITOR, L"打开截图编辑器...");
    AppendMenuW(menu, MF_STRING, TC_EDIT_CLIPBOARD, L"编辑剪贴板中的图片");
    AppendMenuW(menu, MF_STRING, TC_UNLOCK_PINS, L"解除全部贴图鼠标穿透");
    AppendMenuW(menu, MF_STRING, TC_OPEN_DIR, L"打开截图保存目录");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, TC_SETTINGS_GUI, L"偏好设置与快捷键 / API...");

    HMENU ocrMenu = CreatePopupMenu();
    AppendMenuW(ocrMenu, MF_STRING | (ocrCfg.defaultTier == OcrTier::Auto ? MF_CHECKED : 0),
        TC_OCR_TIER_AUTO, L"Auto (D→B→A 优先高精度自动回退)");
    AppendMenuW(ocrMenu, MF_STRING | (ocrCfg.defaultTier == OcrTier::TierD_VisionApi ? MF_CHECKED : 0),
        TC_OCR_TIER_D, L"Tier D: 视觉大模型 API (最高精度)");
    AppendMenuW(ocrMenu, MF_STRING | (ocrCfg.defaultTier == OcrTier::TierB_OnnxPPOCR ? MF_CHECKED : 0),
        TC_OCR_TIER_B, L"Tier B: PP-OCRv4 离线高精度");
    AppendMenuW(ocrMenu, MF_STRING | (ocrCfg.defaultTier == OcrTier::TierA_WinNative ? MF_CHECKED : 0),
        TC_OCR_TIER_A, L"Tier A: Windows 原生快识 (兜底)");
    AppendMenuW(ocrMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(ocrMenu, MF_STRING, TC_OCR_OPEN_INI, L"配置 OCR / API (settings.ini)...");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(ocrMenu), L"OCR 默认引擎 (D→B→A 自动回退)");

    AppendMenuW(menu, MF_STRING | (st.settings.hijackSystemHotkeys ? MF_CHECKED : 0), TC_OPT_HIJACK_SYS, L"接管系统截图键 (Win+Shift+S / Win+Shift+T / PrtSc)");
    AppendMenuW(menu, MF_STRING | (IsAutoRunEnabled() ? MF_CHECKED : 0), TC_OPT_AUTORUN, L"开机自启动托盘守护");
    AppendMenuW(menu, MF_STRING | (st.settings.instantCopyOnRelease ? MF_CHECKED : 0), TC_OPT_INSTANT_COPY, L"捕获后立即复制到剪贴板 (选区/套索/全屏免确认)");
    AppendMenuW(menu, MF_STRING | (st.settings.autoCopyOnCapture ? MF_CHECKED : 0), TC_OPT_AUTOCOPY, L"截图后自动复制到剪贴板");
    AppendMenuW(menu, MF_STRING | (st.settings.autoSaveOnCapture ? MF_CHECKED : 0), TC_OPT_AUTOSAVE, L"截图后同时自动保存");
    AppendMenuW(menu, MF_STRING | (st.settings.beautifyShadow ? MF_CHECKED : 0), TC_OPT_BEAUTIFY, L"导出启用圆角阴影美化");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, TC_MEMORY_INFO, L"查看当前极简内存占用");
    AppendMenuW(menu, MF_STRING, TC_EXIT, L"退出 LiteSnip");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(st.hwnd);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, st.hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(st.hwnd, WM_NULL, 0, 0);

    switch (cmd) {
    case TC_CAPTURE: SpawnWorker(L"--capture"); break;
    case TC_WINDOW: SpawnWorker(L"--window"); break;
    case TC_LASSO: SpawnWorker(L"--lasso"); break;
    case TC_OCR: SpawnWorker(L"--ocr"); break;
    case TC_MONITOR: SpawnWorker(L"--monitor"); break;
    case TC_FULLSCREEN: SpawnWorker(L"--fullscreen"); break;
    case TC_DELAY3: SpawnWorker(L"--delay 3"); break;
    case TC_DELAY5: SpawnWorker(L"--delay 5"); break;
    case TC_RECORD: SpawnWorker(L"--record"); break;
    case TC_EDITOR: SpawnWorker(L"--edit"); break;
    case TC_EDIT_CLIPBOARD: SpawnWorker(L"--edit-clipboard"); break;
    case TC_UNLOCK_PINS: {
        EnumWindows([](HWND h, LPARAM) -> BOOL {
            wchar_t cls[64]{};
            if (GetClassNameW(h, cls, 64) > 0 && wcscmp(cls, L"LiteSnip_PinWindow") == 0) {
                PostMessageW(h, WM_APP_PIN_UNLOCK_GHOST, 0, 0);
            }
            return TRUE;
        }, 0);
        break;
    }
    case TC_SETTINGS_GUI: SpawnWorker(L"--settings"); break;
    case TC_OPEN_DIR:
        CreateDirectoryW(st.settings.saveDir.c_str(), nullptr);
        ShellExecuteW(nullptr, L"open", st.settings.saveDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case TC_OCR_TIER_AUTO: ocrCfg.defaultTier = OcrTier::Auto; SettingsStore::SaveOcr(ocrCfg); break;
    case TC_OCR_TIER_A:    ocrCfg.defaultTier = OcrTier::TierA_WinNative; SettingsStore::SaveOcr(ocrCfg); break;
    case TC_OCR_TIER_B:    ocrCfg.defaultTier = OcrTier::TierB_OnnxPPOCR; SettingsStore::SaveOcr(ocrCfg); break;
    case TC_OCR_TIER_D:    ocrCfg.defaultTier = OcrTier::TierD_VisionApi; SettingsStore::SaveOcr(ocrCfg); break;
    case TC_OCR_OPEN_INI:
        SettingsStore::EnsureOcrIniTemplate();
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + SettingsStore::GetIniPath() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        break;
    case TC_OPT_HIJACK_SYS:
        st.settings.hijackSystemHotkeys = !st.settings.hijackSystemHotkeys;
        SettingsStore::SaveSnip(st.settings);
        UpdateSystemHotkeyHook(st);
        break;
    case TC_OPT_AUTORUN:
        SetAutoRunEnabled(!IsAutoRunEnabled());
        break;
    case TC_OPT_INSTANT_COPY:
        st.settings.instantCopyOnRelease = !st.settings.instantCopyOnRelease;
        SettingsStore::SaveSnip(st.settings);
        break;
    case TC_OPT_AUTOCOPY:
        st.settings.autoCopyOnCapture = !st.settings.autoCopyOnCapture;
        SettingsStore::SaveSnip(st.settings);
        break;
    case TC_OPT_AUTOSAVE:
        st.settings.autoSaveOnCapture = !st.settings.autoSaveOnCapture;
        SettingsStore::SaveSnip(st.settings);
        break;
    case TC_OPT_BEAUTIFY:
        st.settings.beautifyShadow = !st.settings.beautifyShadow;
        SettingsStore::SaveSnip(st.settings);
        break;
    case TC_MEMORY_INFO: {
        TrimProcessMemory();
        auto ms = GetProcessMemoryStats();
        wchar_t buf[256]{};
        swprintf_s(buf,
            L"LiteSnip 托盘常驻进程内存状态：\n私有内存 (Private): %.2f MB\n工作集 (Working Set): %.2f MB\n（截图/OCR/录屏结束后自动退出子进程，零残留！）",
            ms.privateBytes / (1024.0 * 1024.0),
            ms.workingSetBytes / (1024.0 * 1024.0));
        ShowBalloon(st, L"LiteSnip 极简内存监控", buf);
        break;
    }
    case TC_EXIT:
        PostQuitMessage(0);
        break;
    default:
        break;
    }
    TrimProcessMemory();
}

LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (st && st->wmTaskbarCreated && msg == st->wmTaskbarCreated) {
        AddTrayIcon(*st);
        return 0;
    }

    switch (msg) {
    case WM_HOTKEY:
        if (wp == HK_REGION) SpawnWorker(L"--capture");
        else if (wp == HK_FULLSCREEN) SpawnWorker(L"--fullscreen");
        else if (wp == HK_DELAY3) SpawnWorker(L"--delay 3");
        else if (wp == HK_RECORD) SpawnWorker(L"--record");
        else if (wp == HK_OCR) SpawnWorker(L"--ocr");
        return 0;

    case WM_APP_TRIGGER_CAPTURE:
        if (wp == 1) SpawnWorker(L"--window");
        else if (wp == 2) SpawnWorker(L"--fullscreen");
        else if (wp == 3) SpawnWorker(L"--ocr");
        else SpawnWorker(L"--capture");
        return 0;

    case WM_APP_RELOAD_SETTINGS:
        if (st) {
            st->settings = SettingsStore::LoadSnip();
            RegisterAllHotkeys(*st, true);
            UpdateSystemHotkeyHook(*st);
            TrimProcessMemory();
        }
        return 0;

    case WM_TRAYICON:
        if (!st) return 0;
        if (lp == WM_LBUTTONUP) {
            SpawnWorker(L"--capture");
        } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
            ShowTrayMenu(*st);
        }
        return 0;

    case WM_TIMER:
        if (wp == kTrimTimerId) {
            TrimProcessMemory();
        }
        return 0;

    case WM_ENDSESSION:
        if (wp != FALSE) {
            if (g_kbHook) {
                UnhookWindowsHookEx(g_kbHook);
                g_kbHook = nullptr;
            }
            if (st) {
                RestoreWindowsPrintScreenSnip(*st);
                Shell_NotifyIconW(NIM_DELETE, &st->nid);
            }
        }
        return 0;

    case WM_DESTROY:
        if (g_kbHook) {
            UnhookWindowsHookEx(g_kbHook);
            g_kbHook = nullptr;
        }
        g_trayHwnd = nullptr;
        if (st) {
            RestoreWindowsPrintScreenSnip(*st);
            KillTimer(hwnd, kTrimTimerId);
            UnregisterHotKey(hwnd, HK_REGION);
            UnregisterHotKey(hwnd, HK_FULLSCREEN);
            UnregisterHotKey(hwnd, HK_DELAY3);
            UnregisterHotKey(hwnd, HK_RECORD);
            UnregisterHotKey(hwnd, HK_OCR);
            Shell_NotifyIconW(NIM_DELETE, &st->nid);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int RunSnipTrayHost(HINSTANCE hInst, bool benchmarkMode) {
    const wchar_t* mutexName = benchmarkMode
        ? L"Local\\LiteSnip_TrayHost_BenchmarkInstance"
        : L"Local\\LiteSnip_TrayHost_SingleInstance";
    UniqueHandle singleMutex(CreateMutexW(nullptr, TRUE, mutexName));
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!benchmarkMode) {
            // Already running in tray: trigger an immediate region capture for convenience
            SpawnWorker(L"--capture");
        }
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TrayWndProc;
    wc.hInstance = hInst;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    wc.lpszClassName = kTrayClassName;
    RegisterClassExW(&wc);

    TrayState st{};
    st.hInst = hInst;
    st.wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    st.settings = SettingsStore::LoadSnip();

    st.hwnd = CreateWindowExW(0, kTrayClassName, L"LiteSnipTray", 0, 0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);
    if (!st.hwnd) return 1;
    SetWindowLongPtrW(st.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    g_trayHwnd = st.hwnd;

    AddTrayIcon(st);
    if (!benchmarkMode) {
        RegisterAllHotkeys(st, true);
        UpdateSystemHotkeyHook(st);
    }
    SetTimer(st.hwnd, kTrimTimerId, 30000, nullptr);

    // Immediately trim working set right after minimal Win32 tray setup
    TrimProcessMemory();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_kbHook) {
        UnhookWindowsHookEx(g_kbHook);
        g_kbHook = nullptr;
    }
    g_trayHwnd = nullptr;
    if (st.hwnd && IsWindow(st.hwnd)) DestroyWindow(st.hwnd);
    return 0;
}

} // namespace lite
