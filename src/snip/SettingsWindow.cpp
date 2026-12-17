#include "snip/SettingsWindow.h"
#include "core/Win11Theme.h"
#include "core/ImageCodec.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <vector>
#include <algorithm>

namespace lite {

namespace {
constexpr wchar_t kSettingsClass[] = L"LiteSnip_SettingsWindow";
constexpr UINT WM_APP_API_TEST_DONE = WM_APP + 61;
constexpr UINT_PTR kVerifySettingsTimer = 701;

enum SettingsCmd {
    ID_TAB_CAPTURE = 5001,
    ID_TAB_HOTKEYS,
    ID_TAB_OCR,

    ID_BROWSE_DIR = 5101,
    ID_OPEN_SAVEDIR,
    ID_RESET_HOTKEYS,
    ID_TOGGLE_KEY_MASK,
    ID_TEST_API,
    ID_OPEN_RAW_INI,
    ID_SAVE_OK,
    ID_CANCEL_CLOSE
};

bool QueryAutoRunRegistry() {
    return SettingsStore::IsSnipAutoRunEnabled();
}

void ApplyAutoRunRegistry(bool enable) {
    SettingsStore::SetSnipAutoRunEnabled(enable);
}

std::wstring GetWndTextStr(HWND h) {
    if (!h) return {};
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(static_cast<size_t>(len));
    return s;
}

PixelBuffer SynthesizeApiProbeImage() {
    const int w = 520;
    const int h = 110;
    PixelBuffer pb;
    pb.Allocate(w, h, true);

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (memDc && dib && bits) {
        HGDIOBJ oldBmp = SelectObject(memDc, dib);
        RECT rc{ 0, 0, w, h };
        HBRUSH whiteBr = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(memDc, &rc, whiteBr);
        DeleteObject(whiteBr);

        HFONT fnt = CreateFontW(-26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Microsoft YaHei UI");
        HGDIOBJ oldF = fnt ? SelectObject(memDc, fnt) : nullptr;
        SetBkMode(memDc, TRANSPARENT);
        SetTextColor(memDc, RGB(20, 24, 30));
        RECT tr1{ 20, 16, w - 20, 56 };
        DrawTextW(memDc, L"LiteSnip 视觉API连通测试", -1, &tr1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT tr2{ 20, 58, w - 20, 96 };
        DrawTextW(memDc, L"Vision OCR Probe 2026 OK", -1, &tr2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (oldF) SelectObject(memDc, oldF);
        if (fnt) DeleteObject(fnt);
        GdiFlush();

        std::memcpy(pb.pixels.data(), bits, pb.pixels.size());
        pb.EnsureOpaqueAlpha();
        SelectObject(memDc, oldBmp);
    }
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
    return pb;
}
} // namespace

std::wstring SettingsWindow::FormatHotkeyChord(uint32_t mod, uint32_t vk) {
    std::wstring out;
    if (mod & MOD_CONTROL) out += L"Ctrl + ";
    if (mod & MOD_ALT)     out += L"Alt + ";
    if (mod & MOD_SHIFT)   out += L"Shift + ";
    if (mod & MOD_WIN)     out += L"Win + ";

    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        out.push_back(static_cast<wchar_t>(vk));
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        out += L"F" + std::to_wstring(vk - VK_F1 + 1);
    } else if (vk == VK_SNAPSHOT) {
        out += L"PrtSc";
    } else if (vk == VK_SPACE) {
        out += L"Space";
    } else if (vk == VK_TAB) {
        out += L"Tab";
    } else if (vk == VK_OEM_3) {
        out += L"`";
    } else if (vk == VK_OEM_MINUS) {
        out += L"-";
    } else if (vk == VK_OEM_PLUS) {
        out += L"=";
    } else if (vk == VK_OEM_4) {
        out += L"[";
    } else if (vk == VK_OEM_6) {
        out += L"]";
    } else {
        UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        wchar_t keyName[64]{};
        if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), keyName, 64) > 0) {
            out += keyName;
        } else {
            wchar_t hexBuf[16]{};
            swprintf_s(hexBuf, L"0x%02X", vk);
            out += hexBuf;
        }
    }
    return out;
}

int SettingsWindow::RunModal(HINSTANCE hInst, int initialTab, const std::wstring& verifyOutPng, UINT verifyCloseMs) {
    if (verifyCloseMs == 0) {
        HWND existing = FindWindowW(kSettingsClass, nullptr);
        if (existing && IsWindow(existing)) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
            return 0;
        }
    }

    SettingsWindow win;
    if (!win.Init(hInst, initialTab, verifyOutPng, verifyCloseMs)) {
        return 1;
    }

    MSG wmsg{};
    while (!win.done_ && GetMessageW(&wmsg, nullptr, 0, 0) > 0) {
        if (wmsg.message == WM_KEYDOWN && wmsg.wParam == VK_ESCAPE) {
            HWND focus = GetFocus();
            bool onHkEdit = false;
            for (const auto& sl : win.hkSlots_) {
                if (sl.editHwnd == focus) { onHkEdit = true; break; }
            }
            if (!onHkEdit) {
                PostMessageW(win.hwnd_, WM_CLOSE, 0, 0);
                continue;
            }
        }
        TranslateMessage(&wmsg);
        DispatchMessageW(&wmsg);
    }

    win.CancelApiTest();
    if (win.hwnd_ && IsWindow(win.hwnd_)) {
        DestroyWindow(win.hwnd_);
    }
    return 0;
}

void SettingsWindow::ApplyThemeBrushes() {
    dark_ = IsSystemDarkMode();
    if (bgBrush_) DeleteObject(bgBrush_);
    if (editBrush_) DeleteObject(editBrush_);
    bgBrush_ = CreateSolidBrush(dark_ ? RGB(28, 30, 36) : RGB(246, 247, 251));
    editBrush_ = CreateSolidBrush(dark_ ? RGB(20, 22, 27) : RGB(255, 255, 255));
}

void SettingsWindow::RecreateFonts(float dpi) {
    if (titleFont_) DeleteObject(titleFont_);
    if (uiFont_) DeleteObject(uiFont_);
    if (boldFont_) DeleteObject(boldFont_);

    titleFont_ = CreateFontW(-DipToPx(14, dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    uiFont_ = CreateFontW(-DipToPx(13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");
    boldFont_ = CreateFontW(-DipToPx(13, dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei UI");

    EnumChildWindows(hwnd_, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(uiFont_));

    HWND boldCtrls[] = { btnTabCapture_, btnTabHotkeys_, btnTabOcr_, btnSave_, btnTestApi_ };
    for (HWND h : boldCtrls) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(boldFont_), TRUE);
    }
}

bool SettingsWindow::Init(HINSTANCE hInst, int initialTab, const std::wstring& verifyOutPng, UINT verifyCloseMs) {
    hInst_ = hInst;
    snip_ = SettingsStore::LoadSnip();
    ocr_ = SettingsStore::LoadOcr();
    origAutoRun_ = QueryAutoRunRegistry();
    ApplyThemeBrushes();

    HICON hIconLg = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hIcon = hIconLg ? hIconLg : LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = hIconSm ? hIconSm : wc.hIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kSettingsClass;
        RegisterClassExW(&wc);
        reg = true;
    }

    float dpi = GetWindowDpiScale(nullptr);
    int winW = DipToPx(660, dpi);
    int winH = DipToPx(560, dpi);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    hwnd_ = CreateWindowExW(
        0, kSettingsClass,
        L"LiteSnip 偏好设置 · 快捷键与视觉 API (关闭后 0 MB 驻留)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        sx, sy, winW, winH,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;
    if (hIconLg) SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIconLg));
    if (hIconSm) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIconSm));

    ApplyWin11WindowStyle(hwnd_, dark_, false, true);
    dpi = GetWindowDpiScale(hwnd_);

    auto mkLabel = [&](const wchar_t* txt) -> HWND {
        return CreateWindowExW(0, L"STATIC", txt, WS_CHILD | SS_LEFT | SS_NOPREFIX,
            0, 0, 100, 22, hwnd_, nullptr, hInst, nullptr);
    };
    auto mkBtn = [&](int id, const wchar_t* txt) -> HWND {
        HWND b = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | BS_PUSHBUTTON,
            0, 0, 90, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        ApplyDarkControlTheme(b, dark_);
        return b;
    };
    auto mkChk = [&](const wchar_t* txt, bool checked) -> HWND {
        HWND c = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | BS_AUTOCHECKBOX,
            0, 0, 300, 24, hwnd_, nullptr, hInst, nullptr);
        ApplyDarkControlTheme(c, dark_);
        SendMessageW(c, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
        return c;
    };
    auto mkEdit = [&](const std::wstring& txt, DWORD extraStyle = ES_AUTOHSCROLL) -> HWND {
        HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", txt.c_str(),
            WS_CHILD | extraStyle, 0, 0, 160, 26, hwnd_, nullptr, hInst, nullptr);
        ApplyDarkControlTheme(e, dark_);
        return e;
    };

    // Top tab buttons
    btnTabCapture_ = mkBtn(ID_TAB_CAPTURE, L"1. 捕获与录屏");
    btnTabHotkeys_ = mkBtn(ID_TAB_HOTKEYS, L"2. 全局快捷键");
    btnTabOcr_     = mkBtn(ID_TAB_OCR,     L"3. OCR 与视觉 API");
    ShowWindow(btnTabCapture_, SW_SHOW);
    ShowWindow(btnTabHotkeys_, SW_SHOW);
    ShowWindow(btnTabOcr_, SW_SHOW);

    // Tab 0 controls
    lblSaveDir_   = mkLabel(L"默认保存目录:");
    edtSaveDir_   = mkEdit(snip_.saveDir);
    btnBrowseDir_ = mkBtn(ID_BROWSE_DIR, L"浏览...");
    btnOpenDir_   = mkBtn(ID_OPEN_SAVEDIR, L"打开");

    lblFormat_ = mkLabel(L"默认图片格式:");
    cmbFormat_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST,
        0, 0, 100, 160, hwnd_, nullptr, hInst, nullptr);
    ApplyDarkControlTheme(cmbFormat_, dark_);
    formatOptions_.clear();
    formatOptions_.push_back(L"png");
    formatOptions_.push_back(L"jpg");
    if (ImageCodec::IsWebpEncodeSupported()) {
        formatOptions_.push_back(L"webp");
    }
    formatOptions_.push_back(L"bmp");
    int fmtSel = 0;
    for (int i = 0; i < static_cast<int>(formatOptions_.size()); ++i) {
        SendMessageW(cmbFormat_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(formatOptions_[i].c_str()));
        if (_wcsicmp(snip_.defaultFormat.c_str(), formatOptions_[i].c_str()) == 0) fmtSel = i;
    }
    SendMessageW(cmbFormat_, CB_SETCURSEL, fmtSel, 0);

    lblJpegQ_ = mkLabel(L"JPEG 质量 (10-100):");
    edtJpegQ_ = mkEdit(std::to_wstring(snip_.jpegQuality), ES_NUMBER | ES_AUTOHSCROLL);

    lblFps_ = mkLabel(L"录屏帧率 (FPS):");
    cmbFps_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST,
        0, 0, 100, 160, hwnd_, nullptr, hInst, nullptr);
    ApplyDarkControlTheme(cmbFps_, dark_);
    const int fpsOpts[] = { 15, 24, 30, 60 };
    int fpsSel = 2;
    for (int i = 0; i < 4; ++i) {
        std::wstring fs = std::to_wstring(fpsOpts[i]) + L" FPS";
        SendMessageW(cmbFps_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(fs.c_str()));
        if (snip_.recordFps == fpsOpts[i]) fpsSel = i;
    }
    SendMessageW(cmbFps_, CB_SETCURSEL, fpsSel, 0);

    chkAutoRun_      = mkChk(L"开机自动启动 LiteSnip 极简托盘守护 (~1.6 MB 常驻)", origAutoRun_);
    chkHijackSys_    = mkChk(L"接管系统 Win+Shift+S / Win+Shift+T / PrintScreen 截图键", snip_.hijackSystemHotkeys);
    chkInstantCopy_  = mkChk(L"松手立即复制到剪贴板（框选/套索/全屏免确认；按住 Ctrl 松手可停留标注）", snip_.instantCopyOnRelease);
    chkCopyFeedback_ = mkChk(L"即拷/快存完成后在屏幕顶部显示 ~450ms 免焦点轻量确认胶囊", snip_.showCopyFeedback);
    chkAutoCopy_     = mkChk(L"快存截图时同时将图像写入系统剪贴板", snip_.autoCopyOnCapture);
    chkAutoSave_     = mkChk(L"复制截图时同时自动落盘保存到截图目录", snip_.autoSaveOnCapture);
    chkBeautify_     = mkChk(L"导出与复制默认开启 Win11 圆角阴影背景美化", snip_.beautifyShadow);
    chkRecCursor_    = mkChk(L"H.264 区域录屏包含鼠标指针", snip_.recordCursor);
    chkRecCopyFile_  = mkChk(L"录屏停止后自动复制 MP4 文件到剪贴板（可直接在聊天框 Ctrl+V 发送）", snip_.copyVideoFileOnStop);

    // Tab 1 controls: 5 interactive hotkey recorders
    lblHkHint_ = mkLabel(L"点击右侧输入框后直接按下组合键（需含 Ctrl / Alt / Shift 之一，按 Backspace 还原该项）：");
    struct HkInit { const wchar_t* name; uint32_t mod; uint32_t vk; };
    HkInit inits[5] = {
        { L"区域 / 智能窗口截图:", snip_.hkRegionMod, snip_.hkRegionVk },
        { L"全屏快速截图:",        snip_.hkFullMod,   snip_.hkFullVk },
        { L"延时 3 秒截图:",       snip_.hkDelayMod,  snip_.hkDelayVk },
        { L"区域录屏 (MP4):",      snip_.hkRecordMod, snip_.hkRecordVk },
        { L"框选 OCR 提字:",       snip_.hkOcrMod,    snip_.hkOcrVk }
    };
    for (int i = 0; i < 5; ++i) {
        hkSlots_[i].label = inits[i].name;
        hkSlots_[i].mod = hkSlots_[i].origMod = inits[i].mod;
        hkSlots_[i].vk  = hkSlots_[i].origVk  = inits[i].vk;
        hkSlots_[i].lblHwnd = mkLabel(inits[i].name);
        hkSlots_[i].editHwnd = mkEdit(FormatHotkeyChord(inits[i].mod, inits[i].vk), ES_CENTER | ES_READONLY);
        hkSlots_[i].stateHwnd = mkLabel(L"");
        SetWindowLongPtrW(hkSlots_[i].editHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        hkSlots_[i].origProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hkSlots_[i].editHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(HotkeyEditSubclassProc)));
    }
    btnResetHotkeys_ = mkBtn(ID_RESET_HOTKEYS, L"恢复默认组合键 (Alt + A / S / D / R / O)");

    // Tab 2 controls: OCR & Tier D Vision API
    lblOcrTier_ = mkLabel(L"默认 OCR 识别引擎:");
    cmbOcrTier_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST,
        0, 0, 260, 160, hwnd_, nullptr, hInst, nullptr);
    ApplyDarkControlTheme(cmbOcrTier_, dark_);
    SendMessageW(cmbOcrTier_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto (D→B→A 优先高精度自动回退)"));
    SendMessageW(cmbOcrTier_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Tier A: Windows 原生离线快识"));
    SendMessageW(cmbOcrTier_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Tier B: PP-OCRv4 离线高精度 ONNX"));
    SendMessageW(cmbOcrTier_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Tier D: 视觉大模型 API (OpenAI 兼容)"));
    SendMessageW(cmbOcrTier_, CB_SETCURSEL, Clamp(static_cast<int>(ocr_.defaultTier), 0, 3), 0);

    lblOcrLang_ = mkLabel(L"首选语言 Tag:");
    edtOcrLang_ = mkEdit(ocr_.lang);
    chkCleanCjk_ = mkChk(L"自动合并中英文识别结果中的汉字间多余空格", ocr_.cleanCjkSpaces);

    bool hasTierB = OcrEngine::IsTierBAvailable(ocr_.modelDir);
    lblTierBStatus_ = mkLabel(hasTierB
        ? L"离线 PP-OCRv4 状态: ✓ 已检测到本地 ONNX 模型，Tier B 可离线高速运行"
        : L"离线 PP-OCRv4 状态: 未安装本地模型（运行 tools\\download_ocr_models.ps1 即可一键部署）");

    lblApiUrl_     = mkLabel(L"Tier D API 地址 (/v1/chat/completions):");
    edtApiUrl_     = mkEdit(ocr_.apiUrl);
    lblApiModel_   = mkLabel(L"视觉模型名称 (Model):");
    edtApiModel_   = mkEdit(ocr_.apiModel);
    lblApiTimeout_ = mkLabel(L"请求超时 (ms):");
    edtApiTimeout_ = mkEdit(std::to_wstring(ocr_.apiTimeoutMs), ES_NUMBER | ES_AUTOHSCROLL);
    lblApiKey_     = mkLabel(L"API Key (Bearer 密钥):");
    edtApiKey_     = mkEdit(ocr_.apiKeyFromEnv ? L"" : ocr_.apiKey, ES_PASSWORD | ES_AUTOHSCROLL);
    if (ocr_.apiKeyFromEnv) {
        constexpr UINT kEmSetCueBanner = 0x1501;
        SendMessageW(edtApiKey_, kEmSetCueBanner, TRUE,
            reinterpret_cast<LPARAM>(L"已从环境变量 LITE_OCR_API_KEY 加载（留空保持不变）"));
    }
    btnToggleKey_  = mkBtn(ID_TOGGLE_KEY_MASK, L"显示");
    lblApiPrompt_  = mkLabel(L"识别系统提示词 (Prompt):");
    edtApiPrompt_  = mkEdit(ocr_.apiPrompt, ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL);
    btnTestApi_    = mkBtn(ID_TEST_API, L"发送测试图验活");
    edtApiTestOut_ = mkEdit(L"点击左侧「发送测试图验活」可即时测量当前 API 延迟与真实图片提字输出（无需先保存）。",
        ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL);

    // Bottom bar (always visible)
    btnOpenIni_      = mkBtn(ID_OPEN_RAW_INI, L"打开 settings.ini");
    lblFooterStatus_ = mkLabel(L"提示: 保存后运行中的托盘守护会自动热重载配置与快捷键。");
    btnSave_         = mkBtn(ID_SAVE_OK, L"保存并生效");
    btnCancel_       = mkBtn(ID_CANCEL_CLOSE, L"取消");
    ShowWindow(btnOpenIni_, SW_SHOW);
    ShowWindow(lblFooterStatus_, SW_SHOW);
    ShowWindow(btnSave_, SW_SHOW);
    ShowWindow(btnCancel_, SW_SHOW);

    RecreateFonts(dpi);
    RefreshHotkeyConflicts();
    SwitchTab(Clamp(initialTab, 0, 2));
    LayoutControls();

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    if (verifyCloseMs > 0) {
        verifyOutPng_ = verifyOutPng;
        verifyPending_ = true;
        SetTimer(hwnd_, kVerifySettingsTimer, std::max<UINT>(250, verifyCloseMs), nullptr);
    }
    return true;
}

void SettingsWindow::SwitchTab(int tabIndex) {
    activeTab_ = Clamp(tabIndex, 0, 2);
    SetWindowTextW(btnTabCapture_, activeTab_ == 0 ? L"● 1. 捕获与录屏" : L"1. 捕获与录屏");
    SetWindowTextW(btnTabHotkeys_, activeTab_ == 1 ? L"● 2. 全局快捷键" : L"2. 全局快捷键");
    SetWindowTextW(btnTabOcr_,     activeTab_ == 2 ? L"● 3. OCR 与视觉 API" : L"3. OCR 与视觉 API");

    int s0 = (activeTab_ == 0) ? SW_SHOW : SW_HIDE;
    HWND tab0[] = {
        lblSaveDir_, edtSaveDir_, btnBrowseDir_, btnOpenDir_,
        lblFormat_, cmbFormat_, lblJpegQ_, edtJpegQ_, lblFps_, cmbFps_,
        chkAutoRun_, chkHijackSys_, chkInstantCopy_, chkCopyFeedback_,
        chkAutoCopy_, chkAutoSave_, chkBeautify_, chkRecCursor_, chkRecCopyFile_
    };
    for (HWND h : tab0) if (h) ShowWindow(h, s0);

    int s1 = (activeTab_ == 1) ? SW_SHOW : SW_HIDE;
    if (lblHkHint_) ShowWindow(lblHkHint_, s1);
    for (const auto& sl : hkSlots_) {
        if (sl.lblHwnd) ShowWindow(sl.lblHwnd, s1);
        if (sl.editHwnd) ShowWindow(sl.editHwnd, s1);
        if (sl.stateHwnd) ShowWindow(sl.stateHwnd, s1);
    }
    if (btnResetHotkeys_) ShowWindow(btnResetHotkeys_, s1);

    int s2 = (activeTab_ == 2) ? SW_SHOW : SW_HIDE;
    HWND tab2[] = {
        lblOcrTier_, cmbOcrTier_, lblOcrLang_, edtOcrLang_, chkCleanCjk_, lblTierBStatus_,
        lblApiUrl_, edtApiUrl_, lblApiModel_, edtApiModel_, lblApiTimeout_, edtApiTimeout_,
        lblApiKey_, edtApiKey_, btnToggleKey_, lblApiPrompt_, edtApiPrompt_,
        btnTestApi_, edtApiTestOut_
    };
    for (HWND h : tab2) if (h) ShowWindow(h, s2);

    InvalidateRect(hwnd_, nullptr, TRUE);
}

void SettingsWindow::LayoutControls() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    float dpi = GetWindowDpiScale(hwnd_);
    int pad = DipToPx(16, dpi);
    int gap = DipToPx(8, dpi);

    // Top tabs
    int tabY = DipToPx(12, dpi);
    int tabH = DipToPx(32, dpi);
    int tabW = (w - pad * 2 - gap * 2) / 3;
    MoveWindow(btnTabCapture_, pad, tabY, tabW, tabH, TRUE);
    MoveWindow(btnTabHotkeys_, pad + tabW + gap, tabY, tabW, tabH, TRUE);
    MoveWindow(btnTabOcr_,     pad + (tabW + gap) * 2, tabY, w - pad * 2 - (tabW + gap) * 2, tabH, TRUE);

    int contentTop = tabY + tabH + DipToPx(16, dpi);
    int rowH = DipToPx(26, dpi);

    // Tab 0 layout
    {
        int y = contentTop;
        int lblW = DipToPx(112, dpi);
        int btnW = DipToPx(66, dpi);
        MoveWindow(lblSaveDir_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        int edtW = w - pad * 2 - lblW - (btnW + DipToPx(6, dpi)) * 2;
        MoveWindow(edtSaveDir_, pad + lblW, y, edtW, rowH, TRUE);
        MoveWindow(btnBrowseDir_, pad + lblW + edtW + DipToPx(6, dpi), y, btnW, rowH, TRUE);
        MoveWindow(btnOpenDir_,   pad + lblW + edtW + DipToPx(12, dpi) + btnW, y, btnW, rowH, TRUE);
        y += rowH + DipToPx(12, dpi);

        MoveWindow(lblFormat_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        MoveWindow(cmbFormat_, pad + lblW, y, DipToPx(88, dpi), DipToPx(140, dpi), TRUE);

        int x2 = pad + lblW + DipToPx(102, dpi);
        MoveWindow(lblJpegQ_, x2, y + DipToPx(4, dpi), DipToPx(126, dpi), rowH, TRUE);
        MoveWindow(edtJpegQ_, x2 + DipToPx(126, dpi), y, DipToPx(56, dpi), rowH, TRUE);

        int x3 = x2 + DipToPx(196, dpi);
        MoveWindow(lblFps_, x3, y + DipToPx(4, dpi), DipToPx(104, dpi), rowH, TRUE);
        MoveWindow(cmbFps_, x3 + DipToPx(104, dpi), y, DipToPx(88, dpi), DipToPx(140, dpi), TRUE);
        y += rowH + DipToPx(16, dpi);

        HWND checks[] = {
            chkAutoRun_, chkHijackSys_, chkInstantCopy_, chkCopyFeedback_,
            chkAutoCopy_, chkAutoSave_, chkBeautify_, chkRecCursor_, chkRecCopyFile_
        };
        int chkH = DipToPx(24, dpi);
        int chkStep = DipToPx(31, dpi);
        for (HWND c : checks) {
            MoveWindow(c, pad + DipToPx(4, dpi), y, w - pad * 2 - DipToPx(8, dpi), chkH, TRUE);
            y += chkStep;
        }
    }

    // Tab 1 layout
    {
        int y = contentTop;
        MoveWindow(lblHkHint_, pad, y, w - pad * 2, DipToPx(24, dpi), TRUE);
        y += DipToPx(34, dpi);

        int lblW = DipToPx(170, dpi);
        int edtW = DipToPx(180, dpi);
        int hkRowH = DipToPx(30, dpi);
        for (int i = 0; i < 5; ++i) {
            MoveWindow(hkSlots_[i].lblHwnd, pad, y + DipToPx(5, dpi), lblW, rowH, TRUE);
            MoveWindow(hkSlots_[i].editHwnd, pad + lblW, y, edtW, hkRowH, TRUE);
            MoveWindow(hkSlots_[i].stateHwnd, pad + lblW + edtW + DipToPx(12, dpi), y + DipToPx(5, dpi),
                w - pad * 2 - lblW - edtW - DipToPx(12, dpi), rowH, TRUE);
            y += DipToPx(44, dpi);
        }
        y += DipToPx(10, dpi);
        MoveWindow(btnResetHotkeys_, pad + lblW, y, DipToPx(290, dpi), DipToPx(32, dpi), TRUE);
    }

    // Tab 2 layout
    {
        int y = contentTop;
        int lblW = DipToPx(140, dpi);
        MoveWindow(lblOcrTier_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        MoveWindow(cmbOcrTier_, pad + lblW, y, DipToPx(256, dpi), DipToPx(150, dpi), TRUE);
        int lx = pad + lblW + DipToPx(270, dpi);
        MoveWindow(lblOcrLang_, lx, y + DipToPx(4, dpi), DipToPx(92, dpi), rowH, TRUE);
        MoveWindow(edtOcrLang_, lx + DipToPx(92, dpi), y, w - pad - (lx + DipToPx(92, dpi)), rowH, TRUE);
        y += rowH + DipToPx(10, dpi);

        MoveWindow(chkCleanCjk_, pad, y, w - pad * 2, DipToPx(23, dpi), TRUE);
        y += DipToPx(27, dpi);
        MoveWindow(lblTierBStatus_, pad, y, w - pad * 2, DipToPx(22, dpi), TRUE);
        y += DipToPx(30, dpi);

        MoveWindow(lblApiUrl_, pad, y + DipToPx(4, dpi), DipToPx(230, dpi), rowH, TRUE);
        MoveWindow(edtApiUrl_, pad + DipToPx(230, dpi), y, w - pad * 2 - DipToPx(230, dpi), rowH, TRUE);
        y += rowH + DipToPx(10, dpi);

        MoveWindow(lblApiModel_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        MoveWindow(edtApiModel_, pad + lblW, y, DipToPx(210, dpi), rowH, TRUE);
        int tx = pad + lblW + DipToPx(224, dpi);
        MoveWindow(lblApiTimeout_, tx, y + DipToPx(4, dpi), DipToPx(102, dpi), rowH, TRUE);
        MoveWindow(edtApiTimeout_, tx + DipToPx(102, dpi), y, w - pad - (tx + DipToPx(102, dpi)), rowH, TRUE);
        y += rowH + DipToPx(10, dpi);

        int toggleW = DipToPx(60, dpi);
        MoveWindow(lblApiKey_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        MoveWindow(edtApiKey_, pad + lblW, y, w - pad * 2 - lblW - toggleW - DipToPx(6, dpi), rowH, TRUE);
        MoveWindow(btnToggleKey_, w - pad - toggleW, y, toggleW, rowH, TRUE);
        y += rowH + DipToPx(10, dpi);

        int promptH = DipToPx(56, dpi);
        MoveWindow(lblApiPrompt_, pad, y + DipToPx(4, dpi), lblW, rowH, TRUE);
        MoveWindow(edtApiPrompt_, pad + lblW, y, w - pad * 2 - lblW, promptH, TRUE);
        y += promptH + DipToPx(12, dpi);

        int testBtnW = DipToPx(132, dpi);
        int testBoxH = DipToPx(64, dpi);
        MoveWindow(btnTestApi_, pad, y, testBtnW, DipToPx(34, dpi), TRUE);
        MoveWindow(edtApiTestOut_, pad + testBtnW + DipToPx(8, dpi), y, w - pad * 2 - testBtnW - DipToPx(8, dpi), testBoxH, TRUE);
    }

    // Bottom action bar
    int footY = h - pad - DipToPx(32, dpi);
    int iniW = DipToPx(122, dpi);
    int saveW = DipToPx(108, dpi);
    int cancelW = DipToPx(82, dpi);
    MoveWindow(btnOpenIni_, pad, footY, iniW, DipToPx(32, dpi), TRUE);
    MoveWindow(btnCancel_, w - pad - cancelW, footY, cancelW, DipToPx(32, dpi), TRUE);
    MoveWindow(btnSave_, w - pad - cancelW - gap - saveW, footY, saveW, DipToPx(32, dpi), TRUE);
    MoveWindow(lblFooterStatus_, pad + iniW + DipToPx(10, dpi), footY + DipToPx(7, dpi),
        std::max(80, w - pad * 2 - iniW - saveW - cancelW - gap - DipToPx(20, dpi)), DipToPx(22, dpi), TRUE);
}

void SettingsWindow::RefreshHotkeyConflicts() {
    bool trayRunning = (FindWindowW(L"LiteSnip_TrayHostWindow", nullptr) != nullptr);
    for (int i = 0; i < 5; ++i) {
        auto& sl = hkSlots_[i];
        SetWindowTextW(sl.editHwnd, FormatHotkeyChord(sl.mod, sl.vk).c_str());

        bool dup = false;
        for (int j = 0; j < 5; ++j) {
            if (i != j && hkSlots_[j].mod == sl.mod && hkSlots_[j].vk == sl.vk) {
                dup = true;
                break;
            }
        }
        if (dup) {
            SetWindowTextW(sl.stateHwnd, L"⚠ 与其他功能重复");
            continue;
        }

        // If unchanged from currently active tray hotkey, tray owns it cleanly
        if (trayRunning && sl.mod == sl.origMod && sl.vk == sl.origVk) {
            SetWindowTextW(sl.stateHwnd, L"✓ 当前托盘已激活");
            continue;
        }

        // Probe OS hotkey availability cleanly and immediately release
        if (RegisterHotKey(hwnd_, 900 + i, sl.mod | MOD_NOREPEAT, sl.vk)) {
            UnregisterHotKey(hwnd_, 900 + i);
            SetWindowTextW(sl.stateHwnd, L"✓ 快捷键可用");
        } else {
            SetWindowTextW(sl.stateHwnd, L"⚠ 已被其他软件占用");
        }
    }
}

void SettingsWindow::ResetDefaultHotkeys() {
    const uint32_t defVks[5] = { 'A', 'S', 'D', 'R', 'O' };
    for (int i = 0; i < 5; ++i) {
        hkSlots_[i].mod = MOD_ALT;
        hkSlots_[i].vk = defVks[i];
    }
    RefreshHotkeyConflicts();
    SetWindowTextW(lblFooterStatus_, L"已恢复默认 Alt + A / S / D / R / O 组合键（点击「保存并生效」应用）。");
}

LRESULT CALLBACK SettingsWindow::HotkeyEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    int slotIdx = -1;
    WNDPROC orig = DefWindowProcW;
    if (self) {
        for (int i = 0; i < 5; ++i) {
            if (self->hkSlots_[i].editHwnd == hwnd) {
                slotIdx = i;
                orig = self->hkSlots_[i].origProc;
                break;
            }
        }
    }

    if (msg == WM_SETFOCUS && self && self->lblFooterStatus_) {
        SetWindowTextW(self->lblFooterStatus_, L"正在录制快捷键：请直接按下组合键（如 Alt+A、Ctrl+Shift+X）...");
    } else if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && self && slotIdx >= 0) {
        UINT vk = static_cast<UINT>(wp);
        if (vk == VK_TAB) {
            return CallWindowProcW(orig, hwnd, msg, wp, lp);
        }
        if (vk == VK_BACK || vk == VK_ESCAPE) {
            self->hkSlots_[slotIdx].mod = self->hkSlots_[slotIdx].origMod;
            self->hkSlots_[slotIdx].vk  = self->hkSlots_[slotIdx].origVk;
            self->RefreshHotkeyConflicts();
            return 0;
        }
        if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
            vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
            vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN) {
            return 0;
        }

        uint32_t mod = 0;
        if (GetKeyState(VK_CONTROL) & 0x8000) mod |= MOD_CONTROL;
        if (GetKeyState(VK_MENU) & 0x8000)    mod |= MOD_ALT;
        if (GetKeyState(VK_SHIFT) & 0x8000)   mod |= MOD_SHIFT;

        if (mod == 0 && !(vk >= VK_F1 && vk <= VK_F12)) {
            SetWindowTextW(self->lblFooterStatus_, L"⚠ 全局热键需包含 Ctrl / Alt / Shift 修饰键（或使用 F1~F12）。");
            return 0;
        }

        self->hkSlots_[slotIdx].mod = mod;
        self->hkSlots_[slotIdx].vk = vk;
        self->RefreshHotkeyConflicts();
        SetWindowTextW(self->lblFooterStatus_, L"已录制新快捷键，点击右下角「保存并生效」即可热更新到托盘。");
        return 0;
    } else if (msg == WM_CHAR || msg == WM_SYSCHAR) {
        return 0;
    }
    return CallWindowProcW(orig, hwnd, msg, wp, lp);
}

void SettingsWindow::BrowseSaveFolder() {
    ComPtr<IFileOpenDialog> dlg;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IFileOpenDialog), dlg.PutVoid())) && dlg) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(L"选择 LiteSnip 默认截图与录屏保存目录");
        if (SUCCEEDED(dlg->Show(hwnd_))) {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(dlg->GetResult(item.ReleaseAndGetAddressOf())) && item) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    SetWindowTextW(edtSaveDir_, pszPath);
                    CoTaskMemFree(pszPath);
                }
            }
        }
    }
}

void SettingsWindow::CancelApiTest() {
    apiCancel_.store(true);
    if (apiThread_.joinable()) {
        apiThread_.join();
    }
    apiCancel_.store(false);
    apiTesting_ = false;
}

void SettingsWindow::StartAsyncApiTest() {
    if (apiTesting_) return;
    std::wstring url = GetWndTextStr(edtApiUrl_);
    std::wstring key = GetWndTextStr(edtApiKey_);
    if (key.empty() && ocr_.apiKeyFromEnv) {
        key = ocr_.apiKey;
    }
    std::wstring model = GetWndTextStr(edtApiModel_);
    std::wstring prompt = GetWndTextStr(edtApiPrompt_);
    int timeoutMs = Clamp(_wtoi(GetWndTextStr(edtApiTimeout_).c_str()), 3000, 120000);

    if (url.empty()) {
        SetWindowTextW(edtApiTestOut_, L"✗ 请先填写 Tier D API 地址（例如 https://api.openai.com/v1/chat/completions）。");
        return;
    }

    CancelApiTest();
    apiTesting_ = true;
    EnableWindow(btnTestApi_, FALSE);
    SetWindowTextW(btnTestApi_, L"正在验活...");
    SetWindowTextW(edtApiTestOut_, L"正在向视觉大模型发送 520×110 双语测试图并测量真实端到端延迟...");

    OcrOptions opts{};
    opts.tier = OcrTier::TierD_VisionApi;
    opts.apiUrl = std::move(url);
    opts.apiKey = std::move(key);
    opts.apiModel = model.empty() ? L"gpt-4o-mini" : std::move(model);
    opts.apiPrompt = prompt;
    opts.apiTimeoutMs = timeoutMs;
    opts.cleanCjkSpaces = (SendMessageW(chkCleanCjk_, BM_GETCHECK, 0, 0) == BST_CHECKED);

    PixelBuffer probeImg = SynthesizeApiProbeImage();
    HWND target = hwnd_;
    apiThread_ = std::thread([this, img = std::move(probeImg), opts, target]() {
        OcrResult res = OcrEngine::RecognizeIsolated(img, opts, &apiCancel_);
        if (apiCancel_.load()) return;
        {
            std::lock_guard<std::mutex> lk(apiMutex_);
            apiTestResult_ = std::move(res);
        }
        PostMessageW(target, WM_APP_API_TEST_DONE, 0, 0);
    });
}

bool SettingsWindow::SaveAllSettings() {
    std::wstring dir = GetWndTextStr(edtSaveDir_);
    if (dir.empty()) dir = GetDefaultScreenshotsDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    snip_.saveDir = dir;

    if (!formatOptions_.empty()) {
        int fmtIdx = Clamp(static_cast<int>(SendMessageW(cmbFormat_, CB_GETCURSEL, 0, 0)),
                           0, static_cast<int>(formatOptions_.size()) - 1);
        snip_.defaultFormat = formatOptions_[fmtIdx];
    } else {
        snip_.defaultFormat = L"png";
    }
    snip_.jpegQuality = Clamp(_wtoi(GetWndTextStr(edtJpegQ_).c_str()), 10, 100);

    const int fpsOpts[] = { 15, 24, 30, 60 };
    int fpsIdx = Clamp(static_cast<int>(SendMessageW(cmbFps_, CB_GETCURSEL, 0, 0)), 0, 3);
    snip_.recordFps = fpsOpts[fpsIdx];

    snip_.hijackSystemHotkeys = (SendMessageW(chkHijackSys_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.instantCopyOnRelease = (SendMessageW(chkInstantCopy_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.showCopyFeedback = (SendMessageW(chkCopyFeedback_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.autoCopyOnCapture = (SendMessageW(chkAutoCopy_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.autoSaveOnCapture = (SendMessageW(chkAutoSave_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.beautifyShadow = (SendMessageW(chkBeautify_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.recordCursor = (SendMessageW(chkRecCursor_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    snip_.copyVideoFileOnStop = (SendMessageW(chkRecCopyFile_, BM_GETCHECK, 0, 0) == BST_CHECKED);

    snip_.hkRegionMod = hkSlots_[0].mod; snip_.hkRegionVk = hkSlots_[0].vk;
    snip_.hkFullMod   = hkSlots_[1].mod; snip_.hkFullVk   = hkSlots_[1].vk;
    snip_.hkDelayMod  = hkSlots_[2].mod; snip_.hkDelayVk  = hkSlots_[2].vk;
    snip_.hkRecordMod = hkSlots_[3].mod; snip_.hkRecordVk = hkSlots_[3].vk;
    snip_.hkOcrMod    = hkSlots_[4].mod; snip_.hkOcrVk    = hkSlots_[4].vk;

    int tierIdx = Clamp(static_cast<int>(SendMessageW(cmbOcrTier_, CB_GETCURSEL, 0, 0)), 0, 3);
    ocr_.defaultTier = static_cast<OcrTier>(tierIdx);
    ocr_.lang = GetWndTextStr(edtOcrLang_);
    if (ocr_.lang.empty()) ocr_.lang = L"zh-Hans-CN";
    ocr_.cleanCjkSpaces = (SendMessageW(chkCleanCjk_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    ocr_.apiUrl = GetWndTextStr(edtApiUrl_);
    ocr_.apiModel = GetWndTextStr(edtApiModel_);
    if (ocr_.apiModel.empty()) ocr_.apiModel = L"gpt-4o-mini";
    std::wstring enteredKey = GetWndTextStr(edtApiKey_);
    if (enteredKey.empty() && ocr_.apiKeyFromEnv) {
        ocr_.apiKeyFromEnv = true; // preserve LITE_OCR_API_KEY env var without writing plaintext to INI
    } else {
        ocr_.apiKey = std::move(enteredKey);
        ocr_.apiKeyFromEnv = false;
    }
    ocr_.apiTimeoutMs = Clamp(_wtoi(GetWndTextStr(edtApiTimeout_).c_str()), 3000, 120000);
    std::wstring prompt = GetWndTextStr(edtApiPrompt_);
    if (!prompt.empty()) ocr_.apiPrompt = prompt;

    SettingsStore::SaveSnip(snip_);
    SettingsStore::SaveOcr(ocr_);

    bool wantAutoRun = (SendMessageW(chkAutoRun_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (wantAutoRun != origAutoRun_) {
        ApplyAutoRunRegistry(wantAutoRun);
    }

    // Notify live tray daemon to reload settings & re-bind global hotkeys immediately!
    HWND trayHwnd = FindWindowW(L"LiteSnip_TrayHostWindow", nullptr);
    if (trayHwnd && IsWindow(trayHwnd)) {
        PostMessageW(trayHwnd, WM_APP_TRAY_RELOAD_SETTINGS, 0, 0);
    }
    return true;
}

void SettingsWindow::CaptureVerifySnapshot() {
    if (verifyOutPng_.empty() || !hwnd_) return;
    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0) return;

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (memDc && dib && bits) {
        HGDIOBJ old = SelectObject(memDc, dib);
        if (!PrintWindow(hwnd_, memDc, PW_RENDERFULLCONTENT)) {
            BitBlt(memDc, 0, 0, w, h, screenDc, wr.left, wr.top, SRCCOPY);
        }
        PixelBuffer pb;
        pb.Allocate(w, h, false);
        std::memcpy(pb.pixels.data(), bits, pb.pixels.size());
        for (int y = 0; y < h; ++y) {
            uint8_t* row = pb.Row(y);
            for (int x = 0; x < w; ++x) row[x * 4 + 3] = 255;
        }
        ImageCodec::SaveImageFile(pb, verifyOutPng_, ImageSaveFormat::Png);
        SelectObject(memDc, old);
    }
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        if (bgBrush_) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            FillRect(reinterpret_cast<HDC>(wp), &rc, bgBrush_);
            return 1;
        }
        break;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (bgBrush_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, dark_ ? RGB(226, 232, 242) : RGB(24, 28, 36));
            SetBkColor(hdc, dark_ ? RGB(28, 30, 36) : RGB(246, 247, 251));
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        break;

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (editBrush_) {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, dark_ ? RGB(240, 244, 250) : RGB(20, 24, 30));
            SetBkColor(hdc, dark_ ? RGB(20, 22, 27) : RGB(255, 255, 255));
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        break;

    case WM_SETTINGCHANGE: {
        RefreshThemeCache();
        ApplyThemeBrushes();
        ApplyWin11WindowStyle(hwnd_, dark_, false, true);
        EnumChildWindows(hwnd_, [](HWND child, LPARAM lp) -> BOOL {
            ApplyDarkControlTheme(child, lp != 0);
            return TRUE;
        }, dark_ ? 1 : 0);
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;
    }

    case WM_DPICHANGED: {
        const auto* rc = reinterpret_cast<const RECT*>(lp);
        if (rc) {
            SetWindowPos(hwnd_, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        RecreateFonts(GetWindowDpiScale(hwnd_));
        LayoutControls();
        InvalidateRect(hwnd_, nullptr, TRUE);
        return 0;
    }

    case WM_APP_API_TEST_DONE: {
        apiTesting_ = false;
        EnableWindow(btnTestApi_, TRUE);
        SetWindowTextW(btnTestApi_, L"发送测试图验活");
        OcrResult res;
        {
            std::lock_guard<std::mutex> lk(apiMutex_);
            res = std::move(apiTestResult_);
        }
        if (res.success && !res.fullText.empty()) {
            std::wstring preview = res.fullText;
            for (wchar_t& ch : preview) {
                if (ch == L'\r' || ch == L'\n') ch = L' ';
            }
            if (preview.size() > 120) preview = preview.substr(0, 120) + L"...";
            std::wstring out = L"✓ API 验活成功 | 端到端耗时 " + std::to_wstring(res.elapsedMs) +
                L" ms\r\n识别结果: " + preview;
            SetWindowTextW(edtApiTestOut_, out.c_str());
        } else {
            std::wstring err = !res.errorMessage.empty() ? res.errorMessage : L"返回内容为空，请检查模型是否支持视觉输入 (image_url)";
            SetWindowTextW(edtApiTestOut_, (L"✗ 验活失败: " + err).c_str());
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        switch (id) {
        case ID_TAB_CAPTURE: SwitchTab(0); return 0;
        case ID_TAB_HOTKEYS: SwitchTab(1); return 0;
        case ID_TAB_OCR:     SwitchTab(2); return 0;
        case ID_BROWSE_DIR:  BrowseSaveFolder(); return 0;
        case ID_OPEN_SAVEDIR: {
            std::wstring dir = GetWndTextStr(edtSaveDir_);
            if (!dir.empty()) {
                CreateDirectoryW(dir.c_str(), nullptr);
                ShellExecuteW(hwnd_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }
        case ID_RESET_HOTKEYS: ResetDefaultHotkeys(); return 0;
        case ID_TOGGLE_KEY_MASK:
            keyMasked_ = !keyMasked_;
            SendMessageW(edtApiKey_, EM_SETPASSWORDCHAR, keyMasked_ ? L'*' : 0, 0);
            SetWindowTextW(btnToggleKey_, keyMasked_ ? L"显示" : L"隐藏");
            InvalidateRect(edtApiKey_, nullptr, TRUE);
            return 0;
        case ID_TEST_API:
            StartAsyncApiTest();
            return 0;
        case ID_OPEN_RAW_INI:
            SettingsStore::EnsureOcrIniTemplate();
            ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + SettingsStore::GetIniPath() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return 0;
        case ID_SAVE_OK:
            SaveAllSettings();
            done_ = true;
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        case ID_CANCEL_CLOSE:
            done_ = true;
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_TIMER:
        if (wp == kVerifySettingsTimer) {
            KillTimer(hwnd_, kVerifySettingsTimer);
            if (verifyPending_) {
                CaptureVerifySnapshot();
                verifyPending_ = false;
            }
            done_ = true;
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
        return 0;

    case WM_CLOSE:
        done_ = true;
        DestroyWindow(hwnd_);
        return 0;

    case WM_DESTROY:
        CancelApiTest();
        for (auto& sl : hkSlots_) {
            if (sl.editHwnd && sl.origProc) {
                SetWindowLongPtrW(sl.editHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(sl.origProc));
                sl.origProc = nullptr;
            }
        }
        if (titleFont_) { DeleteObject(titleFont_); titleFont_ = nullptr; }
        if (uiFont_)    { DeleteObject(uiFont_);    uiFont_ = nullptr; }
        if (boldFont_)  { DeleteObject(boldFont_);  boldFont_ = nullptr; }
        if (bgBrush_)   { DeleteObject(bgBrush_);   bgBrush_ = nullptr; }
        if (editBrush_) { DeleteObject(editBrush_); editBrush_ = nullptr; }
        hwnd_ = nullptr;
        done_ = true;
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace lite
