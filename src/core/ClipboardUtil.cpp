#include "core/ClipboardUtil.h"
#include "core/ImageCodec.h"

namespace lite {

namespace {
bool OpenClipboardWithRetry(HWND owner) {
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(owner)) return true;
        Sleep(10);
    }
    return false;
}
} // namespace

bool ClipboardUtil::CopyText(std::wstring_view text, HWND owner) {
    if (!OpenClipboardWithRetry(owner)) return false;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hg) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(hg);
    if (dst) {
        std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
        static_cast<wchar_t*>(dst)[text.size()] = L'\0';
        GlobalUnlock(hg);
    }
    if (!SetClipboardData(CF_UNICODETEXT, hg)) {
        GlobalFree(hg);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

bool ClipboardUtil::CopyImage(const PixelBuffer& pb, HWND owner) {
    if (!pb.Valid()) return false;
    PixelBuffer straight = pb.premultiplied ? pb.ToStraightAlphaCopy() : pb;

    std::vector<uint8_t> pngBytes;
    ImageCodec::EncodePngToMemory(straight, pngBytes);

    if (!OpenClipboardWithRetry(owner)) return false;
    EmptyClipboard();

    // 1. Standard "PNG" format (preserves exact alpha in browsers, QQ, WeChat, Word, Office)
    if (!pngBytes.empty()) {
        UINT cfPng = RegisterClipboardFormatW(L"PNG");
        if (cfPng) {
            HGLOBAL hPng = GlobalAlloc(GMEM_MOVEABLE, pngBytes.size());
            if (hPng) {
                void* p = GlobalLock(hPng);
                if (p) {
                    std::memcpy(p, pngBytes.data(), pngBytes.size());
                    GlobalUnlock(hPng);
                }
                if (!SetClipboardData(cfPng, hPng)) GlobalFree(hPng);
            }
        }
    }

    // 2. CF_DIBV5 (32bpp BGRA bottom-up with alpha mask)
    size_t imgSize = static_cast<size_t>(straight.width) * straight.height * 4;
    {
        HGLOBAL hDib5 = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + imgSize);
        if (hDib5) {
            auto* hdr = static_cast<BITMAPV5HEADER*>(GlobalLock(hDib5));
            if (hdr) {
                std::memset(hdr, 0, sizeof(BITMAPV5HEADER));
                hdr->bV5Size = sizeof(BITMAPV5HEADER);
                hdr->bV5Width = straight.width;
                hdr->bV5Height = straight.height; // bottom-up
                hdr->bV5Planes = 1;
                hdr->bV5BitCount = 32;
                hdr->bV5Compression = BI_BITFIELDS;
                hdr->bV5SizeImage = static_cast<DWORD>(imgSize);
                hdr->bV5RedMask = 0x00FF0000;
                hdr->bV5GreenMask = 0x0000FF00;
                hdr->bV5BlueMask = 0x000000FF;
                hdr->bV5AlphaMask = 0xFF000000;
                hdr->bV5CSType = LCS_sRGB;
                hdr->bV5Intent = LCS_GM_IMAGES;

                uint8_t* dst = reinterpret_cast<uint8_t*>(hdr + 1);
                for (int y = 0; y < straight.height; ++y) {
                    std::memcpy(dst + static_cast<size_t>(y) * straight.stride,
                        straight.Row(straight.height - 1 - y), straight.stride);
                }
                GlobalUnlock(hDib5);
            }
            if (!SetClipboardData(CF_DIBV5, hDib5)) GlobalFree(hDib5);
        }
    }

    // 3. CF_DIB (24bpp RGB on white background for maximum legacy app compatibility)
    int bgrStride = ((straight.width * 3 + 3) & ~3);
    size_t bgrSize = static_cast<size_t>(bgrStride) * straight.height;
    {
        HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + bgrSize);
        if (hDib) {
            auto* bih = static_cast<BITMAPINFOHEADER*>(GlobalLock(hDib));
            if (bih) {
                std::memset(bih, 0, sizeof(BITMAPINFOHEADER));
                bih->biSize = sizeof(BITMAPINFOHEADER);
                bih->biWidth = straight.width;
                bih->biHeight = straight.height;
                bih->biPlanes = 1;
                bih->biBitCount = 24;
                bih->biCompression = BI_RGB;
                bih->biSizeImage = static_cast<DWORD>(bgrSize);

                uint8_t* dstBase = reinterpret_cast<uint8_t*>(bih + 1);
                for (int y = 0; y < straight.height; ++y) {
                    const uint8_t* src = straight.Row(straight.height - 1 - y);
                    uint8_t* dst = dstBase + static_cast<size_t>(y) * bgrStride;
                    for (int x = 0; x < straight.width; ++x) {
                        uint32_t a = src[x * 4 + 3];
                        uint32_t inv = 255 - a;
                        dst[x * 3 + 0] = static_cast<uint8_t>((src[x * 4 + 0] * a + 255 * inv) / 255);
                        dst[x * 3 + 1] = static_cast<uint8_t>((src[x * 4 + 1] * a + 255 * inv) / 255);
                        dst[x * 3 + 2] = static_cast<uint8_t>((src[x * 4 + 2] * a + 255 * inv) / 255);
                    }
                }
                GlobalUnlock(hDib);
            }
            if (!SetClipboardData(CF_DIB, hDib)) GlobalFree(hDib);
        }
    }

    CloseClipboard();
    return true;
}

bool ClipboardUtil::GetImage(PixelBuffer& outPremul, HWND owner) {
    if (!OpenClipboardWithRetry(owner)) return false;
    bool ok = false;

    UINT cfPng = RegisterClipboardFormatW(L"PNG");
    if (cfPng && IsClipboardFormatAvailable(cfPng)) {
        HANDLE h = GetClipboardData(cfPng);
        if (h) {
            size_t sz = GlobalSize(h);
            const uint8_t* p = static_cast<const uint8_t*>(GlobalLock(h));
            if (p && sz > 0) {
                ok = ImageCodec::DecodeFromMemory(p, sz, outPremul);
                GlobalUnlock(h);
            }
        }
    }

    auto decodeDibHandle = [&](HANDLE h) -> bool {
        if (!h) return false;
        size_t totalSz = GlobalSize(h);
        if (totalSz < sizeof(BITMAPINFOHEADER)) return false;
        const auto* base = static_cast<const uint8_t*>(GlobalLock(h));
        if (!base) return false;
        bool decoded = false;
        const auto* bih = reinterpret_cast<const BITMAPINFOHEADER*>(base);
        if (bih->biSize >= sizeof(BITMAPINFOHEADER) && bih->biSize <= totalSz &&
            bih->biWidth > 0 && bih->biWidth <= 32768 &&
            bih->biHeight != 0 && bih->biHeight != INT_MIN) {
            int w = bih->biWidth;
            int absH = (bih->biHeight < 0) ? -bih->biHeight : bih->biHeight;
            bool topDown = bih->biHeight < 0;
            int bpp = bih->biBitCount;
            DWORD comp = bih->biCompression;
            if (absH <= 32768 && (bpp == 24 || bpp == 32) && (comp == BI_RGB || comp == BI_BITFIELDS)) {
                uint64_t offset = bih->biSize;
                uint32_t rMask = 0x00FF0000u, gMask = 0x0000FF00u, bMask = 0x000000FFu, aMask = 0xFF000000u;
                if (comp == BI_BITFIELDS) {
                    if (bih->biSize == sizeof(BITMAPINFOHEADER)) {
                        if (offset + 12 <= totalSz) {
                            const auto* masks = reinterpret_cast<const uint32_t*>(base + offset);
                            rMask = masks[0]; gMask = masks[1]; bMask = masks[2];
                            aMask = ~(rMask | gMask | bMask);
                            offset += 12;
                        } else {
                            GlobalUnlock(h);
                            return false;
                        }
                    } else if (bih->biSize >= sizeof(BITMAPV4HEADER)) {
                        const auto* v4 = reinterpret_cast<const BITMAPV4HEADER*>(base);
                        rMask = v4->bV4RedMask;
                        gMask = v4->bV4GreenMask;
                        bMask = v4->bV4BlueMask;
                        aMask = v4->bV4AlphaMask;
                    }
                }
                if (bih->biClrUsed > 0 && bih->biClrUsed <= 65536) {
                    offset += static_cast<uint64_t>(bih->biClrUsed) * 4ULL;
                }
                uint64_t srcStride = ((static_cast<uint64_t>(w) * static_cast<uint64_t>(bpp) + 31ULL) / 32ULL) * 4ULL;
                uint64_t needBytes = offset + srcStride * static_cast<uint64_t>(absH);
                if (needBytes <= totalSz) {
                    auto maskShift = [](uint32_t m) -> int {
                        if (m == 0) return 0;
                        int s = 0;
                        while ((m & 1u) == 0u) { m >>= 1; ++s; }
                        return s;
                    };
                    auto maskScale = [](uint32_t m, int shift) -> uint32_t {
                        return (m >> shift);
                    };
                    bool standardBgra = (rMask == 0x00FF0000u && gMask == 0x0000FF00u && bMask == 0x000000FFu);
                    int rSh = maskShift(rMask), gSh = maskShift(gMask), bSh = maskShift(bMask), aSh = maskShift(aMask);
                    uint32_t rMax = std::max(1u, maskScale(rMask, rSh));
                    uint32_t gMax = std::max(1u, maskScale(gMask, gSh));
                    uint32_t bMax = std::max(1u, maskScale(bMask, bSh));
                    uint32_t aMax = maskScale(aMask, aSh);

                    const uint8_t* pixels = base + offset;
                    outPremul.Allocate(w, absH, false);
                    if (outPremul.Valid()) {
                        bool anyAlpha = false;
                        for (int y = 0; y < absH; ++y) {
                            int sy = topDown ? y : (absH - 1 - y);
                            const uint8_t* src = pixels + static_cast<size_t>(sy) * static_cast<size_t>(srcStride);
                            uint8_t* dst = outPremul.Row(y);
                            for (int x = 0; x < w; ++x) {
                                if (bpp == 32) {
                                    if (standardBgra) {
                                        dst[x * 4 + 0] = src[x * 4 + 0];
                                        dst[x * 4 + 1] = src[x * 4 + 1];
                                        dst[x * 4 + 2] = src[x * 4 + 2];
                                        dst[x * 4 + 3] = (aMask != 0) ? src[x * 4 + 3] : 255;
                                    } else {
                                        uint32_t px = 0;
                                        std::memcpy(&px, src + x * 4, 4);
                                        dst[x * 4 + 0] = static_cast<uint8_t>((((px & bMask) >> bSh) * 255u) / bMax);
                                        dst[x * 4 + 1] = static_cast<uint8_t>((((px & gMask) >> gSh) * 255u) / gMax);
                                        dst[x * 4 + 2] = static_cast<uint8_t>((((px & rMask) >> rSh) * 255u) / rMax);
                                        dst[x * 4 + 3] = (aMax > 0) ? static_cast<uint8_t>((((px & aMask) >> aSh) * 255u) / aMax) : 255;
                                    }
                                    if (dst[x * 4 + 3] != 0) anyAlpha = true;
                                } else {
                                    dst[x * 4 + 0] = src[x * 3 + 0];
                                    dst[x * 4 + 1] = src[x * 3 + 1];
                                    dst[x * 4 + 2] = src[x * 3 + 2];
                                    dst[x * 4 + 3] = 255;
                                }
                            }
                        }
                        if (bpp == 32 && !anyAlpha) outPremul.EnsureOpaqueAlpha();
                        else outPremul.ConvertToPremultiplied();
                        decoded = true;
                    }
                }
            }
        }
        GlobalUnlock(h);
        return decoded;
    };

    if (!ok && IsClipboardFormatAvailable(CF_DIBV5)) {
        ok = decodeDibHandle(GetClipboardData(CF_DIBV5));
    }
    if (!ok && IsClipboardFormatAvailable(CF_DIB)) {
        ok = decodeDibHandle(GetClipboardData(CF_DIB));
    }

    CloseClipboard();
    return ok;
}

bool ClipboardUtil::CopyFileDropList(const std::vector<std::wstring>& filePaths, HWND owner) {
    struct Win32DropFilesHeader {
        DWORD pFiles;
        POINT pt;
        BOOL fNC;
        BOOL fWide;
    };
    static_assert(sizeof(Win32DropFilesHeader) == 20, "DROPFILES layout must be 20 bytes");

    size_t totalWchars = 1; // trailing double-NUL terminator
    size_t validCount = 0;
    for (const auto& p : filePaths) {
        if (!p.empty()) {
            totalWchars += p.size() + 1;
            ++validCount;
        }
    }
    if (validCount == 0) return false;
    if (!OpenClipboardWithRetry(owner)) return false;
    EmptyClipboard();

    size_t totalBytes = sizeof(Win32DropFilesHeader) + totalWchars * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hg) {
        CloseClipboard();
        return false;
    }
    auto* raw = static_cast<uint8_t*>(GlobalLock(hg));
    if (raw) {
        auto* hdr = reinterpret_cast<Win32DropFilesHeader*>(raw);
        hdr->pFiles = sizeof(Win32DropFilesHeader);
        hdr->fWide = TRUE;
        auto* dst = reinterpret_cast<wchar_t*>(raw + sizeof(Win32DropFilesHeader));
        for (const auto& p : filePaths) {
            if (p.empty()) continue;
            std::memcpy(dst, p.data(), p.size() * sizeof(wchar_t));
            dst += p.size();
            *dst++ = L'\0';
        }
        *dst = L'\0';
        GlobalUnlock(hg);
    }
    if (!SetClipboardData(CF_HDROP, hg)) {
        GlobalFree(hg);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

std::wstring ClipboardUtil::GetFileDropFirstPath(HWND owner) {
    if (!OpenClipboardWithRetry(owner)) return {};
    std::wstring out;
    if (IsClipboardFormatAvailable(CF_HDROP)) {
        HANDLE h = GetClipboardData(CF_HDROP);
        if (h) {
            out = QueryDropFirstFile(static_cast<HDROP>(h));
        }
    }
    CloseClipboard();
    return out;
}

} // namespace lite
