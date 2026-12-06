#pragma once

#include <windows.h>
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
};

// Unified 32-bit BGRA pixel buffer (premultiplied or straight alpha)
struct PixelBuffer {
    int width = 0;
    int height = 0;
    int stride = 0; // bytes per row (width * 4)
    bool premultiplied = false;
    std::vector<uint8_t> pixels; // BGRA byte order

    bool Valid() const noexcept { return width > 0 && height > 0 && static_cast<int>(pixels.size()) >= height * stride; }

    void Allocate(int w, int h, bool premul = false) {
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

inline std::wstring GetLocalAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) : GetExeDir();
    dir += L"\\LiteWinTools";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline std::wstring GetDefaultScreenshotsDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? (std::wstring(buf) + L"\\Pictures\\Screenshots") : GetExeDir();
    CreateDirectoryW((std::wstring(buf) + L"\\Pictures").c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline std::wstring FormatCurrentTimestampForFilename() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    swprintf_s(buf, L"%04u%02u%02u_%02u%02u%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

template <typename T>
constexpr T Clamp(T v, T lo, T hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

constexpr float Lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

} // namespace lite
