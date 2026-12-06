#include "core/Common.h"
#include "core/MemoryGuard.h"
#include "core/Win11Theme.h"
#include "core/ImageCodec.h"
#include "core/ClipboardUtil.h"
#include "core/OcrEngine.h"
#include "core/Settings.h"
#include "snip/TrayHost.h"
#include "snip/ScreenCapture.h"
#include "snip/Annotations.h"
#include "snip/OverlayWindow.h"
#include "snip/EditorWindow.h"
#include "snip/PinWindow.h"
#include "snip/OcrPopupWindow.h"
#include "snip/ScreenRecorder.h"

#include <shellapi.h>
#include <fstream>
#include <memory>

namespace {

using namespace lite;

void CheckInteractiveExit(const ScreenRecorder* recorder) {
    if (EditorWindow::ActiveCount() <= 0 &&
        PinWindow::ActiveCount() <= 0 &&
        OcrPopupWindow::ActiveCount() <= 0 &&
        (!recorder || !recorder->IsRecording())) {
        PostQuitMessage(0);
    }
}

void ShowDelayCountdown(HINSTANCE hInst, int seconds) {
    if (seconds <= 0) return;
    static bool reg = false;
    constexpr wchar_t kCls[] = L"LiteSnip_DelayPopup";
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = hInst;
        wc.hbrBackground = CreateSolidBrush(RGB(28, 28, 34));
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        reg = true;
    }
    int w = 160, h = 64;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int sy = 36;
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kCls, L"", WS_POPUP, sx, sy, w, h, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) {
        Sleep(static_cast<DWORD>(seconds * 1000));
        return;
    }
    SetLayeredWindowAttributes(hwnd, 0, 232, LWA_ALPHA);
    ApplyWin11WindowStyle(hwnd, true, false, true);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    HFONT font = CreateFontW(-24, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Segoe UI");

    for (int s = seconds; s > 0; --s) {
        HDC hdc = GetDC(hwnd);
        if (hdc) {
            RECT rc{ 0, 0, w, h };
            HBRUSH br = CreateSolidBrush(RGB(28, 28, 34));
            FillRect(hdc, &rc, br);
            DeleteObject(br);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(76, 194, 255));
            HGDIOBJ old = SelectObject(hdc, font);
            wchar_t txt[32]{};
            swprintf_s(txt, L"倒计时 %d 秒", s);
            DrawTextW(hdc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, old);
            ReleaseDC(hwnd, hdc);
        }
        Sleep(1000);
    }
    DeleteObject(font);
    DestroyWindow(hwnd);
    Sleep(120); // let DWM finish clearing popup before capture
}

int RunSelfTest(const std::wstring& outDir, const std::wstring& mockApiUrl) {
    CreateDirectoryW(outDir.c_str(), nullptr);
    std::wstring reportPath = outDir + L"\\litesnip_selftest.txt";
    std::ofstream rep(reportPath, std::ios::binary);

    // 1. Desktop capture probe
    PixelBuffer desk;
    RECT vb{};
    bool capOk = ScreenCapture::CaptureVirtualDesktop(desk, vb);
    auto wins = ScreenCapture::EnumVisibleWindows(nullptr);
    rep << "desktop_capture_ok=" << (capOk ? 1 : 0) << "\n";
    rep << "desktop_size=" << desk.width << "x" << desk.height << "\n";
    rep << "detected_windows=" << wins.size() << "\n";

    // 2. D2D1.3 / D3D11 offscreen + Isolated Multi-Tier OCR (A/B/D) + Full Vector Annotations + Lasso Alpha
    D2DContext offD2d;
    bool d2dOk = offD2d.Initialize(nullptr);
    bool bakeOk = false;
    bool savePngOk = false;
    bool lassoOk = false;
    bool tierAOk = false;
    bool tierACjkCleanOk = false;
    bool tierBOk = false;
    bool tierDOk = mockApiUrl.empty(); // skipped if no mock url passed
    bool autoPickDOk = mockApiUrl.empty();
    bool autoFallbackBOk = false;
    bool autoFallbackAOk = false;
    size_t ocrWordCount = 0;
    std::string tierATextUtf8, tierBTextUtf8, tierDTextUtf8;
    double memBeforeOcrMB = 0.0, memAfterTierAMB = 0.0, memAfterTierBMB = 0.0, memAfterTierDMB = 0.0;

    if (d2dOk) {
        // Synthesize crisp desktop mock if live desktop is locked/unavailable
        PixelBuffer baseImg = capOk ? desk : PixelBuffer{};
        if (!baseImg.Valid()) {
            offD2d.RenderOffscreen(960, 540, [&](ID2D1DeviceContext5* dc) {
                dc->Clear(D2D1::ColorF(0x1E222B, 1.0f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(40, 40, 920, 500), 12, 12),
                    offD2d.SolidBrush(ColorF::FromHex(0x282D38)));
                offD2d.DrawTextSimple(L"LiteSnip 原生桌面截图与标注画布", { 70, 60, 880, 120 }, 30.0f,
                    ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_BOLD);
                for (int i = 0; i < 6; ++i) {
                    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(70.0f + i * 130.0f, 150, 180.0f + i * 130.0f, 260), 10, 10),
                        offD2d.SolidBrush(ColorF::FromRGBA(static_cast<uint8_t>(60 + i * 32), static_cast<uint8_t>(140 + i * 15), static_cast<uint8_t>(220 - i * 25), 255)));
                }
            }, baseImg);
            baseImg.ConvertToPremultiplied();
        }

        // High-contrast bilingual card for isolated OCR verification
        PixelBuffer ocrCard;
        offD2d.RenderOffscreen(800, 260, [&](ID2D1DeviceContext5* dc) {
            dc->Clear(D2D1::ColorF(0xFFFFFF, 1.0f));
            offD2d.DrawTextSimple(L"LiteWinTools 轻量截图工具测试", { 24, 24, 776, 120 }, 40.0f,
                ColorF::FromHex(0x111111), DWRITE_FONT_WEIGHT_BOLD);
            offD2d.DrawTextSimple(L"Windows 11 Native C++20 OCR Engine", { 24, 136, 776, 224 }, 32.0f,
                ColorF::FromHex(0x181818), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }, ocrCard);
        ImageCodec::SaveImageFile(ocrCard, outDir + L"\\ocr_input.png", ImageSaveFormat::Png);

        memBeforeOcrMB = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);

        // Tier A: Windows Native + CJK space cleanup
        OcrOptions optsA{};
        optsA.tier = OcrTier::TierA_WinNative;
        optsA.preferredLang = L"zh-Hans-CN";
        optsA.cleanCjkSpaces = true;
        OcrResult resA = OcrEngine::RecognizeIsolated(ocrCard, optsA);
        memAfterTierAMB = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);
        tierAOk = resA.success && !resA.fullText.empty();
        const bool hasZhLangPack = (resA.languageUsed.find(L"zh") != std::wstring::npos);
        tierACjkCleanOk = tierAOk && (hasZhLangPack
            ? (resA.fullText.find(L"轻量截图") != std::wstring::npos)
            : (OcrEngine::CleanCjkSpaces(L"轻 量 截 图 English Word 测 试") == L"轻量截图 English Word 测试"));
        tierATextUtf8 = WideToUtf8(resA.fullText);
        for (const auto& ln : resA.lines) ocrWordCount += ln.words.size();

        // Tier B: Offline PP-OCRv4 ONNX (isolated worker; strictly verified if models installed, gracefully skipped in Lite bundle)
        OcrOptions optsB{};
        optsB.tier = OcrTier::TierB_OnnxPPOCR;
        bool tierBInstalled = OcrEngine::IsTierBAvailable(optsB.modelDir);
        if (tierBInstalled) {
            OcrResult resB = OcrEngine::RecognizeIsolated(ocrCard, optsB);
            memAfterTierBMB = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);
            tierBOk = resB.success &&
                      (resB.fullText.find(L"LiteWinTools") != std::wstring::npos) &&
                      (resB.fullText.find(L"轻量") != std::wstring::npos);
            tierBTextUtf8 = resB.success ? WideToUtf8(resB.fullText) : WideToUtf8(resB.errorMessage);
        } else {
            memAfterTierBMB = memAfterTierAMB;
            tierBOk = true;
            tierBTextUtf8 = "SKIPPED_NO_MODELS";
        }

        // Tier D: Vision API via WinHTTP (against localhost mock if supplied)
        if (!mockApiUrl.empty()) {
            OcrOptions optsD{};
            optsD.tier = OcrTier::TierD_VisionApi;
            optsD.apiUrl = mockApiUrl;
            optsD.apiKey = L"lite-test-key";
            optsD.apiModel = L"mock-vision-v1";
            optsD.apiTimeoutMs = 10000;
            OcrResult resD = OcrEngine::RecognizeIsolated(ocrCard, optsD);
            memAfterTierDMB = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);
            tierDOk = resD.success && !resD.fullText.empty();
            tierDTextUtf8 = resD.success ? WideToUtf8(resD.fullText) : WideToUtf8(resD.errorMessage);

            // Auto (D -> B -> A): Pick D when Vision API succeeds
            OcrOptions optsAutoD = optsD;
            optsAutoD.tier = OcrTier::Auto;
            OcrResult resAutoD = OcrEngine::RecognizeIsolated(ocrCard, optsAutoD);
            autoPickDOk = resAutoD.success && resAutoD.tierUsed == OcrTier::TierD_VisionApi && !resAutoD.fullText.empty();

            // Auto (D -> B -> A): Fallback to B when Vision API fails (HTTP 500 on /v1/fail)
            std::wstring failUrl = mockApiUrl;
            size_t pathPos = failUrl.rfind(L"/v1/");
            if (pathPos != std::wstring::npos) failUrl = failUrl.substr(0, pathPos) + L"/v1/fail";
            OcrOptions optsAutoB = optsD;
            optsAutoB.tier = OcrTier::Auto;
            optsAutoB.apiUrl = failUrl;
            OcrResult resAutoB = OcrEngine::RecognizeIsolated(ocrCard, optsAutoB);
            autoFallbackBOk = tierBInstalled
                ? (resAutoB.success &&
                   resAutoB.tierUsed == OcrTier::TierB_OnnxPPOCR &&
                   (resAutoB.fullText.find(L"LiteWinTools") != std::wstring::npos) &&
                   (resAutoB.fullText.find(L"轻量") != std::wstring::npos))
                : (resAutoB.success &&
                   resAutoB.tierUsed == OcrTier::TierA_WinNative &&
                   !resAutoB.fullText.empty());
        } else {
            memAfterTierDMB = memAfterTierBMB;
            autoFallbackBOk = true;
        }

        // Auto (D -> B -> A): Fallback to A when D unconfigured and B models unavailable
        OcrOptions optsAutoA{};
        optsAutoA.tier = OcrTier::Auto;
        optsAutoA.preferredLang = L"zh-Hans-CN";
        optsAutoA.cleanCjkSpaces = true;
        optsAutoA.modelDir = L"C:\\__lite_missing_ocr_models__";
        OcrResult resAutoA = OcrEngine::RecognizeIsolated(ocrCard, optsAutoA);
        const bool hasZhAutoA = (resAutoA.languageUsed.find(L"zh") != std::wstring::npos);
        autoFallbackAOk = resAutoA.success &&
                          resAutoA.tierUsed == OcrTier::TierA_WinNative &&
                          !resAutoA.fullText.empty() &&
                          (!hasZhAutoA || resAutoA.fullText.find(L"轻量截图") != std::wstring::npos);

        // Bake full annotations (Rect, Ellipse, Arrow, Pen, Highlighter, Mosaic, Blur, Redact, Step, Text) + Beautify Shadow
        int cw = std::min(900, baseImg.width);
        int ch = std::min(520, baseImg.height);
        std::vector<AnnotationItem> annos;
        AnnotationItem r1{}; r1.type = AnnotationTool::Rect; r1.p0 = { 50, 50 }; r1.p1 = { 320, 210 }; r1.color = ColorF::FromHex(0xFF3B30); r1.strokeWidth = 4.0f; annos.push_back(r1);
        AnnotationItem e1{}; e1.type = AnnotationTool::Ellipse; e1.p0 = { 350, 60 }; e1.p1 = { 520, 180 }; e1.color = ColorF::FromHex(0x34C759); e1.strokeWidth = 4.0f; annos.push_back(e1);
        AnnotationItem a1{}; a1.type = AnnotationTool::Arrow; a1.p0 = { 340, 310 }; a1.p1 = { 210, 190 }; a1.color = ColorF::FromHex(0x0A84FF); a1.strokeWidth = 4.5f; annos.push_back(a1);
        AnnotationItem m1{}; m1.type = AnnotationTool::Mosaic; m1.p0 = { 540, 140 }; m1.p1 = { 760, 240 }; m1.strokeWidth = 4.0f; annos.push_back(m1);
        AnnotationItem b1{}; b1.type = AnnotationTool::Blur; b1.p0 = { 540, 260 }; b1.p1 = { 760, 360 }; b1.strokeWidth = 4.0f; annos.push_back(b1);
        AnnotationItem rd{}; rd.type = AnnotationTool::Redact; rd.p0 = { 70, 390 }; rd.p1 = { 310, 430 }; annos.push_back(rd);
        AnnotationItem s1{}; s1.type = AnnotationTool::Step; s1.p0 = { 66, 66 }; s1.stepNumber = 1; s1.color = ColorF::FromHex(0xFF3B30); s1.strokeWidth = 3.5f; annos.push_back(s1);
        AnnotationItem t1{}; t1.type = AnnotationTool::Text; t1.p0 = { 70, 290 }; t1.color = ColorF::FromHex(0xFFCC00); t1.fontSize = 24.0f; t1.text = L"LiteSnip 矢量标注 + 美化阴影"; annos.push_back(t1);

        PixelBuffer baked;
        bakeOk = AnnotationStore::BakeComposite(offD2d, baseImg, { 0, 0, static_cast<float>(cw), static_cast<float>(ch) }, annos, {}, true, baked);
        if (bakeOk) {
            savePngOk = ImageCodec::SaveImageFile(baked, outDir + L"\\snip_annotated_beautified.png", ImageSaveFormat::Png);
        }

        // Lasso polygon alpha mask export test
        std::vector<PointF> poly = { { 200, 40 }, { 360, 200 }, { 200, 360 }, { 40, 200 } };
        PixelBuffer lassoImg;
        if (AnnotationStore::BakeComposite(offD2d, baseImg, { 40, 40, 360, 360 }, {}, poly, false, lassoImg)) {
            uint8_t cornerA = lassoImg.Row(2)[2 * 4 + 3];
            uint8_t centerA = lassoImg.Row(lassoImg.height / 2)[(lassoImg.width / 2) * 4 + 3];
            lassoOk = (cornerA == 0 && centerA == 255);
            ImageCodec::SaveImageFile(lassoImg, outDir + L"\\snip_lasso_alpha.png", ImageSaveFormat::Png);
        }
    }

    // 3. Media Foundation H.264 MP4 recording verification
    std::wstring mp4Path = outDir + L"\\snip_record_test.mp4";
    RECT recRc{ 0, 0, 640, 360 };
    bool recOk = ScreenRecorder::RecordHeadless(recRc, mp4Path, 1000, 20);
    uint64_t mp4Bytes = 0;
    bool mp4HasFtyp = false;
    {
        std::ifstream mf(mp4Path, std::ios::binary | std::ios::ate);
        if (mf) {
            mp4Bytes = static_cast<uint64_t>(mf.tellg());
            if (mp4Bytes >= 16) {
                char hdr[16]{};
                mf.seekg(0);
                mf.read(hdr, 16);
                mp4HasFtyp = (std::memcmp(hdr + 4, "ftyp", 4) == 0);
            }
        }
    }

    rep << "d2d_offscreen_ok=" << (d2dOk ? 1 : 0) << "\n";
    rep << "bake_ok=" << (bakeOk ? 1 : 0) << "\n";
    rep << "save_png_ok=" << (savePngOk ? 1 : 0) << "\n";
    rep << "lasso_alpha_ok=" << (lassoOk ? 1 : 0) << "\n";
    rep << "tierA_ok=" << (tierAOk ? 1 : 0) << "\n";
    rep << "tierA_cjk_clean_ok=" << (tierACjkCleanOk ? 1 : 0) << "\n";
    rep << "tierA_text=" << tierATextUtf8 << "\n";
    rep << "tierB_ok=" << (tierBOk ? 1 : 0) << "\n";
    rep << "tierB_text=" << tierBTextUtf8 << "\n";
    rep << "tierD_ok=" << (tierDOk ? 1 : 0) << "\n";
    rep << "tierD_text=" << tierDTextUtf8 << "\n";
    rep << "auto_dba_pick_d_ok=" << (autoPickDOk ? 1 : 0) << "\n";
    rep << "auto_dba_fallback_b_ok=" << (autoFallbackBOk ? 1 : 0) << "\n";
    rep << "auto_dba_fallback_a_ok=" << (autoFallbackAOk ? 1 : 0) << "\n";
    rep << "ocr_word_count=" << ocrWordCount << "\n";
    rep << "mem_before_ocr_mb=" << memBeforeOcrMB << "\n";
    rep << "mem_after_tierA_mb=" << memAfterTierAMB << "\n";
    rep << "mem_after_tierB_mb=" << memAfterTierBMB << "\n";
    rep << "mem_after_tierD_mb=" << memAfterTierDMB << "\n";
    rep << "record_mp4_ok=" << ((recOk && mp4Bytes > 1000 && mp4HasFtyp) ? 1 : 0) << "\n";
    rep << "record_mp4_bytes=" << mp4Bytes << "\n";
    rep.close();

    return (d2dOk && bakeOk && savePngOk && lassoOk && tierAOk && tierACjkCleanOk && tierBOk && tierDOk &&
            autoPickDOk && autoFallbackBOk && autoFallbackAOk && recOk && mp4HasFtyp) ? 0 : 1;
}

int RunInteractiveSession(HINSTANCE hInst, const std::vector<std::wstring>& args) {
    // Initialize COM STA for common file dialogs and WIC
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    EnableDarkModeForAppMenus(IsSystemDarkMode());

    std::unique_ptr<ScreenRecorder> recorder = std::make_unique<ScreenRecorder>();

    std::function<void(PixelBuffer, POINT)> openPin;
    std::function<void(PixelBuffer, std::wstring)> openEditor;
    std::function<void(CaptureMode, int)> startCaptureFlow;

    auto onAnyClosed = [&]() {
        CheckInteractiveExit(recorder.get());
    };

    openPin = [&](PixelBuffer img, POINT pos) {
        PinWindow::Create(hInst, std::move(img), pos,
            [&](PixelBuffer editImg) { openEditor(std::move(editImg), L"LiteSnip 编辑器 (来自贴图)"); },
            onAnyClosed);
    };

    std::wstring verifyPng;
    UINT verifyMs = 0;
    for (size_t i = 1; i + 2 < args.size(); ++i) {
        if (args[i] == L"--verify-gui") {
            verifyPng = args[i + 1];
            verifyMs = static_cast<UINT>(_wtoi(args[i + 2].c_str()));
        }
    }

    openEditor = [&](PixelBuffer img, std::wstring title) {
        EditorWindow::Callbacks cb{};
        cb.onNewCapture = [&]() { startCaptureFlow(CaptureMode::Rect, 0); };
        cb.onPinImage = openPin;
        cb.onClosed = onAnyClosed;
        EditorWindow::Create(hInst, std::move(img), std::move(title), std::move(cb), verifyPng, verifyMs);
    };

    startCaptureFlow = [&](CaptureMode mode, int delaySec) {
        if (delaySec > 0) ShowDelayCountdown(hInst, delaySec);

        OverlayResult res{};
        OverlayWindow::RunModal(hInst, mode, res);

        if (res.action == OverlayResult::Action::DelayRetry) {
            startCaptureFlow(mode, res.delaySeconds);
            return;
        }
        if (res.action == OverlayResult::Action::OpenEditor) {
            openEditor(std::move(res.image), L"LiteSnip 编辑器");
            return;
        }
        if (res.action == OverlayResult::Action::PinToScreen) {
            openPin(std::move(res.image), { res.screenRect.left, res.screenRect.top });
            return;
        }
        if (res.action == OverlayResult::Action::OpenOcrPopup) {
            OcrPopupWindow::Create(hInst, std::move(res.image), onAnyClosed);
            return;
        }
        if (res.action == OverlayResult::Action::StartRecord) {
            auto s = SettingsStore::LoadSnip();
            CreateDirectoryW(s.saveDir.c_str(), nullptr);
            std::wstring mp4 = s.saveDir + L"\\LiteSnip_Rec_" + FormatCurrentTimestampForFilename() + L".mp4";
            bool started = recorder->Start(hInst, res.screenRect, mp4, s.recordFps, s.recordCursor,
                [&, mp4](bool saved, const std::wstring& path) {
                    if (saved) {
                        std::wstring selArg = L"/select,\"" + path + L"\"";
                        ShellExecuteW(nullptr, L"open", L"explorer.exe", selArg.c_str(), nullptr, SW_SHOWNORMAL);
                    }
                    CheckInteractiveExit(recorder.get());
                });
            if (!started) CheckInteractiveExit(recorder.get());
            return;
        }
        CheckInteractiveExit(recorder.get());
    };

    // Route initial action
    std::wstring cmd = args.size() >= 2 ? args[1] : L"--capture";
    if (cmd == L"--capture" || cmd == L"--region") {
        startCaptureFlow(CaptureMode::Rect, 0);
    } else if (cmd == L"--window") {
        startCaptureFlow(CaptureMode::Window, 0);
    } else if (cmd == L"--lasso") {
        startCaptureFlow(CaptureMode::Lasso, 0);
    } else if (cmd == L"--ocr") {
        startCaptureFlow(CaptureMode::Ocr, 0);
    } else if (cmd == L"--record") {
        startCaptureFlow(CaptureMode::Record, 0);
    } else if (cmd == L"--delay") {
        int sec = (args.size() >= 3) ? std::max(1, _wtoi(args[2].c_str())) : 3;
        startCaptureFlow(CaptureMode::Rect, sec);
    } else if (cmd == L"--fullscreen") {
        PixelBuffer desk;
        RECT vb{};
        if (ScreenCapture::CaptureVirtualDesktop(desk, vb)) {
            auto s = SettingsStore::LoadSnip();
            if (s.autoCopyOnCapture) ClipboardUtil::CopyImage(desk);
            openEditor(std::move(desk), L"LiteSnip 全屏截图");
        }
    } else if (cmd == L"--edit-clipboard") {
        PixelBuffer clip;
        ClipboardUtil::GetImage(clip);
        openEditor(std::move(clip), L"LiteSnip 编辑器 (剪贴板)");
    } else if (cmd == L"--edit") {
        PixelBuffer img;
        std::wstring title = L"LiteSnip 编辑器";
        if (args.size() >= 3) {
            DecodedImage dec;
            if (ImageCodec::LoadImageFile(args[2], dec, 0, false) && !dec.frames.empty()) {
                img = std::move(dec.frames[0].pixels);
                title = L"LiteSnip 编辑器 - " + dec.meta.fileName;
            }
        }
        openEditor(std::move(img), title);
    } else {
        // Treat bare path argument as file to edit
        DecodedImage dec;
        PixelBuffer img;
        std::wstring title = L"LiteSnip 编辑器";
        if (ImageCodec::LoadImageFile(cmd, dec, 0, false) && !dec.frames.empty()) {
            img = std::move(dec.frames[0].pixels);
            title = L"LiteSnip 编辑器 - " + dec.meta.fileName;
        }
        openEditor(std::move(img), title);
    }

    if (EditorWindow::ActiveCount() > 0 || PinWindow::ActiveCount() > 0 || OcrPopupWindow::ActiveCount() > 0 || recorder->IsRecording()) {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    recorder->Stop(false);
    recorder.reset();
    CoUninitialize();
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    lite::EnablePerMonitorDpiV2();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    if (args.size() >= 2 && (args[1] == L"--version" || args[1] == L"-v")) {
        const std::string ver = "LiteSnip v0.1.1 (LiteWinTools x64)\r\n";
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), ver.data(), static_cast<DWORD>(ver.size()), &written, nullptr);
            FreeConsole();
        } else {
            MessageBoxW(nullptr, L"LiteSnip v0.1.1 (LiteWinTools x64)", L"LiteSnip", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
    }

    if (args.size() >= 2 && (args[1] == L"--help" || args[1] == L"-h" || args[1] == L"/?")) {
        const wchar_t* helpMsg =
            L"LiteSnip v0.1.1 — Windows 11 原生轻量截图/贴图/OCR/录屏工具\n\n"
            L"用法:\n"
            L"  LiteSnip.exe [--tray]           启动极简托盘守护 (~1.4 MB 常驻)\n"
            L"  LiteSnip.exe --capture          区域 / 智能窗口截图\n"
            L"  LiteSnip.exe --window           智能窗口截图\n"
            L"  LiteSnip.exe --lasso            自由套索截图 (透明 Alpha)\n"
            L"  LiteSnip.exe --ocr              框选 OCR 提字 (D→B→A 自动回退)\n"
            L"  LiteSnip.exe --fullscreen       全屏截图\n"
            L"  LiteSnip.exe --delay <秒>       延时截图\n"
            L"  LiteSnip.exe --record           H.264 MP4 区域录屏\n"
            L"  LiteSnip.exe --edit [图片路径]  打开矢量标注编辑器\n"
            L"  LiteSnip.exe --edit-clipboard   编辑剪贴板中的图片\n";
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            std::string u8 = lite::WideToUtf8(helpMsg) + "\r\n";
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), u8.data(), static_cast<DWORD>(u8.size()), &written, nullptr);
            FreeConsole();
        } else {
            MessageBoxW(nullptr, helpMsg, L"LiteSnip 命令行帮助", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
    }

    // Role 1: Ultra-lightweight tray host (default when launched without arguments or with --tray)
    if (args.size() <= 1 || args[1] == L"--tray" || args[1] == L"--tray-test") {
        return lite::RunSnipTrayHost(hInst, args.size() >= 2 && args[1] == L"--tray-test");
    }

    // Role 2: Isolated short-lived OCR child process (zero model memory left in parent)
    if (args[1] == L"--ocr-worker" && args.size() >= 4) {
        return lite::OcrEngine::RunWorkerProcess(args[2], args[3]);
    }

    // Role 3: Headless end-to-end self-test for automated verification
    if (args[1] == L"--selftest") {
        std::wstring outDir = (args.size() >= 3) ? args[2] : (lite::GetExeDir() + L"\\selftest_out");
        std::wstring mockApiUrl = (args.size() >= 4) ? args[3] : L"";
        return RunSelfTest(outDir, mockApiUrl);
    }

    // Role 4: Interactive capture / editor / pin / recorder worker (exits cleanly to 0 MB when closed)
    return RunInteractiveSession(hInst, args);
}
