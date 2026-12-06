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
    SetClipboardData(CF_UNICODETEXT, hg);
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

    if (!ok && IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE h = GetClipboardData(CF_DIB);
        if (h) {
            const auto* bih = static_cast<const BITMAPINFOHEADER*>(GlobalLock(h));
            if (bih && bih->biWidth > 0 && bih->biHeight != 0) {
                int w = bih->biWidth;
                int absH = std::abs(bih->biHeight);
                bool topDown = bih->biHeight < 0;
                int bpp = bih->biBitCount;
                if (bpp == 24 || bpp == 32) {
                    size_t offset = bih->biSize;
                    if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER))
                        offset += 12;
                    const uint8_t* pixels = reinterpret_cast<const uint8_t*>(bih) + offset;
                    int srcStride = ((w * bpp + 31) / 32) * 4;
                    outPremul.Allocate(w, absH, false);
                    bool anyAlpha = false;
                    for (int y = 0; y < absH; ++y) {
                        int sy = topDown ? y : (absH - 1 - y);
                        const uint8_t* src = pixels + static_cast<size_t>(sy) * srcStride;
                        uint8_t* dst = outPremul.Row(y);
                        for (int x = 0; x < w; ++x) {
                            if (bpp == 32) {
                                dst[x * 4 + 0] = src[x * 4 + 0];
                                dst[x * 4 + 1] = src[x * 4 + 1];
                                dst[x * 4 + 2] = src[x * 4 + 2];
                                dst[x * 4 + 3] = src[x * 4 + 3];
                                if (src[x * 4 + 3] != 0) anyAlpha = true;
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
                    ok = true;
                }
            }
            GlobalUnlock(h);
        }
    }

    CloseClipboard();
    return ok;
}

} // namespace lite
