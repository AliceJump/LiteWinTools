#include "core/Settings.h"
#include "core/Common.h"
#include <windows.h>

namespace lite {

namespace {
std::wstring ReadStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const wchar_t* def) {
    std::wstring buf(4096, L'\0');
    DWORD got = GetPrivateProfileStringW(sec, key, def, buf.data(), static_cast<DWORD>(buf.size()), ini.c_str());
    buf.resize(got);
    return buf;
}
int ReadInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(sec, key, def, ini.c_str()));
}
void WriteStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(sec, key, val.c_str(), ini.c_str());
}
void WriteInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int val) {
    WritePrivateProfileStringW(sec, key, std::to_wstring(val).c_str(), ini.c_str());
}
} // namespace

std::wstring SettingsStore::GetIniPath() {
    return GetLocalAppDataDir() + L"\\settings.ini";
}

SnipSettings SettingsStore::LoadSnip() {
    SnipSettings s;
    auto ini = GetIniPath();
    auto defDir = GetDefaultScreenshotsDir();
    s.saveDir = ReadStr(ini, L"LiteSnip", L"SaveDir", defDir.c_str());
    if (s.saveDir.empty()) s.saveDir = defDir;
    s.defaultFormat = ReadStr(ini, L"LiteSnip", L"DefaultFormat", L"png");
    s.jpegQuality = Clamp(ReadInt(ini, L"LiteSnip", L"JpegQuality", 92), 10, 100);
    s.autoCopyOnCapture = ReadInt(ini, L"LiteSnip", L"AutoCopy", 1) != 0;
    s.instantCopyOnRelease = ReadInt(ini, L"LiteSnip", L"InstantCopyOnRelease", 1) != 0;
    s.autoSaveOnCapture = ReadInt(ini, L"LiteSnip", L"AutoSave", 0) != 0;
    s.showMagnifier = ReadInt(ini, L"LiteSnip", L"ShowMagnifier", 1) != 0;
    s.beautifyShadow = ReadInt(ini, L"LiteSnip", L"BeautifyShadow", 0) != 0;
    s.recordFps = Clamp(ReadInt(ini, L"LiteSnip", L"RecordFps", 30), 10, 60);
    s.recordCursor = ReadInt(ini, L"LiteSnip", L"RecordCursor", 1) != 0;
    s.hijackSystemHotkeys = ReadInt(ini, L"LiteSnip", L"HijackSystemHotkeys", 1) != 0;
    s.origPrintScreenSnip = Clamp(ReadInt(ini, L"LiteSnip", L"OrigPrintScreenSnip", -1), -1, 2);
    s.hkRegionMod = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkRegionMod", MOD_ALT));
    s.hkRegionVk = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkRegionVk", 'A'));
    s.hkFullMod = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkFullMod", MOD_ALT));
    s.hkFullVk = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkFullVk", 'S'));
    s.hkDelayMod = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkDelayMod", MOD_ALT));
    s.hkDelayVk = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkDelayVk", 'D'));
    s.hkRecordMod = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkRecordMod", MOD_ALT));
    s.hkRecordVk = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkRecordVk", 'R'));
    s.hkOcrMod = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkOcrMod", MOD_ALT));
    s.hkOcrVk = static_cast<uint32_t>(ReadInt(ini, L"LiteSnip", L"HkOcrVk", 'O'));
    s.ocrLang = ReadStr(ini, L"LiteSnip", L"OcrLang", L"");
    return s;
}

void SettingsStore::SaveSnip(const SnipSettings& s) {
    auto ini = GetIniPath();
    WriteStr(ini, L"LiteSnip", L"SaveDir", s.saveDir);
    WriteStr(ini, L"LiteSnip", L"DefaultFormat", s.defaultFormat);
    WriteInt(ini, L"LiteSnip", L"JpegQuality", s.jpegQuality);
    WriteInt(ini, L"LiteSnip", L"AutoCopy", s.autoCopyOnCapture ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"InstantCopyOnRelease", s.instantCopyOnRelease ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"AutoSave", s.autoSaveOnCapture ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"ShowMagnifier", s.showMagnifier ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"BeautifyShadow", s.beautifyShadow ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"RecordFps", s.recordFps);
    WriteInt(ini, L"LiteSnip", L"RecordCursor", s.recordCursor ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"HijackSystemHotkeys", s.hijackSystemHotkeys ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"OrigPrintScreenSnip", s.origPrintScreenSnip);
    WriteInt(ini, L"LiteSnip", L"HkRegionMod", static_cast<int>(s.hkRegionMod));
    WriteInt(ini, L"LiteSnip", L"HkRegionVk", static_cast<int>(s.hkRegionVk));
    WriteInt(ini, L"LiteSnip", L"HkFullMod", static_cast<int>(s.hkFullMod));
    WriteInt(ini, L"LiteSnip", L"HkFullVk", static_cast<int>(s.hkFullVk));
    WriteInt(ini, L"LiteSnip", L"HkDelayMod", static_cast<int>(s.hkDelayMod));
    WriteInt(ini, L"LiteSnip", L"HkDelayVk", static_cast<int>(s.hkDelayVk));
    WriteInt(ini, L"LiteSnip", L"HkRecordMod", static_cast<int>(s.hkRecordMod));
    WriteInt(ini, L"LiteSnip", L"HkRecordVk", static_cast<int>(s.hkRecordVk));
    WriteInt(ini, L"LiteSnip", L"HkOcrMod", static_cast<int>(s.hkOcrMod));
    WriteInt(ini, L"LiteSnip", L"HkOcrVk", static_cast<int>(s.hkOcrVk));
    if (!s.ocrLang.empty()) WriteStr(ini, L"LiteSnip", L"OcrLang", s.ocrLang);
}

PhotosSettings SettingsStore::LoadPhotos() {
    PhotosSettings s;
    auto ini = GetIniPath();
    s.wheelZooms = ReadInt(ini, L"LitePhotos", L"WheelZooms", 1) != 0;
    s.showFilmstrip = ReadInt(ini, L"LitePhotos", L"ShowFilmstrip", 1) != 0;
    s.showInfoPanel = ReadInt(ini, L"LitePhotos", L"ShowInfoPanel", 0) != 0;
    s.transparencyBg = Clamp(ReadInt(ini, L"LitePhotos", L"TransparencyBg", 0), 0, 2);
    s.slideshowIntervalMs = Clamp(ReadInt(ini, L"LitePhotos", L"SlideshowIntervalMs", 3000), 1000, 30000);
    s.pixelGridWhenZoomed = ReadInt(ini, L"LitePhotos", L"PixelGrid", 1) != 0;
    s.jpegSaveQuality = Clamp(ReadInt(ini, L"LitePhotos", L"JpegQuality", 92), 10, 100);
    s.ocrLang = ReadStr(ini, L"LitePhotos", L"OcrLang", L"");
    return s;
}

void SettingsStore::SavePhotos(const PhotosSettings& s) {
    auto ini = GetIniPath();
    WriteInt(ini, L"LitePhotos", L"WheelZooms", s.wheelZooms ? 1 : 0);
    WriteInt(ini, L"LitePhotos", L"ShowFilmstrip", s.showFilmstrip ? 1 : 0);
    WriteInt(ini, L"LitePhotos", L"ShowInfoPanel", s.showInfoPanel ? 1 : 0);
    WriteInt(ini, L"LitePhotos", L"TransparencyBg", s.transparencyBg);
    WriteInt(ini, L"LitePhotos", L"SlideshowIntervalMs", s.slideshowIntervalMs);
    WriteInt(ini, L"LitePhotos", L"PixelGrid", s.pixelGridWhenZoomed ? 1 : 0);
    WriteInt(ini, L"LitePhotos", L"JpegQuality", s.jpegSaveQuality);
    if (!s.ocrLang.empty()) WriteStr(ini, L"LitePhotos", L"OcrLang", s.ocrLang);
}

OcrConfig SettingsStore::LoadOcr() {
    OcrConfig c;
    auto ini = GetIniPath();
    int tierVal = Clamp(ReadInt(ini, L"Ocr", L"DefaultTier", 0), 0, 3);
    c.defaultTier = static_cast<OcrTier>(tierVal);
    c.lang = ReadStr(ini, L"Ocr", L"Lang", L"zh-Hans-CN");
    if (c.lang.empty()) c.lang = L"zh-Hans-CN";
    c.cleanCjkSpaces = ReadInt(ini, L"Ocr", L"CleanCjkSpaces", 1) != 0;
    c.modelDir = ReadStr(ini, L"Ocr", L"ModelDir", L"");
    c.apiUrl = ReadStr(ini, L"Ocr", L"ApiUrl", L"");
    c.apiKey = ReadStr(ini, L"Ocr", L"ApiKey", L"");
    if (c.apiKey.empty()) {
        c.apiKey = GetEnvVarWide(L"LITE_OCR_API_KEY");
    }
    c.apiModel = ReadStr(ini, L"Ocr", L"ApiModel", L"gpt-4o-mini");
    if (c.apiModel.empty()) c.apiModel = L"gpt-4o-mini";
    std::wstring prompt = ReadStr(ini, L"Ocr", L"ApiPrompt", c.apiPrompt.c_str());
    if (!prompt.empty()) c.apiPrompt = prompt;
    c.apiTimeoutMs = Clamp(ReadInt(ini, L"Ocr", L"ApiTimeoutMs", 30000), 3000, 120000);
    return c;
}

void SettingsStore::SaveOcr(const OcrConfig& c) {
    auto ini = GetIniPath();
    WriteInt(ini, L"Ocr", L"DefaultTier", static_cast<int>(c.defaultTier));
    WriteStr(ini, L"Ocr", L"Lang", c.lang);
    WriteInt(ini, L"Ocr", L"CleanCjkSpaces", c.cleanCjkSpaces ? 1 : 0);
    WriteStr(ini, L"Ocr", L"ModelDir", c.modelDir);
    WriteStr(ini, L"Ocr", L"ApiUrl", c.apiUrl);
    WriteStr(ini, L"Ocr", L"ApiKey", c.apiKey);
    WriteStr(ini, L"Ocr", L"ApiModel", c.apiModel);
    WriteStr(ini, L"Ocr", L"ApiPrompt", c.apiPrompt);
    WriteInt(ini, L"Ocr", L"ApiTimeoutMs", c.apiTimeoutMs);
}

void SettingsStore::EnsureOcrIniTemplate() {
    auto ini = GetIniPath();
    wchar_t probe[32]{};
    GetPrivateProfileStringW(L"Ocr", L"ApiModel", L"", probe, 32, ini.c_str());
    if (probe[0] == L'\0') {
        SaveOcr(LoadOcr());
    }
}

} // namespace lite
