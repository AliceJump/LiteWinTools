#include "core/OcrEngine.h"
#include "core/OcrOnnx.h"
#include "core/OcrVisionApi.h"
#include "core/ImageCodec.h"

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cstring>
#include <cmath>
#include <algorithm>

namespace lite {

namespace {

constexpr uint32_t kOcrInMagic  = 0x4C4F4353; // 'LOCS'
constexpr uint32_t kOcrOutMagic = 0x4C4F5533; // 'LOU3'
constexpr size_t   kOcrOutMapBytes = 4 * 1024 * 1024; // 4 MB result buffer
std::atomic<uint64_t> g_ocrMapSeq{ 0 };

struct OcrInHeader {
    uint32_t magic;
    int32_t width;
    int32_t height;
    uint32_t premultiplied;
    uint32_t tier;
    uint32_t cleanCjkSpaces;
    int32_t apiTimeoutMs;
    uint32_t optionsBytes; // serialized OcrOptions strings right after header, before pixels
};

bool IsCjkOrFullwidthChar(wchar_t ch) noexcept {
    if (ch >= 0x4E00 && ch <= 0x9FFF) return true;   // CJK Unified Ideographs
    if (ch >= 0x3400 && ch <= 0x4DBF) return true;   // CJK Extension A
    if (ch >= 0x3000 && ch <= 0x303F) return true;   // CJK Symbols & Punctuation
    if (ch >= 0x3040 && ch <= 0x30FF) return true;   // Hiragana & Katakana
    if (ch >= 0xAC00 && ch <= 0xD7AF) return true;   // Hangul
    if (ch >= 0xFF01 && ch <= 0xFF60) return true;   // Fullwidth ASCII & Punctuation
    return false;
}

class ByteWriter {
public:
    ByteWriter(uint8_t* ptr, size_t cap) : ptr_(ptr), cap_(cap) {}
    bool WriteRaw(const void* data, size_t sz) {
        if (pos_ + sz > cap_) return false;
        if (sz > 0) std::memcpy(ptr_ + pos_, data, sz);
        pos_ += sz;
        return true;
    }
    template <typename T>
    bool Write(const T& v) { return WriteRaw(&v, sizeof(T)); }
    bool WriteStr(const std::wstring& s) {
        uint32_t len = static_cast<uint32_t>(s.size());
        return Write(len) && WriteRaw(s.data(), len * sizeof(wchar_t));
    }
    size_t Size() const { return pos_; }
private:
    uint8_t* ptr_;
    size_t cap_;
    size_t pos_ = 0;
};

class ByteReader {
public:
    ByteReader(const uint8_t* ptr, size_t cap) : ptr_(ptr), cap_(cap) {}
    bool ReadRaw(void* dst, size_t sz) {
        if (pos_ + sz > cap_) return false;
        if (sz > 0) std::memcpy(dst, ptr_ + pos_, sz);
        pos_ += sz;
        return true;
    }
    template <typename T>
    bool Read(T& v) { return ReadRaw(&v, sizeof(T)); }
    bool ReadStr(std::wstring& s) {
        uint32_t len = 0;
        if (!Read(len) || pos_ + static_cast<size_t>(len) * sizeof(wchar_t) > cap_) return false;
        s.resize(len);
        return ReadRaw(s.data(), static_cast<size_t>(len) * sizeof(wchar_t));
    }
    size_t Pos() const { return pos_; }
private:
    const uint8_t* ptr_;
    size_t cap_;
    size_t pos_ = 0;
};

size_t MeasureStrBytes(const std::wstring& s) {
    return sizeof(uint32_t) + s.size() * sizeof(wchar_t);
}

bool SerializeResult(const OcrResult& res, uint8_t* dst, size_t cap) {
    ByteWriter w(dst, cap);
    if (!w.Write(kOcrOutMagic)) return false;
    uint32_t ok = res.success ? 1u : 0u;
    uint32_t accBounds = res.hasAccurateBounds ? 1u : 0u;
    uint32_t tier = static_cast<uint32_t>(res.tierUsed);
    if (!w.Write(ok)) return false;
    if (!w.Write(accBounds)) return false;
    if (!w.Write(tier)) return false;
    if (!w.Write(res.elapsedMs)) return false;
    if (!w.WriteStr(res.engineName)) return false;
    if (!w.WriteStr(res.languageUsed)) return false;
    if (!w.WriteStr(res.fullText)) return false;
    if (!w.WriteStr(res.errorMessage)) return false;
    if (!w.WriteStr(res.fallbackNote)) return false;
    uint32_t lineCount = static_cast<uint32_t>(res.lines.size());
    if (!w.Write(lineCount)) return false;
    for (const auto& ln : res.lines) {
        if (!w.WriteStr(ln.text)) return false;
        if (!w.Write(ln.bounds)) return false;
        uint32_t wordCount = static_cast<uint32_t>(ln.words.size());
        if (!w.Write(wordCount)) return false;
        for (const auto& wd : ln.words) {
            if (!w.WriteStr(wd.text)) return false;
            if (!w.Write(wd.bounds)) return false;
        }
    }
    return true;
}

bool DeserializeResult(const uint8_t* src, size_t cap, OcrResult& out) {
    ByteReader r(src, cap);
    uint32_t magic = 0, ok = 0, accBounds = 1, tier = 1;
    if (!r.Read(magic) || magic != kOcrOutMagic) return false;
    if (!r.Read(ok)) return false;
    if (!r.Read(accBounds)) return false;
    if (!r.Read(tier)) return false;
    if (!r.Read(out.elapsedMs)) return false;
    out.success = (ok != 0);
    out.hasAccurateBounds = (accBounds != 0);
    out.tierUsed = static_cast<OcrTier>(Clamp<uint32_t>(tier, 0, 3));
    if (!r.ReadStr(out.engineName)) return false;
    if (!r.ReadStr(out.languageUsed)) return false;
    if (!r.ReadStr(out.fullText)) return false;
    if (!r.ReadStr(out.errorMessage)) return false;
    if (!r.ReadStr(out.fallbackNote)) return false;
    uint32_t lineCount = 0;
    if (!r.Read(lineCount) || lineCount > 100000) return false;
    out.lines.resize(lineCount);
    for (auto& ln : out.lines) {
        if (!r.ReadStr(ln.text)) return false;
        if (!r.Read(ln.bounds)) return false;
        uint32_t wordCount = 0;
        if (!r.Read(wordCount) || wordCount > 100000) return false;
        ln.words.resize(wordCount);
        for (auto& wd : ln.words) {
            if (!r.ReadStr(wd.text)) return false;
            if (!r.Read(wd.bounds)) return false;
        }
    }
    return true;
}

OcrResult RecognizeWinRtTierA(const PixelBuffer& img, const std::wstring& preferredLang, bool cleanCjkSpaces) {
    OcrResult res{};
    res.tierUsed = OcrTier::TierA_WinNative;
    res.engineName = L"A·系统快识";
    if (!img.Valid()) {
        res.errorMessage = L"无效的图像数据";
        return res;
    }

    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
        // Apartment already initialized on this thread
    }

    try {
        using WinRtOcrEngine = winrt::Windows::Media::Ocr::OcrEngine;
        using namespace winrt::Windows::Globalization;
        using namespace winrt::Windows::Graphics::Imaging;
        using namespace winrt::Windows::Storage::Streams;

        WinRtOcrEngine engine{ nullptr };
        if (!preferredLang.empty()) {
            Language lang(preferredLang);
            if (WinRtOcrEngine::IsLanguageSupported(lang)) {
                engine = WinRtOcrEngine::TryCreateFromLanguage(lang);
            }
        }
        if (!engine) {
            engine = WinRtOcrEngine::TryCreateFromUserProfileLanguages();
        }
        if (!engine) {
            auto langs = WinRtOcrEngine::AvailableRecognizerLanguages();
            if (langs.Size() > 0) {
                engine = WinRtOcrEngine::TryCreateFromLanguage(langs.GetAt(0));
            }
        }
        if (!engine) {
            res.errorMessage = L"未找到可用的 Windows OCR 语言包";
            return res;
        }
        res.languageUsed = engine.RecognizerLanguage().LanguageTag().c_str();

        uint32_t maxDim = WinRtOcrEngine::MaxImageDimension();
        float scale = 1.0f;
        PixelBuffer work = img;
        if (!work.premultiplied) work.ConvertToPremultiplied();

        if (work.width < 600 && work.height < 600) {
            scale = 2.0f;
        } else if (static_cast<uint32_t>(work.width) > maxDim || static_cast<uint32_t>(work.height) > maxDim) {
            scale = static_cast<float>(maxDim) / static_cast<float>(std::max(work.width, work.height));
        }

        if (std::fabs(scale - 1.0f) > 0.01f) {
            int nw = std::max(1, static_cast<int>(std::lround(work.width * scale)));
            int nh = std::max(1, static_cast<int>(std::lround(work.height * scale)));
            PixelBuffer scaled;
            if (ImageCodec::ResizePixels(work, nw, nh, scaled)) {
                work = std::move(scaled);
            } else {
                scale = 1.0f;
            }
        }

        for (int y = 0; y < work.height; ++y) {
            uint8_t* p = work.Row(y);
            for (int x = 0; x < work.width; ++x, p += 4) {
                uint32_t a = p[3];
                if (a < 255) {
                    uint32_t inv = 255 - a;
                    p[0] = static_cast<uint8_t>(std::min<uint32_t>(255, p[0] + inv));
                    p[1] = static_cast<uint8_t>(std::min<uint32_t>(255, p[1] + inv));
                    p[2] = static_cast<uint8_t>(std::min<uint32_t>(255, p[2] + inv));
                    p[3] = 255;
                }
            }
        }

        DataWriter writer;
        writer.WriteBytes(winrt::array_view<const uint8_t>(
            work.pixels.data(),
            work.pixels.data() + work.pixels.size()));
        IBuffer ibuf = writer.DetachBuffer();

        SoftwareBitmap sbmp = SoftwareBitmap::CreateCopyFromBuffer(
            ibuf, BitmapPixelFormat::Bgra8, work.width, work.height, BitmapAlphaMode::Premultiplied);

        auto ocrRes = engine.RecognizeAsync(sbmp).get();
        float invScale = 1.0f / scale;

        std::wstring combined;
        for (auto const& line : ocrRes.Lines()) {
            OcrLine ol{};
            std::wstring rawLine = line.Text().c_str();
            ol.text = cleanCjkSpaces ? OcrEngine::CleanCjkSpaces(rawLine) : rawLine;
            bool firstWord = true;
            for (auto const& word : line.Words()) {
                auto r = word.BoundingRect();
                RectF wb{
                    r.X * invScale,
                    r.Y * invScale,
                    (r.X + r.Width) * invScale,
                    (r.Y + r.Height) * invScale
                };
                if (firstWord) {
                    ol.bounds = wb;
                    firstWord = false;
                } else {
                    ol.bounds.left = std::min(ol.bounds.left, wb.left);
                    ol.bounds.top = std::min(ol.bounds.top, wb.top);
                    ol.bounds.right = std::max(ol.bounds.right, wb.right);
                    ol.bounds.bottom = std::max(ol.bounds.bottom, wb.bottom);
                }
                ol.words.push_back({ word.Text().c_str(), wb });
            }
            if (!combined.empty()) combined += L"\r\n";
            combined += ol.text;
            res.lines.push_back(std::move(ol));
        }

        sbmp.Close();
        res.fullText = cleanCjkSpaces ? OcrEngine::CleanCjkSpaces(combined) : combined;
        res.success = true;
    } catch (const winrt::hresult_error& e) {
        res.errorMessage = e.message().c_str();
        res.success = false;
    } catch (...) {
        res.errorMessage = L"OCR 识别出现未知异常";
        res.success = false;
    }
    return res;
}

} // namespace

std::wstring OcrEngine::CleanCjkSpaces(const std::wstring& text) {
    if (text.size() < 3) return text;
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t ch = text[i];
        if (ch == L' ' && !out.empty()) {
            size_t j = i;
            while (j < text.size() && text[j] == L' ') ++j;
            if (j < text.size() && IsCjkOrFullwidthChar(out.back()) && IsCjkOrFullwidthChar(text[j])) {
                i = j - 1; // skip the entire space run between CJK / fullwidth chars
                continue;
            }
        }
        out.push_back(ch);
    }
    return out;
}

std::wstring OcrEngine::TierShortName(OcrTier tier) {
    switch (tier) {
    case OcrTier::Auto: return L"Auto (D→B→A 回退)";
    case OcrTier::TierA_WinNative: return L"A·系统快识";
    case OcrTier::TierB_OnnxPPOCR: return L"B·PP-OCRv4离线";
    case OcrTier::TierD_VisionApi: return L"D·视觉API";
    default: return L"OCR";
    }
}

bool OcrEngine::IsTierBAvailable(const std::wstring& modelDir) {
    return OcrOnnx::IsAvailable(modelDir);
}

bool OcrEngine::IsTierDConfigured(const OcrConfig& cfg) {
    return !cfg.apiUrl.empty();
}

OcrResult OcrEngine::RecognizeInProcess(const PixelBuffer& img, const OcrOptions& opts) {
    ULONGLONG t0 = GetTickCount64();
    OcrResult res{};

    if (opts.tier == OcrTier::TierA_WinNative) {
        res = RecognizeWinRtTierA(img, opts.preferredLang, opts.cleanCjkSpaces);
    } else if (opts.tier == OcrTier::TierB_OnnxPPOCR) {
        res = OcrOnnx::Recognize(img, opts.modelDir);
    } else if (opts.tier == OcrTier::TierD_VisionApi) {
        res = OcrVisionApi::Recognize(img, opts);
    } else {
        // Auto (DBA fallback): D (Vision API) -> B (Offline PP-OCRv4) -> A (Windows Native)
        std::wstring fallbackNote;
        bool tierDSucceeded = false;
        if (!opts.apiUrl.empty()) {
            OcrResult resD = OcrVisionApi::Recognize(img, opts);
            if (resD.success) {
                res = std::move(resD);
                tierDSucceeded = true;
            } else if (!resD.errorMessage.empty()) {
                fallbackNote = L"视觉API异常已自动回退: " + resD.errorMessage;
            }
        }
        if (!tierDSucceeded && (!res.success || res.fullText.empty()) && OcrOnnx::IsAvailable(opts.modelDir)) {
            OcrResult resB = OcrOnnx::Recognize(img, opts.modelDir);
            if (resB.success && !resB.fullText.empty()) {
                res = std::move(resB);
            } else if (!resB.success && fallbackNote.empty() && !resB.errorMessage.empty()) {
                fallbackNote = L"离线PP-OCRv4回退系统快识: " + resB.errorMessage;
            }
        }
        if (!tierDSucceeded && (!res.success || res.fullText.empty())) {
            res = RecognizeWinRtTierA(img, opts.preferredLang, opts.cleanCjkSpaces);
        }
        if (!fallbackNote.empty() && res.fallbackNote.empty()) {
            res.fallbackNote = std::move(fallbackNote);
        }
    }

    res.elapsedMs = static_cast<uint32_t>(GetTickCount64() - t0);
    return res;
}

OcrResult OcrEngine::RecognizeInProcess(const PixelBuffer& img, const std::wstring& preferredLang) {
    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    opts.tier = OcrTier::TierA_WinNative;
    if (!preferredLang.empty()) opts.preferredLang = preferredLang;
    return RecognizeInProcess(img, opts);
}

OcrResult OcrEngine::RecognizeIsolated(const PixelBuffer& img, const OcrOptions& opts, const std::atomic<bool>* cancelFlag) {
    OcrResult res{};
    if (!img.Valid()) {
        res.errorMessage = L"无效的图像数据";
        return res;
    }
    if (cancelFlag && cancelFlag->load()) {
        res.errorMessage = L"已取消识别";
        return res;
    }

    DWORD pid = GetCurrentProcessId();
    uint64_t seq = ++g_ocrMapSeq;
    wchar_t inName[128]{}, outName[128]{};
    swprintf_s(inName, L"Local\\LiteOcrIn_%lu_%llu", pid, seq);
    swprintf_s(outName, L"Local\\LiteOcrOut_%lu_%llu", pid, seq);

    size_t optBytes =
        MeasureStrBytes(opts.preferredLang) +
        MeasureStrBytes(opts.modelDir) +
        MeasureStrBytes(opts.apiUrl) +
        MeasureStrBytes(opts.apiKey) +
        MeasureStrBytes(opts.apiModel) +
        MeasureStrBytes(opts.apiPrompt);

    size_t inBytes = sizeof(OcrInHeader) + optBytes + img.pixels.size();
    UniqueHandle hInMap(CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        static_cast<DWORD>(inBytes >> 32), static_cast<DWORD>(inBytes & 0xFFFFFFFFULL), inName));
    UniqueHandle hOutMap(CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, static_cast<DWORD>(kOcrOutMapBytes), outName));

    if (!hInMap || !hOutMap) {
        return RecognizeInProcess(img, opts);
    }

    void* inPtr = MapViewOfFile(hInMap.h, FILE_MAP_WRITE, 0, 0, inBytes);
    if (!inPtr) return RecognizeInProcess(img, opts);

    auto* hdr = static_cast<OcrInHeader*>(inPtr);
    std::memset(hdr, 0, sizeof(OcrInHeader));
    hdr->magic = kOcrInMagic;
    hdr->width = img.width;
    hdr->height = img.height;
    hdr->premultiplied = img.premultiplied ? 1u : 0u;
    hdr->tier = static_cast<uint32_t>(opts.tier);
    hdr->cleanCjkSpaces = opts.cleanCjkSpaces ? 1u : 0u;
    hdr->apiTimeoutMs = opts.apiTimeoutMs;
    hdr->optionsBytes = static_cast<uint32_t>(optBytes);

    uint8_t* optDst = static_cast<uint8_t*>(inPtr) + sizeof(OcrInHeader);
    ByteWriter ow(optDst, optBytes);
    ow.WriteStr(opts.preferredLang);
    ow.WriteStr(opts.modelDir);
    ow.WriteStr(opts.apiUrl);
    ow.WriteStr(opts.apiKey);
    ow.WriteStr(opts.apiModel);
    ow.WriteStr(opts.apiPrompt);

    std::memcpy(optDst + optBytes, img.pixels.data(), img.pixels.size());
    UnmapViewOfFile(inPtr);

    std::wstring exe = GetExePath();
    std::wstring cmd = L"\"" + exe + L"\" --ocr-worker \"" + inName + L"\" \"" + outName + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return RecognizeInProcess(img, opts);
    }

    DWORD waitMs = std::max<DWORD>(25000, static_cast<DWORD>(opts.apiTimeoutMs) + 5000);
    ULONGLONG startTick = GetTickCount64();
    DWORD wait = WAIT_TIMEOUT;
    for (;;) {
        if (cancelFlag && cancelFlag->load()) {
            TerminateProcess(pi.hProcess, 2);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            res.errorMessage = L"已取消识别";
            return res;
        }
        ULONGLONG elapsed = GetTickCount64() - startTick;
        if (elapsed >= waitMs) break;
        DWORD slice = cancelFlag ? std::min<DWORD>(50, static_cast<DWORD>(waitMs - elapsed))
                                 : static_cast<DWORD>(waitMs - elapsed);
        wait = WaitForSingleObject(pi.hProcess, slice);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) break;
    }

    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        res.errorMessage = L"OCR 子进程超时";
        return res;
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    const void* outPtr = MapViewOfFile(hOutMap.h, FILE_MAP_READ, 0, 0, kOcrOutMapBytes);
    if (!outPtr) {
        res.errorMessage = L"无法读取 OCR 识别结果";
        return res;
    }
    bool ok = DeserializeResult(static_cast<const uint8_t*>(outPtr), kOcrOutMapBytes, res);
    UnmapViewOfFile(outPtr);
    if (!ok) {
        res.success = false;
        res.errorMessage = L"OCR 子进程异常退出 (exit=" + std::to_wstring(exitCode) + L")";
    }
    return res;
}

OcrResult OcrEngine::RecognizeIsolated(const PixelBuffer& img, const std::wstring& preferredLang, const std::atomic<bool>* cancelFlag) {
    OcrOptions opts = OcrOptions::FromConfig(SettingsStore::LoadOcr());
    if (!preferredLang.empty()) opts.preferredLang = preferredLang;
    return RecognizeIsolated(img, opts, cancelFlag);
}

int OcrEngine::RunWorkerProcess(const std::wstring& inMapName, const std::wstring& outMapName) {
    UniqueHandle hInMap(OpenFileMappingW(FILE_MAP_READ, FALSE, inMapName.c_str()));
    UniqueHandle hOutMap(OpenFileMappingW(FILE_MAP_WRITE, FALSE, outMapName.c_str()));
    if (!hInMap || !hOutMap) return 2;

    const void* hdrPtr = MapViewOfFile(hInMap.h, FILE_MAP_READ, 0, 0, sizeof(OcrInHeader));
    if (!hdrPtr) return 3;
    OcrInHeader hdr{};
    std::memcpy(&hdr, hdrPtr, sizeof(OcrInHeader));
    UnmapViewOfFile(hdrPtr);

    if (hdr.magic != kOcrInMagic || hdr.width <= 0 || hdr.height <= 0 || hdr.width > 16384 || hdr.height > 16384 ||
        hdr.optionsBytes > 1024 * 1024) {
        return 4;
    }

    size_t pixelBytes = static_cast<size_t>(hdr.width) * hdr.height * 4;
    size_t totalBytes = sizeof(OcrInHeader) + hdr.optionsBytes + pixelBytes;
    const void* fullPtr = MapViewOfFile(hInMap.h, FILE_MAP_READ, 0, 0, totalBytes);
    if (!fullPtr) return 5;

    OcrOptions opts;
    opts.tier = static_cast<OcrTier>(Clamp<uint32_t>(hdr.tier, 0, 3));
    opts.cleanCjkSpaces = (hdr.cleanCjkSpaces != 0);
    opts.apiTimeoutMs = hdr.apiTimeoutMs;

    const uint8_t* optSrc = static_cast<const uint8_t*>(fullPtr) + sizeof(OcrInHeader);
    ByteReader r(optSrc, hdr.optionsBytes);
    if (!r.ReadStr(opts.preferredLang) || !r.ReadStr(opts.modelDir) ||
        !r.ReadStr(opts.apiUrl) || !r.ReadStr(opts.apiKey) ||
        !r.ReadStr(opts.apiModel) || !r.ReadStr(opts.apiPrompt)) {
        UnmapViewOfFile(fullPtr);
        return 7;
    }

    PixelBuffer pb;
    pb.Allocate(hdr.width, hdr.height, hdr.premultiplied != 0);
    std::memcpy(pb.pixels.data(), optSrc + hdr.optionsBytes, pb.pixels.size());
    UnmapViewOfFile(fullPtr);

    OcrResult res = RecognizeInProcess(pb, opts);

    void* outPtr = MapViewOfFile(hOutMap.h, FILE_MAP_WRITE, 0, 0, kOcrOutMapBytes);
    if (!outPtr) return 6;
    if (!SerializeResult(res, static_cast<uint8_t*>(outPtr), kOcrOutMapBytes)) {
        // Fallback: drop per-word bounds if dense result exceeds 4MB buffer
        res.lines.clear();
        res.hasAccurateBounds = false;
        if (res.fullText.size() > 500000) res.fullText.resize(500000);
        SerializeResult(res, static_cast<uint8_t*>(outPtr), kOcrOutMapBytes);
    }
    UnmapViewOfFile(outPtr);
    return res.success ? 0 : 1;
}

} // namespace lite
