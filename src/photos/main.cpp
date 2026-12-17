#include "core/Common.h"
#include "core/Version.h"
#include "core/MemoryGuard.h"
#include "core/Win11Theme.h"
#include "core/ImageCodec.h"
#include "core/OcrEngine.h"
#include "photos/ViewerWindow.h"
#include "photos/ImagePipeline.h"
#include "photos/FolderScanner.h"

#include <shellapi.h>
#include <shlwapi.h>
#include <fstream>
#include <cmath>

namespace {

using namespace lite;

bool WriteSampleTga(const std::wstring& path, int w, int h) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    uint8_t hdr[18]{};
    hdr[2] = 2; // uncompressed true-color
    hdr[12] = static_cast<uint8_t>(w & 0xFF);
    hdr[13] = static_cast<uint8_t>((w >> 8) & 0xFF);
    hdr[14] = static_cast<uint8_t>(h & 0xFF);
    hdr[15] = static_cast<uint8_t>((h >> 8) & 0xFF);
    hdr[16] = 32;
    hdr[17] = 0x28; // top-down + 8-bit alpha
    ofs.write(reinterpret_cast<char*>(hdr), 18);
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t i = (static_cast<size_t>(y) * w + x) * 4;
            px[i + 0] = static_cast<uint8_t>((x * 255) / std::max(1, w - 1));
            px[i + 1] = static_cast<uint8_t>((y * 255) / std::max(1, h - 1));
            px[i + 2] = 180;
            px[i + 3] = 255;
        }
    }
    ofs.write(reinterpret_cast<char*>(px.data()), static_cast<std::streamsize>(px.size()));
    return ofs.good();
}

bool WriteSamplePpm(const std::wstring& path, int w, int h) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs << "P6\n" << w << " " << h << "\n255\n";
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t rgb[3] = {
                static_cast<uint8_t>(x * 255 / std::max(1, w - 1)),
                static_cast<uint8_t>(y * 255 / std::max(1, h - 1)),
                128
            };
            ofs.write(reinterpret_cast<char*>(rgb), 3);
        }
    }
    return ofs.good();
}

bool WriteSamplePbm(const std::wstring& path, int w, int h) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs << "P4\r\n" << w << " " << h << "\r\n";
    int rowBytes = (w + 7) / 8;
    std::vector<uint8_t> row(static_cast<size_t>(rowBytes), 0);
    for (int y = 0; y < h; ++y) {
        std::fill(row.begin(), row.end(), static_cast<uint8_t>(0));
        for (int x = 0; x < w; ++x) {
            if (((x / 8) + (y / 8)) % 2 == 0) row[x >> 3] |= static_cast<uint8_t>(1u << (7 - (x & 7)));
        }
        ofs.write(reinterpret_cast<char*>(row.data()), rowBytes);
    }
    return ofs.good();
}

bool WriteSamplePpm16CrLf(const std::wstring& path, int w, int h) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs << "P6\r\n" << w << " " << h << "\r\n65535\r\n";
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint16_t r = static_cast<uint16_t>((x * 65535) / std::max(1, w - 1));
            uint16_t g = static_cast<uint16_t>((y * 65535) / std::max(1, h - 1));
            uint16_t b = 32768;
            uint8_t bytes[6] = {
                static_cast<uint8_t>(r >> 8), static_cast<uint8_t>(r & 0xFF),
                static_cast<uint8_t>(g >> 8), static_cast<uint8_t>(g & 0xFF),
                static_cast<uint8_t>(b >> 8), static_cast<uint8_t>(b & 0xFF)
            };
            ofs.write(reinterpret_cast<char*>(bytes), 6);
        }
    }
    return ofs.good();
}

bool WriteSampleTgaZeroAlpha(const std::wstring& path, int w, int h) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    uint8_t hdr[18]{};
    hdr[2] = 2;
    hdr[12] = static_cast<uint8_t>(w & 0xFF);
    hdr[13] = static_cast<uint8_t>((w >> 8) & 0xFF);
    hdr[14] = static_cast<uint8_t>(h & 0xFF);
    hdr[15] = static_cast<uint8_t>((h >> 8) & 0xFF);
    hdr[16] = 32;
    hdr[17] = 0x20; // top-down, 0 alpha bits
    ofs.write(reinterpret_cast<char*>(hdr), 18);
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t i = (static_cast<size_t>(y) * w + x) * 4;
            px[i + 0] = 60; px[i + 1] = 160; px[i + 2] = 240; px[i + 3] = 0;
        }
    }
    ofs.write(reinterpret_cast<char*>(px.data()), static_cast<std::streamsize>(px.size()));
    return ofs.good();
}

bool WriteSampleSvg(const std::wstring& path) {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 400 300" width="400" height="300">
  <rect x="0" y="0" width="400" height="300" rx="24" fill="#1E293B"/>
  <circle cx="290" cy="85" r="36" fill="#FACC15"/>
  <polygon points="40,260 170,95 290,260" fill="#38BDF8"/>
  <polygon points="180,260 275,140 365,260" fill="#818CF8"/>
</svg>)";
    return ofs.good();
}

int RunSelfTest(const std::wstring& outDir) {
    CreateDirectoryW(outDir.c_str(), nullptr);
    std::wstring reportPath = outDir + L"\\litephotos_selftest.txt";
    std::ofstream rep(reportPath, std::ios::binary);

    D2DContext offD2d;
    bool d2dOk = offD2d.Initialize(nullptr);

    // 1. Create colorful high-res 1920x1080 test image + save PNG, JPG, BMP, TIFF, TGA, PPM, SVG
    PixelBuffer master;
    if (d2dOk) {
        offD2d.RenderOffscreen(1920, 1080, [&](ID2D1DeviceContext5* dc) {
            dc->Clear(D2D1::ColorF(0x162032, 1.0f));
            for (int i = 0; i < 12; ++i) {
                float x = 80.0f + i * 145.0f;
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, 180, x + 120, 720), 16, 16),
                    offD2d.SolidBrush(ColorF::FromRGBA(
                        static_cast<uint8_t>((i * 22 + 40) & 0xFF),
                        static_cast<uint8_t>((240 - i * 16) & 0xFF),
                        static_cast<uint8_t>((100 + i * 13) & 0xFF), 255)));
            }
            offD2d.DrawTextSimple(L"LitePhotos 1080p 原生看图测试", { 80, 60, 1840, 150 }, 54.0f,
                ColorF::FromHex(0xFFFFFF), DWRITE_FONT_WEIGHT_BOLD);
            offD2d.DrawTextSimple(L"GPU Real-Time Effects & EXIF Histogram", { 80, 780, 1840, 880 }, 42.0f,
                ColorF::FromHex(0xF5D042), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        }, master);
    }

    std::wstring pPng = outDir + L"\\sample_1080p.png";
    std::wstring pJpg = outDir + L"\\sample_1080p.jpg";
    std::wstring pBmp = outDir + L"\\sample_1080p.bmp";
    std::wstring pTif = outDir + L"\\sample_1080p.tiff";
    std::wstring pTga = outDir + L"\\sample_custom.tga";
    std::wstring pTga0 = outDir + L"\\sample_zeroalpha.tga";
    std::wstring pPpm = outDir + L"\\sample_custom.ppm";
    std::wstring pPpm16 = outDir + L"\\sample_16bit_crlf.ppm";
    std::wstring pPbm = outDir + L"\\sample_bitmap.pbm";
    std::wstring pSvg = outDir + L"\\sample_vector.svg";

    bool saveOk = master.Valid() &&
        ImageCodec::SaveImageFile(master, pPng, ImageSaveFormat::Png) &&
        ImageCodec::SaveImageFile(master, pJpg, ImageSaveFormat::Jpeg, 92) &&
        ImageCodec::SaveImageFile(master, pBmp, ImageSaveFormat::Bmp) &&
        ImageCodec::SaveImageFile(master, pTif, ImageSaveFormat::Tiff) &&
        WriteSampleTga(pTga, 256, 192) &&
        WriteSampleTgaZeroAlpha(pTga0, 64, 64) &&
        WriteSamplePpm(pPpm, 256, 192) &&
        WriteSamplePpm16CrLf(pPpm16, 64, 48) &&
        WriteSamplePbm(pPbm, 64, 64) &&
        WriteSampleSvg(pSvg);

    // 2. Decode every single format and verify dimensions
    auto checkDecode = [](const std::wstring& path, int expW, int expH) {
        DecodedImage d;
        return ImageCodec::LoadImageFile(path, d) && d.Valid() && d.Width() == expW && d.Height() == expH;
    };
    bool decPng = checkDecode(pPng, 1920, 1080);
    bool decJpg = checkDecode(pJpg, 1920, 1080);
    bool decBmp = checkDecode(pBmp, 1920, 1080);
    bool decTif = checkDecode(pTif, 1920, 1080);
    bool decTga = checkDecode(pTga, 256, 192);
    DecodedImage tga0Dec;
    bool decTga0 = ImageCodec::LoadImageFile(pTga0, tga0Dec) && tga0Dec.Valid() &&
                   tga0Dec.frames[0].pixels.Row(0)[3] == 255;
    bool decPpm = checkDecode(pPpm, 256, 192);
    DecodedImage ppm16Dec;
    bool decPpm16 = ImageCodec::LoadImageFile(pPpm16, ppm16Dec) && ppm16Dec.Valid() &&
                    ppm16Dec.Width() == 64 && ppm16Dec.Height() == 48 &&
                    ppm16Dec.frames[0].pixels.Row(0)[0] >= 120; // B channel ~128 (verifies no \r\n byte shift!)
    bool decPbm = checkDecode(pPbm, 64, 64);
    DecodedImage svgDec;
    bool decSvg = ImageCodec::LoadImageFile(pSvg, svgDec) && svgDec.isSvg && svgDec.Width() == 400 && svgDec.Height() == 300;

    // 3. Test Direct2D native SVG hardware rendering
    bool renderSvgOk = false;
    if (d2dOk && decSvg) {
        ComPtr<IStream> st;
        st.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(svgDec.svgUtf8.data()), static_cast<UINT>(svgDec.svgUtf8.size())));
        ComPtr<ID2D1SvgDocument> svgDoc;
        if (st && SUCCEEDED(offD2d.DC()->CreateSvgDocument(st.Get(), D2D1::SizeF(400, 300), svgDoc.ReleaseAndGetAddressOf())) && svgDoc) {
            PixelBuffer svgOut;
            renderSvgOk = offD2d.RenderOffscreen(800, 600, [&](ID2D1DeviceContext5* dc) {
                dc->SetTransform(D2D1::Matrix3x2F::Scale(2.0f, 2.0f));
                dc->DrawSvgDocument(svgDoc.Get());
            }, svgOut);
            if (renderSvgOk) ImageCodec::SaveImageFile(svgOut, outDir + L"\\svg_rendered_2x.png", ImageSaveFormat::Png);
        }
    }

    // 4. Test GPU Edit Pipeline (WarmSun preset + contrast + vignette + rotate 90 + crop + resize)
    bool editBakeOk = false;
    if (d2dOk && master.Valid()) {
        PixelBuffer premul = master;
        premul.ConvertToPremultiplied();
        EditParams ep{};
        ep.preset = PhotoFilterPreset::WarmSun;
        ep.contrast = 0.25f;
        ep.vignette = 0.4f;
        ep.sharpen = 0.35f;
        ep.rotationQuarter = 1; // 90 deg CW -> 1080x1920
        ep.hasCrop = true;
        ep.cropNorm = { 0.1f, 0.1f, 0.9f, 0.9f };
        PixelBuffer edited;
        editBakeOk = ImagePipeline::BakeEditedImage(offD2d, premul, ep, edited, 540, 960) &&
                     edited.width == 540 && edited.height == 960 &&
                     ImageCodec::SaveImageFile(edited, outDir + L"\\edited_warm_rot90_crop.jpg", ImageSaveFormat::Jpeg, 92);
    }

    // 5. Histogram + Thumbnail + FolderScanner multi-sort + Malformed codec & ImagePipeline guards
    auto hist = ImageCodec::ComputeHistogram(master);
    PixelBuffer thumb;
    bool thumbOk = ImageCodec::LoadThumbnail(pPng, 120, thumb) && thumb.width == 120;
    FolderScanner scanner;
    bool scanOk = scanner.ScanFromPath(pPng) && scanner.Count() >= 10;
    bool sortModesOk = scanOk;
    if (scanOk) {
        scanner.Resort(SortOrder::SizeDesc);
        for (int i = 1; i < scanner.Count(); ++i) {
            if (scanner.EntryAt(i - 1)->size < scanner.EntryAt(i)->size) { sortModesOk = false; break; }
        }
        scanner.Resort(SortOrder::TypeAsc);
        for (int i = 1; i < scanner.Count(); ++i) {
            if (scanner.EntryAt(i - 1)->extLower > scanner.EntryAt(i)->extLower) { sortModesOk = false; break; }
        }
        scanner.Resort(SortOrder::ModifiedDesc);
        scanner.Resort(SortOrder::NameNatural);
    }
    bool malformedCodecOk = true;
    {
        auto expectReject = [](const std::vector<uint8_t>& buf, const wchar_t* vpath) {
            DecodedImage bad;
            return !ImageCodec::LoadImageFromMemory(buf.data(), buf.size(), vpath, bad);
        };
        std::vector<uint8_t> shortTga(10, 0);
        std::vector<uint8_t> hugeTga(24, 0);
        hugeTga[2] = 2; hugeTga[12] = 0xFF; hugeTga[13] = 0xFF; hugeTga[14] = 0xFF; hugeTga[15] = 0xFF; hugeTga[16] = 32;
        std::vector<uint8_t> badRleTga(20, 0);
        badRleTga[2] = 10; badRleTga[12] = 16; badRleTga[14] = 16; badRleTga[16] = 32; badRleTga[18] = 0x7F;
        auto strBytes = [](const char* s) { return std::vector<uint8_t>(s, s + std::strlen(s)); };
        malformedCodecOk =
            expectReject(shortTga, L"bad.tga") &&
            expectReject(hugeTga, L"huge.tga") &&
            expectReject(badRleTga, L"badrle.tga") &&
            expectReject(strBytes("P6\n10 10\n255\nabc"), L"trunc.ppm") &&
            expectReject(strBytes("P6\n10 10\n0\n0000"), L"zero.ppm") &&
            expectReject(strBytes("P6\n10 10\n99999\n0000"), L"maxv.ppm") &&
            expectReject(strBytes("P6\n20000 20000\n255\n0"), L"huge.ppm") &&
            expectReject(strBytes("P4\n64 64\n\xFF"), L"trunc.pbm") &&
            expectReject(strBytes("NOT_A_VALID_PNG_DATA"), L"bad.png");
    }
    bool pipelineOrientOk = false;
    {
        EditParams ep{};
        int w0 = 0, h0 = 0, w1 = 0, h1 = 0;
        ep.rotationQuarter = 0; ImagePipeline::GetOrientedSize(1920, 1080, ep, w0, h0);
        ep.rotationQuarter = 1; ImagePipeline::GetOrientedSize(1920, 1080, ep, w1, h1);
        auto m = ImagePipeline::BuildOrientationMatrix(1920, 1080, ep);
        float cx = 960.0f * m.m11 + 540.0f * m.m21 + m.dx;
        float cy = 960.0f * m.m12 + 540.0f * m.m22 + m.dy;
        pipelineOrientOk = (w0 == 1920 && h0 == 1080 && w1 == 1080 && h1 == 1920 &&
                            std::fabs(cx - 540.0f) < 0.5f && std::fabs(cy - 960.0f) < 0.5f);
    }
    // Verify compressed-byte prefetch -> LoadImageFromMemory hit path
    auto curLoaded = scanner.LoadCurrentAndPreload(8192);
    Sleep(120);
    scanner.SetCurrentIndex(scanner.CurrentIndex() + 1);
    auto nextLoaded = scanner.LoadCurrentAndPreload(8192);
    bool prefetchOk = (curLoaded && curLoaded->Valid() && nextLoaded && nextLoaded->Valid());

    // 6. Isolated OCR verification from LitePhotos
    double memBeforeOcr = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);
    OcrResult ores = OcrEngine::RecognizeIsolated(master, L"zh-Hans-CN");
    double memAfterOcr = GetProcessMemoryStats().privateBytes / (1024.0 * 1024.0);
    bool ocrOk = ores.success && !ores.fullText.empty();

    rep << "d2d_ok=" << (d2dOk ? 1 : 0) << "\n";
    rep << "save_formats_ok=" << (saveOk ? 1 : 0) << "\n";
    rep << "decode_png=" << decPng << " jpg=" << decJpg << " bmp=" << decBmp << " tiff=" << decTif
        << " tga=" << decTga << " tga0=" << decTga0 << " ppm=" << decPpm
        << " ppm16=" << decPpm16 << " pbm=" << decPbm << " svg=" << decSvg << "\n";
    rep << "svg_d2d_render_ok=" << (renderSvgOk ? 1 : 0) << "\n";
    rep << "gpu_edit_bake_ok=" << (editBakeOk ? 1 : 0) << "\n";
    rep << "histogram_ok=" << (hist.valid ? 1 : 0) << "\n";
    rep << "thumbnail_ok=" << (thumbOk ? 1 : 0) << "\n";
    rep << "folder_scan_count=" << scanner.Count() << "\n";
    rep << "sort_modes_ok=" << (sortModesOk ? 1 : 0) << "\n";
    rep << "malformed_codec_ok=" << (malformedCodecOk ? 1 : 0) << "\n";
    rep << "pipeline_orient_ok=" << (pipelineOrientOk ? 1 : 0) << "\n";
    rep << "prefetch_mem_ok=" << (prefetchOk ? 1 : 0) << "\n";
    rep << "ocr_isolated_ok=" << (ocrOk ? 1 : 0) << "\n";
    rep << "ocr_text=" << WideToUtf8(ores.fullText) << "\n";
    rep << "mem_before_ocr_mb=" << memBeforeOcr << "\n";
    rep << "mem_after_ocr_mb=" << memAfterOcr << "\n";
    rep.close();

    bool allPass = d2dOk && saveOk && decPng && decJpg && decBmp && decTif && decTga && decTga0 &&
                   decPpm && decPpm16 && decPbm && decSvg && renderSvgOk && editBakeOk &&
                   hist.valid && thumbOk && scanOk && sortModesOk && malformedCodecOk &&
                   pipelineOrientOk && prefetchOk && ocrOk;
    return allPass ? 0 : 1;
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
        const std::string ver = "LitePhotos v" LITEWINTOOLS_VERSION_STR " (LiteWinTools x64)\r\n";
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), ver.data(), static_cast<DWORD>(ver.size()), &written, nullptr);
            FreeConsole();
        } else {
            MessageBoxW(nullptr, L"LitePhotos v" LITEWINTOOLS_VERSION_WSTR L" (LiteWinTools x64)", L"LitePhotos", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
    }

    if (args.size() >= 2 && (args[1] == L"--help" || args[1] == L"-h" || args[1] == L"/?")) {
        const wchar_t* helpMsg =
            L"LitePhotos v" LITEWINTOOLS_VERSION_WSTR L" — Windows 11 原生轻量全格式看图与快速调色工具\n\n"
            L"用法:\n"
            L"  LitePhotos.exe [图片或文件夹路径]\n\n"
            L"常用快捷键:\n"
            L"  ← / →          切换同目录图片 (自然排序)\n"
            L"  滚轮 / 0 / 1   光标中心平滑缩放 / 适应窗口 / 100% (~125ms 阻尼过渡)\n"
            L"  Q / E          左旋 / 右旋 90° (带平滑旋转过渡)\n"
            L"  Ctrl + E       展开 GPU 实时调色、滤镜与裁剪抽屉\n"
            L"  C / Tab        双图对比 (Tab 切换卷帘叠对 / 并排分屏；按住空格 A/B 闪切)\n"
            L"  Ctrl+Shift+A/P 一键送入 LiteSnip 标注编辑器 / 桌面置顶贴图\n"
            L"  O              隔离子进程 OCR 提字\n"
            L"  I / F / F11    EXIF 直方图面板 / 胶片缩略图条 / 沉浸全屏\n";
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            std::string u8 = lite::WideToUtf8(helpMsg) + "\r\n";
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), u8.data(), static_cast<DWORD>(u8.size()), &written, nullptr);
            FreeConsole();
        } else {
            MessageBoxW(nullptr, helpMsg, L"LitePhotos 命令行帮助", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
    }

    // Isolated short-lived OCR child process (zero model memory left in viewer)
    if (args.size() >= 4 && args[1] == L"--ocr-worker") {
        return lite::OcrEngine::RunWorkerProcess(args[2], args[3]);
    }

    // Automated self-test mode
    if (args.size() >= 2 && args[1] == L"--selftest") {
        std::wstring outDir = (args.size() >= 3) ? args[2] : (lite::GetExeDir() + L"\\selftest_photos");
        return RunSelfTest(outDir);
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::wstring openPath;
    std::wstring verifyPng;
    UINT verifyCloseMs = 0;
    bool verifyInfo = false, verifyEdit = false, verifyCompare = false;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == L"--verify-gui" && i + 2 < args.size()) {
            verifyPng = args[++i];
            verifyCloseMs = static_cast<UINT>(_wtoi(args[++i].c_str()));
        } else if (args[i] == L"--info") {
            verifyInfo = true;
        } else if (args[i] == L"--edit") {
            verifyEdit = true;
        } else if (args[i] == L"--compare") {
            verifyCompare = true;
        } else if (openPath.empty() && !args[i].empty() && args[i][0] != L'-') {
            openPath = args[i];
        }
    }

    int exitCode = 1;
    {
        lite::ViewerWindow viewer;
        if (viewer.Create(hInst, openPath)) {
            if (verifyCloseMs > 0) {
                viewer.ConfigureVerifyMode(verifyPng, verifyCloseMs, verifyInfo, verifyEdit, verifyCompare);
            }
            exitCode = viewer.RunMessageLoop();
        }
    }

    CoUninitialize();
    return exitCode;
}
