#pragma once

#include <windows.h>
#include <shellapi.h>
#include <unknwn.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <memory>
#include <optional>
#include <functional>

namespace lite {

// Minimal zero-overhead COM smart pointer
template <typename T>
class ComPtr {
public:
    ComPtr() noexcept = default;
    ComPtr(std::nullptr_t) noexcept {}
    ComPtr(T* ptr) noexcept : ptr_(ptr) {
        if (ptr_) ptr_->AddRef();
    }
    ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
        if (ptr_) ptr_->AddRef();
    }
    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) {
        other.ptr_ = nullptr;
    }
    ~ComPtr() noexcept { Reset(); }

    ComPtr& operator=(std::nullptr_t) noexcept {
        Reset();
        return *this;
    }
    ComPtr& operator=(const ComPtr& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            if (ptr_) ptr_->AddRef();
        }
        return *this;
    }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void Reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }
    void Attach(T* ptr) noexcept {
        Reset();
        ptr_ = ptr;
    }
    T* Detach() noexcept {
        T* p = ptr_;
        ptr_ = nullptr;
        return p;
    }

    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    bool operator==(std::nullptr_t) const noexcept { return ptr_ == nullptr; }
    bool operator!=(std::nullptr_t) const noexcept { return ptr_ != nullptr; }

    T** GetAddressOf() noexcept { return &ptr_; }
    T** ReleaseAndGetAddressOf() noexcept {
        Reset();
        return &ptr_;
    }
    void** PutVoid() noexcept {
        Reset();
        return reinterpret_cast<void**>(&ptr_);
    }

    template <typename U>
    HRESULT As(ComPtr<U>& out) const noexcept {
        if (!ptr_) return E_POINTER;
        return ptr_->QueryInterface(__uuidof(U), out.PutVoid());
    }

private:
    T* ptr_ = nullptr;
};

struct UniqueHandle {
    HANDLE h = nullptr;
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : h(handle) {}
    ~UniqueHandle() { Reset(); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& o) noexcept : h(o.h) { o.h = nullptr; }
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o) { Reset(); h = o.h; o.h = nullptr; }
        return *this;
    }
    void Reset(HANDLE nh = nullptr) {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = nh;
    }
    explicit operator bool() const { return h != nullptr && h != INVALID_HANDLE_VALUE; }
};

struct PointF {
    float x = 0.0f;
    float y = 0.0f;
};

struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const noexcept { return right - left; }
    float Height() const noexcept { return bottom - top; }
    bool Empty() const noexcept { return right <= left || bottom <= top; }
    bool Contains(float px, float py) const noexcept {
        return px >= left && px <= right && py >= top && py <= bottom;
    }
    RectF Normalized() const noexcept {
        return { std::min(left, right), std::min(top, bottom), std::max(left, right), std::max(top, bottom) };
    }
    RectF Inflated(float dx, float dy) const noexcept {
        return { left - dx, top - dy, right + dx, bottom + dy };
    }
};

struct ColorF {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;

    static constexpr ColorF FromRGBA(uint8_t R, uint8_t G, uint8_t B, uint8_t A = 255) noexcept {
        return { R / 255.0f, G / 255.0f, B / 255.0f, A / 255.0f };
    }
    static constexpr ColorF FromHex(uint32_t rgb, float alpha = 1.0f) noexcept {
        return { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha };
    }
    ColorF WithAlpha(float alpha) const noexcept { return { r, g, b, alpha }; }
    uint32_t ToHexRGB() const noexcept {
        uint32_t R = static_cast<uint32_t>(r <= 0.0f ? 0 : (r >= 1.0f ? 255 : static_cast<int>(r * 255.0f + 0.5f)));
        uint32_t G = static_cast<uint32_t>(g <= 0.0f ? 0 : (g >= 1.0f ? 255 : static_cast<int>(g * 255.0f + 0.5f)));
        uint32_t B = static_cast<uint32_t>(b <= 0.0f ? 0 : (b >= 1.0f ? 255 : static_cast<int>(b * 255.0f + 0.5f)));
        return (R << 16) | (G << 8) | B;
    }
};

// Unified 32-bit BGRA pixel buffer (premultiplied or straight alpha)
struct PixelBuffer {
    int width = 0;
    int height = 0;
    int stride = 0; // bytes per row (width * 4)
    bool premultiplied = false;
    std::vector<uint8_t> pixels; // BGRA byte order

    bool Valid() const noexcept {
        if (width <= 0 || height <= 0 || stride <= 0 ||
            static_cast<uint64_t>(stride) < static_cast<uint64_t>(width) * 4ULL) return false;
        uint64_t need = static_cast<uint64_t>(height) * static_cast<uint64_t>(stride);
        return need > 0 && pixels.size() >= static_cast<size_t>(need);
    }

    void Allocate(int w, int h, bool premul = false) {
        if (w <= 0 || h <= 0 || static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > 268435456ULL) {
            Clear();
            return;
        }
        width = w;
        height = h;
        stride = w * 4;
        premultiplied = premul;
        pixels.assign(static_cast<size_t>(stride) * static_cast<size_t>(height), 0);
    }

    void Clear() {
        width = height = stride = 0;
        pixels.clear();
        pixels.shrink_to_fit();
    }

    uint8_t* Row(int y) noexcept { return pixels.data() + static_cast<size_t>(y) * stride; }
    const uint8_t* Row(int y) const noexcept { return pixels.data() + static_cast<size_t>(y) * stride; }

    PixelBuffer Crop(int x, int y, int w, int h) const {
        PixelBuffer out;
        if (!Valid()) return out;
        int x0 = std::clamp(x, 0, width);
        int y0 = std::clamp(y, 0, height);
        int x1 = std::clamp(x + w, 0, width);
        int y1 = std::clamp(y + h, 0, height);
        int cw = x1 - x0;
        int ch = y1 - y0;
        if (cw <= 0 || ch <= 0) return out;
        out.Allocate(cw, ch, premultiplied);
        for (int row = 0; row < ch; ++row) {
            std::memcpy(out.Row(row), Row(y0 + row) + x0 * 4, static_cast<size_t>(cw) * 4);
        }
        return out;
    }

    void ConvertToPremultiplied() {
        if (!Valid() || premultiplied) return;
        for (int y = 0; y < height; ++y) {
            uint8_t* p = Row(y);
            for (int x = 0; x < width; ++x, p += 4) {
                uint32_t a = p[3];
                if (a == 255) continue;
                if (a == 0) { p[0] = p[1] = p[2] = 0; }
                else {
                    p[0] = static_cast<uint8_t>((p[0] * a + 127) / 255);
                    p[1] = static_cast<uint8_t>((p[1] * a + 127) / 255);
                    p[2] = static_cast<uint8_t>((p[2] * a + 127) / 255);
                }
            }
        }
        premultiplied = true;
    }

    PixelBuffer ToStraightAlphaCopy() const {
        PixelBuffer out = *this;
        if (!out.Valid() || !out.premultiplied) return out;
        for (int y = 0; y < out.height; ++y) {
            uint8_t* p = out.Row(y);
            for (int x = 0; x < out.width; ++x, p += 4) {
                uint32_t a = p[3];
                if (a == 0 || a == 255) continue;
                p[0] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[0] * 255 + a / 2) / a));
                p[1] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[1] * 255 + a / 2) / a));
                p[2] = static_cast<uint8_t>(std::min<uint32_t>(255, (p[2] * 255 + a / 2) / a));
            }
        }
        out.premultiplied = false;
        return out;
    }

    void EnsureOpaqueAlpha() {
        if (!Valid()) return;
        for (int y = 0; y < height; ++y) {
            uint8_t* p = Row(y);
            for (int x = 0; x < width; ++x, p += 4) {
                p[3] = 255;
            }
        }
        premultiplied = true;
    }
};

inline std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

inline std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

inline std::wstring FormatFileSize(uint64_t bytes) {
    wchar_t buf[64]{};
    if (bytes < 1024) swprintf_s(buf, L"%llu B", bytes);
    else if (bytes < 1024ULL * 1024) swprintf_s(buf, L"%.1f KB", bytes / 1024.0);
    else if (bytes < 1024ULL * 1024 * 1024) swprintf_s(buf, L"%.2f MB", bytes / (1024.0 * 1024.0));
    else swprintf_s(buf, L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

inline std::wstring GetExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size() - 1) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

inline std::wstring GetExeDir() {
    auto p = GetExePath();
    auto pos = p.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : p.substr(0, pos);
}

inline std::wstring GetEnvVarWide(const wchar_t* name) {
    if (!name || !*name) return {};
    DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0) return {};
    std::wstring buf(need, L'\0');
    DWORD got = GetEnvironmentVariableW(name, buf.data(), need);
    if (got == 0 || got >= need) return {};
    buf.resize(got);
    return buf;
}

inline std::wstring ExpandEnvStringsWide(const std::wstring& input) {
    if (input.empty()) return {};
    DWORD need = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
    if (need == 0) return input;
    std::wstring buf(need, L'\0');
    DWORD got = ExpandEnvironmentStringsW(input.c_str(), buf.data(), need);
    if (got == 0 || got > need) return input;
    buf.resize(got > 0 ? got - 1 : 0);
    return buf;
}

inline std::wstring GetLocalAppDataDir() {
    std::wstring dir = GetEnvVarWide(L"LOCALAPPDATA");
    if (dir.empty()) dir = GetExeDir();
    dir += L"\\LiteWinTools";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline std::wstring ReadUserShellFolder(const wchar_t* valueName) {
    DWORD cb = 0;
    DWORD type = 0;
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
            valueName, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
            &type, nullptr, &cb) != ERROR_SUCCESS || cb < sizeof(wchar_t)) {
        return {};
    }
    std::wstring raw(cb / sizeof(wchar_t), L'\0');
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
            valueName, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
            &type, raw.data(), &cb) != ERROR_SUCCESS) {
        return {};
    }
    while (!raw.empty() && raw.back() == L'\0') raw.pop_back();
    if (raw.empty()) return {};
    return ExpandEnvStringsWide(raw);
}

inline std::wstring GetDefaultScreenshotsDir() {
    // Prefer real Windows Screenshots folder (respects OneDrive / relocated shell folders) without loading ole32.dll
    std::wstring shots = ReadUserShellFolder(L"{B7BEDE81-DF94-4682-A7D8-57A52620B86F}");
    if (!shots.empty()) {
        CreateDirectoryW(shots.c_str(), nullptr);
        return shots;
    }
    std::wstring pics = ReadUserShellFolder(L"My Pictures");
    if (!pics.empty()) {
        CreateDirectoryW(pics.c_str(), nullptr);
        std::wstring dir = pics + L"\\Screenshots";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    std::wstring profile = GetEnvVarWide(L"USERPROFILE");
    if (!profile.empty()) {
        CreateDirectoryW((profile + L"\\Pictures").c_str(), nullptr);
        std::wstring dir = profile + L"\\Pictures\\Screenshots";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    return GetExeDir();
}

inline std::wstring FormatCurrentTimestampForFilename() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    swprintf_s(buf, L"%04u%02u%02u_%02u%02u%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

inline std::wstring MakeUniqueFilePath(const std::wstring& dir, const std::wstring& prefix, const std::wstring& extNoDot) {
    std::wstring cleanDir = dir;
    while (!cleanDir.empty() && (cleanDir.back() == L'\\' || cleanDir.back() == L'/')) cleanDir.pop_back();
    std::wstring cleanExt = extNoDot;
    if (!cleanExt.empty() && cleanExt.front() == L'.') cleanExt.erase(0, 1);
    if (cleanExt.empty()) cleanExt = L"png";

    std::wstring ts = FormatCurrentTimestampForFilename();
    std::wstring base = cleanDir + L"\\" + prefix + L"_" + ts;
    std::wstring candidate = base + L"." + cleanExt;
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }
    for (int i = 1; i <= 999; ++i) {
        wchar_t suffix[16]{};
        swprintf_s(suffix, L"_%02d", i);
        candidate = base + suffix + L"." + cleanExt;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }
    return base + L"_" + std::to_wstring(GetTickCount64() % 100000ULL) + L"." + cleanExt;
}

inline std::wstring QueryDropFirstFile(HDROP hDrop) {
    UINT need = DragQueryFileW(hDrop, 0, nullptr, 0);
    if (need == 0) return {};
    std::wstring path(static_cast<size_t>(need) + 1, L'\0');
    UINT got = DragQueryFileW(hDrop, 0, path.data(), need + 1);
    path.resize(got);
    return path;
}

inline std::wstring EnsureFileExtension(std::wstring path, const wchar_t* desiredExtNoDot) {
    if (path.empty() || !desiredExtNoDot || !*desiredExtNoDot) return path;
    auto slash = path.find_last_of(L"\\/");
    auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        path += L".";
        path += desiredExtNoDot;
    }
    return path;
}

template <typename T>
constexpr T Clamp(T v, T lo, T hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

constexpr float Lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

} // namespace lite
