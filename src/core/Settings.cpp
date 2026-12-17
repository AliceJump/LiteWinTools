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

struct CryptBlob {
    DWORD cbData = 0;
    BYTE* pbData = nullptr;
};

constexpr DWORD kCryptProtectUiForbidden = 0x1;

std::wstring EncodeBase64Wide(const uint8_t* data, size_t len) {
    static constexpr wchar_t kTbl[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::wstring out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t b0 = data[i];
        uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(triple >> 18) & 0x3F]);
        out.push_back(kTbl[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTbl[(triple >> 6) & 0x3F] : L'=');
        out.push_back((i + 2 < len) ? kTbl[triple & 0x3F] : L'=');
    }
    return out;
}

bool DecodeBase64Wide(std::wstring_view b64, std::vector<uint8_t>& out) {
    out.clear();
    if (b64.empty() || (b64.size() % 4) != 0) return false;
    auto valOf = [](wchar_t ch) -> int {
        if (ch >= L'A' && ch <= L'Z') return ch - L'A';
        if (ch >= L'a' && ch <= L'z') return ch - L'a' + 26;
        if (ch >= L'0' && ch <= L'9') return ch - L'0' + 52;
        if (ch == L'+') return 62;
        if (ch == L'/') return 63;
        return -1;
    };
    out.reserve((b64.size() / 4) * 3);
    for (size_t i = 0; i < b64.size(); i += 4) {
        int c0 = valOf(b64[i]);
        int c1 = valOf(b64[i + 1]);
        bool p2 = (b64[i + 2] == L'=');
        bool p3 = (b64[i + 3] == L'=');
        int c2 = p2 ? 0 : valOf(b64[i + 2]);
        int c3 = p3 ? 0 : valOf(b64[i + 3]);
        if (c0 < 0 || c1 < 0 || (!p2 && c2 < 0) || (!p3 && c3 < 0) || (p2 && !p3)) return false;
        uint32_t triple = (static_cast<uint32_t>(c0) << 18) | (static_cast<uint32_t>(c1) << 12) |
                          (static_cast<uint32_t>(c2) << 6) | static_cast<uint32_t>(c3);
        out.push_back(static_cast<uint8_t>((triple >> 16) & 0xFF));
        if (!p2) out.push_back(static_cast<uint8_t>((triple >> 8) & 0xFF));
        if (!p3) out.push_back(static_cast<uint8_t>(triple & 0xFF));
    }
    return true;
}

HMODULE GetCrypt32Module() noexcept {
    static HMODULE s_crypt32 = LoadLibraryExW(L"crypt32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return s_crypt32;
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
    s.showCopyFeedback = ReadInt(ini, L"LiteSnip", L"ShowCopyFeedback", 1) != 0;
    s.showMagnifier = ReadInt(ini, L"LiteSnip", L"ShowMagnifier", 1) != 0;
    s.beautifyShadow = ReadInt(ini, L"LiteSnip", L"BeautifyShadow", 0) != 0;
    s.recordFps = Clamp(ReadInt(ini, L"LiteSnip", L"RecordFps", 30), 10, 60);
    s.recordCursor = ReadInt(ini, L"LiteSnip", L"RecordCursor", 1) != 0;
    s.copyVideoFileOnStop = ReadInt(ini, L"LiteSnip", L"CopyVideoFileOnStop", 1) != 0;
    s.hijackSystemHotkeys = ReadInt(ini, L"LiteSnip", L"HijackSystemHotkeys", 1) != 0;
    s.origPrintScreenSnip = Clamp(ReadInt(ini, L"LiteSnip", L"OrigPrintScreenSnip", -1), -1, 2);
    s.lastAnnoColorHex = static_cast<uint32_t>(Clamp(ReadInt(ini, L"LiteSnip", L"LastAnnoColorHex", 0xFF3B30), 0, 0xFFFFFF));
    s.lastStrokeWidth = Clamp(ReadInt(ini, L"LiteSnip", L"LastStrokeWidthTenths", 30), 10, 240) / 10.0f;
    s.lastFontSize = static_cast<float>(Clamp(ReadInt(ini, L"LiteSnip", L"LastFontSize", 20), 10, 72));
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
    WriteInt(ini, L"LiteSnip", L"ShowCopyFeedback", s.showCopyFeedback ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"ShowMagnifier", s.showMagnifier ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"BeautifyShadow", s.beautifyShadow ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"RecordFps", s.recordFps);
    WriteInt(ini, L"LiteSnip", L"RecordCursor", s.recordCursor ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"CopyVideoFileOnStop", s.copyVideoFileOnStop ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"HijackSystemHotkeys", s.hijackSystemHotkeys ? 1 : 0);
    WriteInt(ini, L"LiteSnip", L"OrigPrintScreenSnip", s.origPrintScreenSnip);
    WriteInt(ini, L"LiteSnip", L"LastAnnoColorHex", static_cast<int>(s.lastAnnoColorHex & 0xFFFFFFu));
    WriteInt(ini, L"LiteSnip", L"LastStrokeWidthTenths", Clamp(static_cast<int>(s.lastStrokeWidth * 10.0f + 0.5f), 10, 240));
    WriteInt(ini, L"LiteSnip", L"LastFontSize", Clamp(static_cast<int>(s.lastFontSize + 0.5f), 10, 72));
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
    std::wstring rawKey = ReadStr(ini, L"Ocr", L"ApiKey", L"");
    if (!rawKey.empty()) {
        c.apiKey = UnprotectSecretFromIni(rawKey);
        c.apiKeyFromEnv = false;
    } else {
        c.apiKey = GetEnvVarWide(L"LITE_OCR_API_KEY");
        c.apiKeyFromEnv = !c.apiKey.empty();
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
    if (c.apiKeyFromEnv || c.apiKey.empty()) {
        WriteStr(ini, L"Ocr", L"ApiKey", L"");
    } else {
        WriteStr(ini, L"Ocr", L"ApiKey", ProtectSecretForIni(c.apiKey));
    }
    WriteStr(ini, L"Ocr", L"ApiModel", c.apiModel);
    WriteStr(ini, L"Ocr", L"ApiPrompt", c.apiPrompt);
    WriteInt(ini, L"Ocr", L"ApiTimeoutMs", c.apiTimeoutMs);
}

std::wstring SettingsStore::ProtectSecretForIni(std::wstring_view plain) {
    if (plain.empty()) return {};
    if (plain.size() > 6 && plain.substr(0, 6) == L"dpapi:") {
        return std::wstring(plain);
    }
    HMODULE mod = GetCrypt32Module();
    if (!mod) return std::wstring(plain);
    using CryptProtectDataFn = BOOL(WINAPI*)(CryptBlob*, LPCWSTR, CryptBlob*, PVOID, PVOID, DWORD, CryptBlob*);
    auto fn = reinterpret_cast<CryptProtectDataFn>(GetProcAddress(mod, "CryptProtectData"));
    if (!fn) return std::wstring(plain);

    std::string utf8 = WideToUtf8(plain);
    if (utf8.empty()) return {};
    CryptBlob inBlob{ static_cast<DWORD>(utf8.size()), reinterpret_cast<BYTE*>(utf8.data()) };
    CryptBlob outBlob{};
    if (!fn(&inBlob, L"LiteWinTools.OcrApiKey", nullptr, nullptr, nullptr, kCryptProtectUiForbidden, &outBlob) ||
        !outBlob.pbData || outBlob.cbData == 0) {
        return std::wstring(plain);
    }
    std::wstring encoded = L"dpapi:" + EncodeBase64Wide(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return encoded;
}

std::wstring SettingsStore::UnprotectSecretFromIni(std::wstring_view stored) {
    if (stored.empty()) return {};
    if (stored.size() <= 6 || stored.substr(0, 6) != L"dpapi:") {
        return std::wstring(stored); // backward-compatible plaintext INI entry
    }
    std::vector<uint8_t> cipher;
    if (!DecodeBase64Wide(stored.substr(6), cipher) || cipher.empty()) {
        return {};
    }
    HMODULE mod = GetCrypt32Module();
    if (!mod) return {};
    using CryptUnprotectDataFn = BOOL(WINAPI*)(CryptBlob*, LPWSTR*, CryptBlob*, PVOID, PVOID, DWORD, CryptBlob*);
    auto fn = reinterpret_cast<CryptUnprotectDataFn>(GetProcAddress(mod, "CryptUnprotectData"));
    if (!fn) return {};

    CryptBlob inBlob{ static_cast<DWORD>(cipher.size()), cipher.data() };
    CryptBlob outBlob{};
    if (!fn(&inBlob, nullptr, nullptr, nullptr, nullptr, kCryptProtectUiForbidden, &outBlob) || !outBlob.pbData) {
        return {};
    }
    std::string utf8(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return Utf8ToWide(utf8);
}

void SettingsStore::EnsureOcrIniTemplate() {
    auto ini = GetIniPath();
    wchar_t probe[32]{};
    GetPrivateProfileStringW(L"Ocr", L"ApiModel", L"", probe, 32, ini.c_str());
    if (probe[0] == L'\0') {
        SaveOcr(LoadOcr());
    }
}

namespace {

int RunSilentProcess(std::wstring cmdLine, std::string* outStdout = nullptr) {
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (outStdout) {
        if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return -1;
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | (outStdout ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(
        nullptr, cmdLine.data(), nullptr, nullptr,
        outStdout ? TRUE : FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (hWrite) CloseHandle(hWrite);
    if (!ok) {
        if (hRead) CloseHandle(hRead);
        return -1;
    }

    if (outStdout && hRead) {
        outStdout->clear();
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
            outStdout->append(buf, got);
        }
        CloseHandle(hRead);
    }

    WaitForSingleObject(pi.hProcess, 3500);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
}

bool RawContainsBytes(const std::string& hay, const void* needle, size_t nlen) {
    if (nlen == 0 || hay.size() < nlen) return false;
    const auto* np = static_cast<const char*>(needle);
    for (size_t i = 0; i + nlen <= hay.size(); ++i) {
        if (std::memcmp(hay.data() + i, np, nlen) == 0) return true;
    }
    return false;
}

// Returns 1 = Scheduled Task exists & enabled, 0 = exists & disabled, -1 = no Scheduled Task
int QuerySnipScheduledTaskState() {
    std::string xml;
    int rc = RunSilentProcess(L"schtasks.exe /Query /TN \"LiteSnip\" /XML", &xml);
    if (rc != 0) return -1;
    static constexpr char kDisabledAscii[] = "<Enabled>false</Enabled>";
    static constexpr wchar_t kDisabledUtf16[] = L"<Enabled>false</Enabled>";
    if (RawContainsBytes(xml, kDisabledAscii, sizeof(kDisabledAscii) - 1) ||
        RawContainsBytes(xml, kDisabledUtf16, (sizeof(kDisabledUtf16) - sizeof(wchar_t)))) {
        return 0;
    }
    return 1;
}

void DeleteLegacyRunRegistryValue() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"LiteSnip");
        RegCloseKey(hKey);
    }
}

} // namespace

bool SettingsStore::IsSnipAutoRunEnabled() {
    int taskState = QuerySnipScheduledTaskState();
    if (taskState >= 0) {
        return taskState == 1;
    }
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, cb = 0;
    bool exists = (RegQueryValueExW(hKey, L"LiteSnip", nullptr, &type, nullptr, &cb) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void SettingsStore::SetSnipAutoRunEnabled(bool enable) {
    int taskState = QuerySnipScheduledTaskState();
    if (taskState >= 0) {
        DeleteLegacyRunRegistryValue();
        std::wstring args = enable ? L"/Change /TN \"LiteSnip\" /ENABLE" : L"/Change /TN \"LiteSnip\" /DISABLE";
        if (RunSilentProcess(L"schtasks.exe " + args) != 0) {
            ShellExecuteW(nullptr, L"runas", L"schtasks.exe", args.c_str(), nullptr, SW_HIDE);
        }
        return;
    }

    if (enable) {
        std::wstring exe = GetExePath();
        std::wstring createCmd = L"schtasks.exe /Create /TN \"LiteSnip\" /TR \"\\\"" + exe + L"\\\" --tray\" /SC ONLOGON /RL HIGHEST /F";
        if (RunSilentProcess(createCmd) == 0) {
            DeleteLegacyRunRegistryValue();
            return;
        }
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
            std::wstring cmd = L"\"" + exe + L"\" --tray";
            RegSetValueExW(hKey, L"LiteSnip", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(cmd.c_str()),
                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hKey);
        }
    } else {
        DeleteLegacyRunRegistryValue();
    }
}

} // namespace lite
