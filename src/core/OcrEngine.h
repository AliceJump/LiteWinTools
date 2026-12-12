#pragma once

#include "core/Common.h"
#include "core/Settings.h"
#include <atomic>
#include <string>
#include <vector>

namespace lite {

struct OcrWord {
    std::wstring text;
    RectF bounds; // in original image pixel coordinates
};

struct OcrLine {
    std::wstring text;
    RectF bounds;
    std::vector<OcrWord> words;
};

struct OcrOptions {
    OcrTier tier = OcrTier::Auto;
    std::wstring preferredLang = L"zh-Hans-CN";
    bool cleanCjkSpaces = true;
    std::wstring modelDir;
    std::wstring apiUrl;
    std::wstring apiKey;
    std::wstring apiModel = L"gpt-4o-mini";
    std::wstring apiPrompt;
    int apiTimeoutMs = 30000;

    static OcrOptions FromConfig(const OcrConfig& c) {
        OcrOptions o;
        o.tier = c.defaultTier;
        o.preferredLang = c.lang;
        o.cleanCjkSpaces = c.cleanCjkSpaces;
        o.modelDir = c.modelDir;
        o.apiUrl = c.apiUrl;
        o.apiKey = c.apiKey;
        o.apiModel = c.apiModel;
        o.apiPrompt = c.apiPrompt;
        o.apiTimeoutMs = c.apiTimeoutMs;
        return o;
    }
};

struct OcrResult {
    bool success = false;
    bool hasAccurateBounds = true;
    OcrTier tierUsed = OcrTier::TierA_WinNative;
    uint32_t elapsedMs = 0;
    std::wstring engineName;
    std::wstring languageUsed;
    std::wstring fullText;
    std::wstring errorMessage;
    std::wstring fallbackNote;
    std::vector<OcrLine> lines;
};

class OcrEngine {
public:
    // Executes OCR in an isolated short-lived child process (`--ocr-worker`) so host retains 0 MB of OCR models
    static OcrResult RecognizeIsolated(const PixelBuffer& img, const OcrOptions& opts, const std::atomic<bool>* cancelFlag = nullptr);
    static OcrResult RecognizeIsolated(const PixelBuffer& img, const std::wstring& preferredLang = L"zh-Hans-CN", const std::atomic<bool>* cancelFlag = nullptr);

    // Executes OCR directly in-process (used inside worker or direct self-test)
    static OcrResult RecognizeInProcess(const PixelBuffer& img, const OcrOptions& opts);
    static OcrResult RecognizeInProcess(const PixelBuffer& img, const std::wstring& preferredLang = L"zh-Hans-CN");

    // Child worker entry point: reads pixels & options from shared memory, runs OCR, writes serialized result
    static int RunWorkerProcess(const std::wstring& inMapName, const std::wstring& outMapName);

    // Helpers
    static std::wstring CleanCjkSpaces(const std::wstring& text);
    static std::wstring TierShortName(OcrTier tier);
    static bool IsTierBAvailable(const std::wstring& modelDir = L"");
    static bool IsTierDConfigured(const OcrConfig& cfg);
};

} // namespace lite
