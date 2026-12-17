#pragma once

#include <string>
#include <cstdint>

namespace lite {

enum class OcrTier : uint32_t {
    Auto = 0,
    TierA_WinNative = 1,
    TierB_OnnxPPOCR = 2,
    TierD_VisionApi = 3
};

struct OcrConfig {
    OcrTier defaultTier = OcrTier::Auto;
    std::wstring lang = L"zh-Hans-CN";
    bool cleanCjkSpaces = true;
    std::wstring modelDir; // empty => auto-resolve <exeDir>\models\ocr
    std::wstring apiUrl;   // OpenAI-compatible /v1/chat/completions endpoint
    std::wstring apiKey;
    bool apiKeyFromEnv = false; // true when apiKey came from LITE_OCR_API_KEY env var (do not persist plaintext to INI)
    std::wstring apiModel = L"gpt-4o-mini";
    std::wstring apiPrompt = L"请准确提取图片中的所有文字，保持原有换行、标点和代码缩进格式。仅输出识别出的纯文本，不要添加额外解释或Markdown代码块标记。";
    int apiTimeoutMs = 30000;
};

struct SnipSettings {
    std::wstring saveDir;
    std::wstring defaultFormat = L"png"; // png, jpg, webp, bmp
    int jpegQuality = 92;
    bool autoCopyOnCapture = true;
    bool instantCopyOnRelease = true;
    bool autoSaveOnCapture = false;
    bool showCopyFeedback = true;
    bool showMagnifier = true;
    bool beautifyShadow = false;
    int recordFps = 30;
    bool recordCursor = true;
    bool copyVideoFileOnStop = true;
    bool hijackSystemHotkeys = true;
    int origPrintScreenSnip = -1; // -1 = not recorded yet, 0/1 = original HKCU value
    // Cross-session annotation style memory
    uint32_t lastAnnoColorHex = 0xFF3B30;
    float lastStrokeWidth = 3.0f;
    float lastFontSize = 20.0f;
    // Hotkey modifiers & VK (default Alt+A region, Alt+S full, Alt+D delay 3s, Alt+R record, Alt+O OCR)
    uint32_t hkRegionMod = 1;  // MOD_ALT
    uint32_t hkRegionVk = 'A';
    uint32_t hkFullMod = 1;    // MOD_ALT
    uint32_t hkFullVk = 'S';
    uint32_t hkDelayMod = 1;   // MOD_ALT
    uint32_t hkDelayVk = 'D';
    uint32_t hkRecordMod = 1;  // MOD_ALT
    uint32_t hkRecordVk = 'R';
    uint32_t hkOcrMod = 1;     // MOD_ALT
    uint32_t hkOcrVk = 'O';
    std::wstring ocrLang;      // legacy override; empty => use unified [Ocr] Lang
};

struct PhotosSettings {
    bool wheelZooms = true;          // true: mouse wheel zooms; false: wheel switches image
    bool showFilmstrip = true;
    bool showInfoPanel = false;
    int transparencyBg = 0;          // 0 = checkerboard, 1 = dark, 2 = light
    int slideshowIntervalMs = 3000;
    bool pixelGridWhenZoomed = true;
    int jpegSaveQuality = 92;
    std::wstring ocrLang;            // legacy override; empty => use unified [Ocr] Lang
};

class SettingsStore {
public:
    static std::wstring GetIniPath();
    static SnipSettings LoadSnip();
    static void SaveSnip(const SnipSettings& s);
    static PhotosSettings LoadPhotos();
    static void SavePhotos(const PhotosSettings& s);
    static OcrConfig LoadOcr();
    static void SaveOcr(const OcrConfig& c);
    static void EnsureOcrIniTemplate();
    static std::wstring ProtectSecretForIni(std::wstring_view plain);
    static std::wstring UnprotectSecretFromIni(std::wstring_view stored);
    static bool IsSnipAutoRunEnabled();
    static void SetSnipAutoRunEnabled(bool enable);
};

} // namespace lite
