#include "core/ImageCodec.h"
#include <wincodec.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <fstream>
#include <sstream>
#include <cwctype>
#include <cctype>
#include <cstring>
#include <unordered_set>
#include <cmath>

namespace lite {

namespace {

struct ScopedComInit {
    bool ok = false;
    ScopedComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ok = (hr == S_OK || hr == S_FALSE);
        if (hr == RPC_E_CHANGED_MODE) {
            ok = false; // already initialized as STA on UI thread; do not uninit
        }
    }
    ~ScopedComInit() {
        if (ok) CoUninitialize();
    }
};

ComPtr<IWICImagingFactory2> CreateWicFactory() {
    ComPtr<IWICImagingFactory2> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory2), factory.PutVoid());
    if (FAILED(hr)) {
        ComPtr<IWICImagingFactory> f1;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), f1.PutVoid()))) {
            f1.As(factory);
        }
    }
    return factory;
}

std::wstring FormatFileTimeLocal(const FILETIME& ft) {
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) return {};
    wchar_t buf[64]{};
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u:%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

void FillBasicFileMeta(const std::wstring& path, ImageMetadata& meta) {
    meta.filePath = path;
    auto pos = path.find_last_of(L"\\/");
    meta.fileName = (pos == std::wstring::npos) ? path : path.substr(pos + 1);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        meta.fileSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        meta.modifiedTime = FormatFileTimeLocal(fad.ftLastWriteTime);
    }
}

bool QueryMetaProp(IWICMetadataQueryReader* reader, const wchar_t* query1, const wchar_t* query2, PROPVARIANT& pv) {
    PropVariantInit(&pv);
    if (reader && query1 && SUCCEEDED(reader->GetMetadataByName(query1, &pv)) && pv.vt != VT_EMPTY) return true;
    PropVariantClear(&pv);
    if (reader && query2 && SUCCEEDED(reader->GetMetadataByName(query2, &pv)) && pv.vt != VT_EMPTY) return true;
    PropVariantClear(&pv);
    return false;
}

std::wstring PropToString(const PROPVARIANT& pv) {
    if (pv.vt == VT_LPWSTR && pv.pwszVal) return pv.pwszVal;
    if (pv.vt == VT_LPSTR && pv.pszVal) return Utf8ToWide(pv.pszVal);
    if (pv.vt == VT_UI2) return std::to_wstring(pv.uiVal);
    if (pv.vt == VT_UI4) return std::to_wstring(pv.ulVal);
    if (pv.vt == VT_I4) return std::to_wstring(pv.lVal);
    return {};
}

bool PropToURational(const PROPVARIANT& pv, double& out, uint32_t* numOut = nullptr, uint32_t* denOut = nullptr) {
    if (pv.vt == VT_UI8) {
        uint32_t num = static_cast<uint32_t>(pv.uhVal.QuadPart & 0xFFFFFFFFULL);
        uint32_t den = static_cast<uint32_t>((pv.uhVal.QuadPart >> 32) & 0xFFFFFFFFULL);
        if (den == 0) return false;
        if (numOut) *numOut = num;
        if (denOut) *denOut = den;
        out = static_cast<double>(num) / static_cast<double>(den);
        return true;
    }
    return false;
}

bool PropToSRational(const PROPVARIANT& pv, double& out) {
    if (pv.vt == VT_I8) {
        int32_t num = static_cast<int32_t>(pv.hVal.QuadPart & 0xFFFFFFFFLL);
        int32_t den = static_cast<int32_t>((pv.hVal.QuadPart >> 32) & 0xFFFFFFFFLL);
        if (den == 0) return false;
        out = static_cast<double>(num) / static_cast<double>(den);
        return true;
    }
    return false;
}

void TrimInPlace(std::wstring& s) {
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\0' || s.back() == L'\r' || s.back() == L'\n')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == L' ') ++i;
    if (i > 0) s.erase(0, i);
}

void ReadExifMetadata(IWICBitmapFrameDecode* frame, ImageMetadata& meta) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (!frame || FAILED(frame->GetMetadataQueryReader(reader.ReleaseAndGetAddressOf())) || !reader) return;

    PROPVARIANT pv{};
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}", pv)) {
        if (pv.vt == VT_UI2) meta.orientation = pv.uiVal;
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/{ushort=271}", L"/ifd/{ushort=271}", pv)) {
        meta.cameraMake = PropToString(pv); TrimInPlace(meta.cameraMake);
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/{ushort=272}", L"/ifd/{ushort=272}", pv)) {
        meta.cameraModel = PropToString(pv); TrimInPlace(meta.cameraModel);
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=42036}", L"/ifd/exif/{ushort=42036}", pv)) {
        meta.lensModel = PropToString(pv); TrimInPlace(meta.lensModel);
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=36867}", L"/ifd/exif/{ushort=36867}", pv)) {
        meta.dateTaken = PropToString(pv); TrimInPlace(meta.dateTaken);
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=37386}", L"/ifd/exif/{ushort=37386}", pv)) {
        double fl = 0;
        if (PropToURational(pv, fl) && fl > 0) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%.1f mm", fl);
            meta.focalLength = buf;
        }
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=33437}", L"/ifd/exif/{ushort=33437}", pv)) {
        double fn = 0;
        if (PropToURational(pv, fn) && fn > 0) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"f/%.1f", fn);
            meta.aperture = buf;
        }
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=33434}", L"/ifd/exif/{ushort=33434}", pv)) {
        double et = 0;
        uint32_t num = 0, den = 0;
        if (PropToURational(pv, et, &num, &den) && et > 0) {
            wchar_t buf[32]{};
            if (et < 0.5 && num > 0) {
                int inv = static_cast<int>(std::lround(static_cast<double>(den) / static_cast<double>(num)));
                swprintf_s(buf, L"1/%d s", std::max(1, inv));
            } else {
                swprintf_s(buf, L"%.2f s", et);
            }
            meta.exposureTime = buf;
        }
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=34855}", L"/ifd/exif/{ushort=34855}", pv)) {
        if (pv.vt == VT_UI2) meta.isoSpeed = L"ISO " + std::to_wstring(pv.uiVal);
        else if (pv.vt == VT_UI4) meta.isoSpeed = L"ISO " + std::to_wstring(pv.ulVal);
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=37380}", L"/ifd/exif/{ushort=37380}", pv)) {
        double ev = 0;
        if (PropToSRational(pv, ev)) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"%+.1f EV", ev);
            meta.exposureBias = buf;
        }
        PropVariantClear(&pv);
    }
    if (QueryMetaProp(reader.Get(), L"/app1/ifd/exif/{ushort=40961}", L"/ifd/exif/{ushort=40961}", pv)) {
        if (pv.vt == VT_UI2) {
            meta.colorSpace = (pv.uiVal == 1) ? L"sRGB" : (pv.uiVal == 65535 ? L"Uncalibrated / Wide" : std::to_wstring(pv.uiVal));
        }
        PropVariantClear(&pv);
    }
}

WICBitmapTransformOptions OrientationToTransform(int orientation) {
    switch (orientation) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

std::wstring FormatNameFromGuid(const GUID& g, const std::wstring& extLower) {
    if (g == GUID_ContainerFormatPng) return L"PNG";
    if (g == GUID_ContainerFormatJpeg) return L"JPEG";
    if (g == GUID_ContainerFormatBmp) return L"BMP";
    if (g == GUID_ContainerFormatGif) return L"GIF";
    if (g == GUID_ContainerFormatTiff) return L"TIFF";
    if (g == GUID_ContainerFormatIco) return L"ICO";
    if (g == GUID_ContainerFormatWmp) return L"JPEG XR";
    if (g == GUID_ContainerFormatDds) return L"DDS";
    if (g == GUID_ContainerFormatWebp) return L"WebP";
    if (g == GUID_ContainerFormatHeif) return L"HEIF / HEIC";
    std::wstring u = extLower;
    if (!u.empty() && u[0] == L'.') u.erase(0, 1);
    for (auto& ch : u) ch = static_cast<wchar_t>(std::towupper(ch));
    return u.empty() ? L"Image" : u;
}

bool ConvertWicFrameToPremul(
    IWICImagingFactory2* factory,
    IWICBitmapFrameDecode* frame,
    int orientation,
    int maxDimension,
    PixelBuffer& outPremul) {
    ComPtr<IWICBitmapSource> source(frame);

    // 1. Apply embedded ICC color profile -> sRGB if present
    UINT ccCount = 0;
    if (SUCCEEDED(frame->GetColorContexts(0, nullptr, &ccCount)) && ccCount > 0) {
        ComPtr<IWICColorContext> srcCC, dstCC;
        if (SUCCEEDED(factory->CreateColorContext(srcCC.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(factory->CreateColorContext(dstCC.ReleaseAndGetAddressOf()))) {
            IWICColorContext* arr[1] = { srcCC.Get() };
            UINT fetched = 0;
            if (SUCCEEDED(frame->GetColorContexts(1, arr, &fetched)) && fetched > 0) {
                WICColorContextType ccType = WICColorContextUninitialized;
                srcCC->GetType(&ccType);
                if (ccType == WICColorContextProfile && SUCCEEDED(dstCC->InitializeFromExifColorSpace(1))) {
                    ComPtr<IWICColorTransform> ct;
                    if (SUCCEEDED(factory->CreateColorTransformer(ct.ReleaseAndGetAddressOf()))) {
                        if (SUCCEEDED(ct->Initialize(source.Get(), srcCC.Get(), dstCC.Get(), GUID_WICPixelFormat32bppPBGRA))) {
                            source = ct.Get();
                        }
                    }
                }
            }
        }
    }

    // 2. Ensure 32bpp PBGRA
    WICPixelFormatGUID pf{};
    source->GetPixelFormat(&pf);
    if (pf != GUID_WICPixelFormat32bppPBGRA) {
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(factory->CreateFormatConverter(conv.ReleaseAndGetAddressOf()))) return false;
        if (FAILED(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return false;
        source = conv.Get();
    }

    // 3. Apply EXIF orientation flip/rotate
    WICBitmapTransformOptions xform = OrientationToTransform(orientation);
    if (xform != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmapFlipRotator> rot;
        if (SUCCEEDED(factory->CreateBitmapFlipRotator(rot.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(rot->Initialize(source.Get(), xform))) {
            source = rot.Get();
        }
    }

    // 4. Optional downscale for memory budget / thumbnails
    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    if (maxDimension > 0 && (static_cast<int>(w) > maxDimension || static_cast<int>(h) > maxDimension)) {
        double scale = static_cast<double>(maxDimension) / static_cast<double>(std::max(w, h));
        UINT nw = std::max(1u, static_cast<UINT>(std::lround(w * scale)));
        UINT nh = std::max(1u, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(scaler.ReleaseAndGetAddressOf())) &&
            SUCCEEDED(scaler->Initialize(source.Get(), nw, nh, WICBitmapInterpolationModeFant))) {
            source = scaler.Get();
            w = nw;
            h = nh;
        }
    }

    outPremul.Allocate(static_cast<int>(w), static_cast<int>(h), true);
    if (FAILED(source->CopyPixels(nullptr, static_cast<UINT>(outPremul.stride),
        static_cast<UINT>(outPremul.pixels.size()), outPremul.pixels.data()))) {
        outPremul.Clear();
        return false;
    }
    return true;
}

void AlphaCompositePremulOver(PixelBuffer& canvas, const PixelBuffer& frame, int offX, int offY) {
    for (int y = 0; y < frame.height; ++y) {
        int dy = offY + y;
        if (dy < 0 || dy >= canvas.height) continue;
        const uint8_t* src = frame.Row(y);
        uint8_t* dst = canvas.Row(dy);
        for (int x = 0; x < frame.width; ++x) {
            int dx = offX + x;
            if (dx < 0 || dx >= canvas.width) continue;
            const uint8_t* s = src + x * 4;
            uint8_t* d = dst + dx * 4;
            uint32_t sa = s[3];
            if (sa == 0) continue;
            if (sa == 255) {
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
            } else {
                uint32_t inv = 255 - sa;
                d[0] = static_cast<uint8_t>(std::min<uint32_t>(255, s[0] + (d[0] * inv + 127) / 255));
                d[1] = static_cast<uint8_t>(std::min<uint32_t>(255, s[1] + (d[1] * inv + 127) / 255));
                d[2] = static_cast<uint8_t>(std::min<uint32_t>(255, s[2] + (d[2] * inv + 127) / 255));
                d[3] = static_cast<uint8_t>(std::min<uint32_t>(255, sa + (d[3] * inv + 127) / 255));
            }
        }
    }
}

bool ReadWholeFileBytes(const std::wstring& path, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    auto sz = ifs.tellg();
    if (sz <= 0 || sz > 512LL * 1024 * 1024) return false;
    outBytes.resize(static_cast<size_t>(sz));
    ifs.seekg(0);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(outBytes.data()), sz));
}

bool ParseSvgLengthAttr(const std::string& hdr, const char* attrName, double& outVal) {
    size_t pos = 0;
    size_t nameLen = std::strlen(attrName);
    while ((pos = hdr.find(attrName, pos)) != std::string::npos) {
        bool leftOk = (pos == 0 || std::isspace(static_cast<unsigned char>(hdr[pos - 1])));
        size_t after = pos + nameLen;
        while (after < hdr.size() && std::isspace(static_cast<unsigned char>(hdr[after]))) ++after;
        if (leftOk && after < hdr.size() && hdr[after] == '=') {
            ++after;
            while (after < hdr.size() && std::isspace(static_cast<unsigned char>(hdr[after]))) ++after;
            if (after < hdr.size() && (hdr[after] == '"' || hdr[after] == '\'')) {
                char q = hdr[after++];
                size_t q2 = hdr.find(q, after);
                if (q2 != std::string::npos) {
                    std::string val = hdr.substr(after, q2 - after);
                    if (val.find('%') == std::string::npos) {
                        double num = std::atof(val.c_str());
                        if (num > 0.0 && num <= 16384.0) {
                            outVal = num;
                            return true;
                        }
                    }
                }
            }
        }
        pos += nameLen;
    }
    return false;
}

bool LoadSvgFromMemory(const uint8_t* data, size_t size, const std::wstring& path, DecodedImage& out) {
    if (!data || size == 0) return false;
    std::string svgStr(reinterpret_cast<const char*>(data), size);

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    if (out.meta.fileSize == 0) out.meta.fileSize = size;
    out.isSvg = true;
    out.svgUtf8 = std::move(svgStr);
    out.meta.formatName = L"SVG (Vector)";
    out.meta.width = 800;
    out.meta.height = 600;
    out.meta.frameCount = 1;

    // Case-insensitive search for <svg ...>
    std::string lowerPrefix = out.svgUtf8.substr(0, std::min<size_t>(out.svgUtf8.size(), 8192));
    for (char& c : lowerPrefix) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto svgPos = lowerPrefix.find("<svg");
    if (svgPos != std::string::npos) {
        auto endTag = out.svgUtf8.find('>', svgPos);
        if (endTag != std::string::npos) {
            std::string hdr = out.svgUtf8.substr(svgPos, endTag - svgPos);
            bool gotDims = false;
            std::string hdrLow = hdr;
            for (char& c : hdrLow) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            auto vb = hdrLow.find("viewbox");
            if (vb != std::string::npos) {
                auto q1 = hdr.find_first_of("\"'", vb);
                auto q2 = (q1 != std::string::npos) ? hdr.find(hdr[q1], q1 + 1) : std::string::npos;
                if (q1 != std::string::npos && q2 != std::string::npos) {
                    std::string vbs = hdr.substr(q1 + 1, q2 - q1 - 1);
                    for (char& c : vbs) if (c == ',') c = ' ';
                    std::istringstream iss(vbs);
                    double vx = 0, vy = 0, vw = 0, vh = 0;
                    if ((iss >> vx >> vy >> vw >> vh) && vw > 0 && vh > 0) {
                        out.meta.width = std::max(1, static_cast<int>(std::lround(vw)));
                        out.meta.height = std::max(1, static_cast<int>(std::lround(vh)));
                        gotDims = true;
                    }
                }
            }
            if (!gotDims) {
                double aw = 0.0, ah = 0.0;
                if (ParseSvgLengthAttr(hdrLow, "width", aw) && ParseSvgLengthAttr(hdrLow, "height", ah)) {
                    out.meta.width = std::max(1, static_cast<int>(std::lround(aw)));
                    out.meta.height = std::max(1, static_cast<int>(std::lround(ah)));
                }
            }
        }
    }
    return true;
}

bool LoadTgaFromMemory(const uint8_t* buf, size_t bufSize, const std::wstring& path, DecodedImage& out, int maxDimension) {
    if (!buf || bufSize < 18) return false;

    uint8_t idLen = buf[0];
    uint8_t colorMapType = buf[1];
    uint8_t imgType = buf[2];
    int width = buf[12] | (buf[13] << 8);
    int height = buf[14] | (buf[15] << 8);
    uint8_t bpp = buf[16];
    uint8_t desc = buf[17];
    if (colorMapType != 0 || width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
    if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 67108864ULL) return false; // 64MP cap
    if (imgType != 2 && imgType != 3 && imgType != 10 && imgType != 11) return false;
    if (bpp != 8 && bpp != 24 && bpp != 32) return false;

    size_t pos = 18 + idLen;
    if (pos >= bufSize) return false;

    bool topDown = (desc & 0x20) != 0;
    bool rightToLeft = (desc & 0x10) != 0;
    uint8_t alphaBits = desc & 0x0F;
    int bytesPerPx = bpp / 8;
    PixelBuffer pb;
    pb.Allocate(width, height, false);
    if (!pb.Valid()) return false;

    size_t totalPx = static_cast<size_t>(width) * height;
    std::vector<uint8_t> raw(totalPx * bytesPerPx);
    if (imgType == 2 || imgType == 3) {
        if (pos + raw.size() > bufSize) return false;
        std::memcpy(raw.data(), buf + pos, raw.size());
    } else {
        // RLE type 10 (truecolor) / 11 (grayscale)
        size_t pxWritten = 0;
        while (pxWritten < totalPx && pos < bufSize) {
            uint8_t pkt = buf[pos++];
            size_t cnt = (pkt & 0x7F) + 1;
            if (pkt & 0x80) {
                if (pos + bytesPerPx > bufSize) return false;
                for (size_t i = 0; i < cnt && pxWritten < totalPx; ++i, ++pxWritten) {
                    std::memcpy(raw.data() + pxWritten * bytesPerPx, buf + pos, bytesPerPx);
                }
                pos += bytesPerPx;
            } else {
                if (pos + cnt * bytesPerPx > bufSize) return false;
                size_t copyCnt = std::min(cnt, totalPx - pxWritten);
                std::memcpy(raw.data() + pxWritten * bytesPerPx, buf + pos, copyCnt * bytesPerPx);
                pxWritten += copyCnt;
                pos += cnt * bytesPerPx;
            }
        }
    }

    bool anyAlpha = false;
    for (int y = 0; y < height; ++y) {
        int dstY = topDown ? y : (height - 1 - y);
        uint8_t* dst = pb.Row(dstY);
        const uint8_t* src = raw.data() + static_cast<size_t>(y) * width * bytesPerPx;
        for (int x = 0; x < width; ++x) {
            int dx = rightToLeft ? (width - 1 - x) : x;
            if (bytesPerPx == 1) {
                uint8_t v = src[x];
                dst[dx * 4 + 0] = v; dst[dx * 4 + 1] = v; dst[dx * 4 + 2] = v; dst[dx * 4 + 3] = 255;
            } else if (bytesPerPx == 3) {
                dst[dx * 4 + 0] = src[x * 3 + 0];
                dst[dx * 4 + 1] = src[x * 3 + 1];
                dst[dx * 4 + 2] = src[x * 3 + 2];
                dst[dx * 4 + 3] = 255;
            } else {
                dst[dx * 4 + 0] = src[x * 4 + 0];
                dst[dx * 4 + 1] = src[x * 4 + 1];
                dst[dx * 4 + 2] = src[x * 4 + 2];
                uint8_t a = (alphaBits == 0) ? 255 : src[x * 4 + 3];
                dst[dx * 4 + 3] = a;
                if (a != 0) anyAlpha = true;
            }
        }
    }
    if (bytesPerPx == 4 && !anyAlpha) pb.EnsureOpaqueAlpha();
    else pb.ConvertToPremultiplied();

    if (maxDimension > 0 && (pb.width > maxDimension || pb.height > maxDimension)) {
        double sc = static_cast<double>(maxDimension) / static_cast<double>(std::max(pb.width, pb.height));
        int nw = std::max(1, static_cast<int>(std::lround(pb.width * sc)));
        int nh = std::max(1, static_cast<int>(std::lround(pb.height * sc)));
        PixelBuffer scaled;
        if (ImageCodec::ResizePixels(pb, nw, nh, scaled)) pb = std::move(scaled);
    }

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    if (out.meta.fileSize == 0) out.meta.fileSize = bufSize;
    out.meta.formatName = L"TGA";
    out.meta.width = pb.width;
    out.meta.height = pb.height;
    out.meta.bpp = bpp;
    out.frames.push_back({ std::move(pb), 100 });
    return true;
}

bool LoadPnmFromMemory(const uint8_t* data, size_t size, const std::wstring& path, DecodedImage& out, int maxDimension) {
    if (!data || size < 5) return false;
    size_t pos = 0;

    auto readToken = [&](bool consumeSingleNewlinePair = false) -> std::string {
        std::string tok;
        while (pos < size) {
            uint8_t c = data[pos];
            if (c == '#') {
                while (pos < size && data[pos] != '\n') ++pos;
                if (pos < size) ++pos;
                continue;
            }
            if (!std::isspace(c)) break;
            ++pos;
        }
        while (pos < size && !std::isspace(data[pos]) && data[pos] != '#') {
            tok.push_back(static_cast<char>(data[pos++]));
        }
        if (consumeSingleNewlinePair && pos < size) {
            // Binary P4/P5/P6 header terminates with a single whitespace byte (handle Windows \r\n safely)
            if (data[pos] == '\r' && pos + 1 < size && data[pos + 1] == '\n') {
                pos += 2;
            } else if (std::isspace(data[pos])) {
                ++pos;
            }
        }
        return tok;
    };

    std::string magic = readToken();
    if (magic != "P1" && magic != "P2" && magic != "P3" && magic != "P4" && magic != "P5" && magic != "P6") {
        return false;
    }
    bool isPbm = (magic == "P1" || magic == "P4");
    bool isBinary = (magic == "P4" || magic == "P5" || magic == "P6");
    int w = std::atoi(readToken().c_str());
    int h = std::atoi(readToken(isPbm && isBinary).c_str());
    int maxv = 1;
    if (!isPbm) {
        maxv = std::atoi(readToken(isBinary).c_str());
    }
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || maxv <= 0 || maxv > 65535) return false;
    if (static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > 67108864ULL) return false;

    PixelBuffer pb;
    pb.Allocate(w, h, true);
    if (!pb.Valid()) return false;

    if (magic == "P4") {
        size_t rowBytes = (static_cast<size_t>(w) + 7) / 8;
        if (pos + rowBytes * static_cast<size_t>(h) > size) return false;
        for (int y = 0; y < h; ++y) {
            const uint8_t* srcRow = data + pos + static_cast<size_t>(y) * rowBytes;
            uint8_t* dst = pb.Row(y);
            for (int x = 0; x < w; ++x) {
                bool black = ((srcRow[x >> 3] >> (7 - (x & 7))) & 1) != 0;
                uint8_t v = black ? 0 : 255;
                dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = v;
                dst[x * 4 + 3] = 255;
            }
        }
    } else if (magic == "P1") {
        for (int y = 0; y < h; ++y) {
            uint8_t* dst = pb.Row(y);
            for (int x = 0; x < w; ++x) {
                while (pos < size) {
                    if (data[pos] == '#') {
                        while (pos < size && data[pos] != '\n') ++pos;
                    } else if (data[pos] == '0' || data[pos] == '1') {
                        break;
                    }
                    if (pos < size) ++pos;
                }
                if (pos >= size) return false;
                uint8_t v = (data[pos++] == '1') ? 0 : 255;
                dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = v;
                dst[x * 4 + 3] = 255;
            }
        }
    } else if (magic == "P6" || magic == "P5") {
        int ch = (magic == "P6") ? 3 : 1;
        int bps = (maxv > 255) ? 2 : 1;
        size_t need = static_cast<size_t>(w) * static_cast<size_t>(h) * static_cast<size_t>(ch) * static_cast<size_t>(bps);
        if (pos + need > size) return false;
        const uint8_t* raw = data + pos;
        auto readSample = [&](size_t idx) -> uint8_t {
            if (bps == 1) {
                uint32_t v = raw[idx];
                return (maxv == 255) ? static_cast<uint8_t>(v) : static_cast<uint8_t>(Clamp<int>(static_cast<int>(v * 255 / maxv), 0, 255));
            }
            uint32_t v = (static_cast<uint32_t>(raw[idx * 2]) << 8) | static_cast<uint32_t>(raw[idx * 2 + 1]);
            return static_cast<uint8_t>(Clamp<int>(static_cast<int>((v * 255ULL) / static_cast<uint32_t>(maxv)), 0, 255));
        };
        for (int y = 0; y < h; ++y) {
            uint8_t* dst = pb.Row(y);
            size_t rowOff = static_cast<size_t>(y) * static_cast<size_t>(w) * static_cast<size_t>(ch);
            for (int x = 0; x < w; ++x) {
                if (ch == 3) {
                    dst[x * 4 + 2] = readSample(rowOff + static_cast<size_t>(x) * 3 + 0);
                    dst[x * 4 + 1] = readSample(rowOff + static_cast<size_t>(x) * 3 + 1);
                    dst[x * 4 + 0] = readSample(rowOff + static_cast<size_t>(x) * 3 + 2);
                } else {
                    uint8_t v = readSample(rowOff + static_cast<size_t>(x));
                    dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = v;
                }
                dst[x * 4 + 3] = 255;
            }
        }
    } else {
        int ch = (magic == "P3") ? 3 : 1;
        for (int y = 0; y < h; ++y) {
            uint8_t* dst = pb.Row(y);
            for (int x = 0; x < w; ++x) {
                if (ch == 3) {
                    std::string tr = readToken(), tg = readToken(), tb = readToken();
                    if (tr.empty() || tg.empty() || tb.empty()) return false;
                    int r = std::atoi(tr.c_str()) * 255 / maxv;
                    int g = std::atoi(tg.c_str()) * 255 / maxv;
                    int b = std::atoi(tb.c_str()) * 255 / maxv;
                    dst[x * 4 + 0] = static_cast<uint8_t>(Clamp(b, 0, 255));
                    dst[x * 4 + 1] = static_cast<uint8_t>(Clamp(g, 0, 255));
                    dst[x * 4 + 2] = static_cast<uint8_t>(Clamp(r, 0, 255));
                } else {
                    std::string tv = readToken();
                    if (tv.empty()) return false;
                    int v = std::atoi(tv.c_str()) * 255 / maxv;
                    uint8_t u = static_cast<uint8_t>(Clamp(v, 0, 255));
                    dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = u;
                }
                dst[x * 4 + 3] = 255;
            }
        }
    }

    if (maxDimension > 0 && (pb.width > maxDimension || pb.height > maxDimension)) {
        double sc = static_cast<double>(maxDimension) / static_cast<double>(std::max(pb.width, pb.height));
        int nw = std::max(1, static_cast<int>(std::lround(pb.width * sc)));
        int nh = std::max(1, static_cast<int>(std::lround(pb.height * sc)));
        PixelBuffer scaled;
        if (ImageCodec::ResizePixels(pb, nw, nh, scaled)) pb = std::move(scaled);
    }

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    if (out.meta.fileSize == 0) out.meta.fileSize = size;
    out.meta.formatName = isPbm ? L"PBM" : ((magic == "P6" || magic == "P3") ? L"PPM" : L"PGM");
    out.meta.width = pb.width;
    out.meta.height = pb.height;
    out.frames.push_back({ std::move(pb), 100 });
    return true;
}

bool DecodeWicDecoder(
    IWICImagingFactory2* factory,
    IWICBitmapDecoder* decoder,
    const std::wstring& path,
    const std::wstring& ext,
    size_t fallbackFileSize,
    DecodedImage& out,
    int maxDimension,
    bool loadAllFrames) {
    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) return false;

    GUID containerGuid{};
    decoder->GetContainerFormat(&containerGuid);

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    if (out.meta.fileSize == 0 && fallbackFileSize > 0) out.meta.fileSize = fallbackFileSize;
    out.meta.formatName = FormatNameFromGuid(containerGuid, ext);
    out.meta.frameCount = static_cast<int>(frameCount);

    ComPtr<IWICBitmapFrameDecode> firstFrame;
    if (FAILED(decoder->GetFrame(0, firstFrame.ReleaseAndGetAddressOf())) || !firstFrame) return false;

    firstFrame->GetResolution(&out.meta.dpiX, &out.meta.dpiY);
    ReadExifMetadata(firstFrame.Get(), out.meta);

    bool isGif = (containerGuid == GUID_ContainerFormatGif);
    bool isWebp = (containerGuid == GUID_ContainerFormatWebp);
    constexpr uint64_t kMaxAnimBytes = 128ULL * 1024 * 1024;

    if (isGif && frameCount > 1 && loadAllFrames) {
        int canvasW = 0, canvasH = 0;
        ComPtr<IWICMetadataQueryReader> decMeta;
        if (SUCCEEDED(decoder->GetMetadataQueryReader(decMeta.ReleaseAndGetAddressOf())) && decMeta) {
            PROPVARIANT pv{};
            if (QueryMetaProp(decMeta.Get(), L"/logscrdesc/Width", nullptr, pv)) {
                if (pv.vt == VT_UI2) canvasW = pv.uiVal;
                PropVariantClear(&pv);
            }
            if (QueryMetaProp(decMeta.Get(), L"/logscrdesc/Height", nullptr, pv)) {
                if (pv.vt == VT_UI2) canvasH = pv.uiVal;
                PropVariantClear(&pv);
            }
        }
        UINT fw0 = 0, fh0 = 0;
        firstFrame->GetSize(&fw0, &fh0);
        if (canvasW <= 0) canvasW = static_cast<int>(fw0);
        if (canvasH <= 0) canvasH = static_cast<int>(fh0);
        if (canvasW <= 0 || canvasH <= 0) return false;

        int outW = canvasW, outH = canvasH;
        bool needScale = (maxDimension > 0 && (canvasW > maxDimension || canvasH > maxDimension));
        if (needScale) {
            double sc = static_cast<double>(maxDimension) / static_cast<double>(std::max(canvasW, canvasH));
            outW = std::max(1, static_cast<int>(std::lround(canvasW * sc)));
            outH = std::max(1, static_cast<int>(std::lround(canvasH * sc)));
        }

        uint64_t frameBytes = static_cast<uint64_t>(outW) * static_cast<uint64_t>(outH) * 4ULL;
        UINT maxFrames = frameCount;
        if (frameBytes > 0 && frameBytes * maxFrames > kMaxAnimBytes) {
            maxFrames = std::max(1u, static_cast<UINT>(kMaxAnimBytes / frameBytes));
        }

        PixelBuffer canvas;
        canvas.Allocate(canvasW, canvasH, true);
        if (!canvas.Valid()) return false;
        PixelBuffer savedPrev;

        for (UINT i = 0; i < maxFrames; ++i) {
            ComPtr<IWICBitmapFrameDecode> fr;
            if (FAILED(decoder->GetFrame(i, fr.ReleaseAndGetAddressOf()))) break;

            int left = 0, top = 0, delayCs = 10, disposal = 0;
            ComPtr<IWICMetadataQueryReader> fm;
            if (SUCCEEDED(fr->GetMetadataQueryReader(fm.ReleaseAndGetAddressOf())) && fm) {
                PROPVARIANT pv{};
                if (QueryMetaProp(fm.Get(), L"/imgdesc/Left", nullptr, pv)) { if (pv.vt == VT_UI2) left = pv.uiVal; PropVariantClear(&pv); }
                if (QueryMetaProp(fm.Get(), L"/imgdesc/Top", nullptr, pv)) { if (pv.vt == VT_UI2) top = pv.uiVal; PropVariantClear(&pv); }
                if (QueryMetaProp(fm.Get(), L"/grctlext/Delay", nullptr, pv)) { if (pv.vt == VT_UI2) delayCs = pv.uiVal; PropVariantClear(&pv); }
                if (QueryMetaProp(fm.Get(), L"/grctlext/Disposal", nullptr, pv)) { if (pv.vt == VT_UI1) disposal = pv.bVal; PropVariantClear(&pv); }
            }

            PixelBuffer sub;
            if (!ConvertWicFrameToPremul(factory, fr.Get(), 1, 0, sub)) continue;

            if (disposal == 3) savedPrev = canvas;
            AlphaCompositePremulOver(canvas, sub, left, top);

            uint32_t delayMs = (delayCs <= 1) ? 100u : static_cast<uint32_t>(delayCs) * 10u;
            if (needScale) {
                PixelBuffer scaled;
                if (ImageCodec::ResizePixels(canvas, outW, outH, scaled)) {
                    out.frames.push_back({ std::move(scaled), delayMs });
                } else {
                    out.frames.push_back({ canvas, delayMs });
                }
            } else {
                out.frames.push_back({ canvas, delayMs });
            }

            if (disposal == 2) {
                for (int y = 0; y < sub.height; ++y) {
                    int dy = top + y;
                    if (dy < 0 || dy >= canvas.height) continue;
                    int x0 = std::max(0, left);
                    int x1 = std::min(canvas.width, left + sub.width);
                    if (x1 > x0) std::memset(canvas.Row(dy) + x0 * 4, 0, static_cast<size_t>(x1 - x0) * 4);
                }
            } else if (disposal == 3 && savedPrev.Valid()) {
                canvas = savedPrev;
            }
        }
        out.isAnimated = out.frames.size() > 1;
        out.meta.width = out.frames.empty() ? outW : out.frames[0].pixels.width;
        out.meta.height = out.frames.empty() ? outH : out.frames[0].pixels.height;
        out.meta.frameCount = static_cast<int>(out.frames.size());
        return !out.frames.empty();
    }

    // Standard single-frame, multi-page TIFF/ICO, or animated WebP (with RAM budget cap)
    UINT toLoad = loadAllFrames ? std::min<UINT>(frameCount, 120u) : 1u;
    uint64_t accumBytes = 0;
    for (UINT i = 0; i < toLoad; ++i) {
        ComPtr<IWICBitmapFrameDecode> fr;
        if (i == 0) fr = firstFrame;
        else if (FAILED(decoder->GetFrame(i, fr.ReleaseAndGetAddressOf()))) break;

        PixelBuffer pb;
        if (!ConvertWicFrameToPremul(factory, fr.Get(), i == 0 ? out.meta.orientation : 1, maxDimension, pb)) {
            if (i == 0) return false;
            break;
        }
        accumBytes += pb.pixels.size();
        uint32_t delayMs = 100;
        if (isWebp && frameCount > 1) {
            ComPtr<IWICMetadataQueryReader> fm;
            if (SUCCEEDED(fr->GetMetadataQueryReader(fm.ReleaseAndGetAddressOf())) && fm) {
                PROPVARIANT pv{};
                if (QueryMetaProp(fm.Get(), L"/anmf/FrameDuration", nullptr, pv)) {
                    if (pv.vt == VT_UI4 && pv.ulVal > 0) delayMs = pv.ulVal;
                    PropVariantClear(&pv);
                }
            }
        }
        out.frames.push_back({ std::move(pb), delayMs });
        if (i > 0 && accumBytes >= kMaxAnimBytes) break;
    }

    if (out.frames.empty()) return false;
    out.meta.width = out.frames[0].pixels.width;
    out.meta.height = out.frames[0].pixels.height;
    out.meta.frameCount = static_cast<int>(out.frames.size());
    out.isAnimated = (isGif || isWebp) && out.frames.size() > 1;
    out.isMultiPage = !out.isAnimated && out.frames.size() > 1;
    return true;
}

} // namespace

std::wstring ImageCodec::GetExtensionLower(std::wstring_view path) {
    auto dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return {};
    std::wstring ext(path.substr(dot));
    for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext;
}

bool ImageCodec::IsWebpEncodeSupported() {
    static const bool s_supported = []() {
        ScopedComInit com;
        auto factory = CreateWicFactory();
        if (!factory) return false;
        ComPtr<IWICBitmapEncoder> enc;
        return SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatWebp, nullptr, enc.ReleaseAndGetAddressOf())) && enc != nullptr;
    }();
    return s_supported;
}

bool ImageCodec::IsSupportedExtension(std::wstring_view extLower) {
    static const std::unordered_set<std::wstring_view> kExts = {
        L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".bmp", L".dib",
        L".gif", L".tif", L".tiff", L".ico", L".webp", L".heic", L".heif",
        L".avif", L".jxl", L".dds", L".wdp", L".hdp", L".jxr", L".svg",
        L".tga", L".ppm", L".pgm", L".pbm",
        // Common camera RAW formats supported by Windows Raw Image Extension
        L".dng", L".cr2", L".cr3", L".crw", L".nef", L".nrw", L".arw",
        L".raf", L".orf", L".rw2", L".pef", L".srw", L".raw", L".sr2"
    };
    return kExts.count(extLower) > 0;
}

bool ImageCodec::LoadImageFromMemory(
    const uint8_t* data,
    size_t size,
    const std::wstring& virtualPath,
    DecodedImage& out,
    int maxDimension,
    bool loadAllFrames) {
    if (!data || size == 0) return false;
    auto ext = GetExtensionLower(virtualPath);
    if (ext == L".svg") return LoadSvgFromMemory(data, size, virtualPath, out);
    if (ext == L".tga") return LoadTgaFromMemory(data, size, virtualPath, out, maxDimension);
    if (ext == L".ppm" || ext == L".pgm" || ext == L".pbm") return LoadPnmFromMemory(data, size, virtualPath, out, maxDimension);

    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.ReleaseAndGetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !decoder) return false;

    return DecodeWicDecoder(factory.Get(), decoder.Get(), virtualPath, ext, size, out, maxDimension, loadAllFrames);
}

bool ImageCodec::LoadImageFile(const std::wstring& path, DecodedImage& out, int maxDimension, bool loadAllFrames) {
    auto ext = GetExtensionLower(path);
    if (ext == L".svg" || ext == L".tga" || ext == L".ppm" || ext == L".pgm" || ext == L".pbm") {
        std::vector<uint8_t> bytes;
        if (!ReadWholeFileBytes(path, bytes)) return false;
        return LoadImageFromMemory(bytes.data(), bytes.size(), path, out, maxDimension, loadAllFrames);
    }

    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !decoder) return false;

    return DecodeWicDecoder(factory.Get(), decoder.Get(), path, ext, 0, out, maxDimension, loadAllFrames);
}

bool ImageCodec::LoadThumbnail(const std::wstring& path, int maxSide, PixelBuffer& outPremul) {
    auto ext = GetExtensionLower(path);
    if (ext == L".svg") return false; // SVG thumbnails are rasterized natively on UI D2DContext
    if (ext == L".tga" || ext == L".ppm" || ext == L".pgm" || ext == L".pbm") {
        DecodedImage tmp;
        if (!LoadImageFile(path, tmp, maxSide, false) || tmp.frames.empty()) return false;
        outPremul = std::move(tmp.frames[0].pixels);
        return outPremul.Valid();
    }

    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnDemand, decoder.ReleaseAndGetAddressOf())))
        return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.ReleaseAndGetAddressOf()))) return false;

    ImageMetadata meta;
    ReadExifMetadata(frame.Get(), meta);
    return ConvertWicFrameToPremul(factory.Get(), frame.Get(), meta.orientation, maxSide, outPremul);
}

bool ImageCodec::DecodeFromMemory(const uint8_t* data, size_t size, PixelBuffer& outPremul) {
    if (!data || size == 0) return false;
    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.ReleaseAndGetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
        decoder.ReleaseAndGetAddressOf())))
        return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.ReleaseAndGetAddressOf()))) return false;

    return ConvertWicFrameToPremul(factory.Get(), frame.Get(), 1, 0, outPremul);
}

bool ImageCodec::SaveImageFile(const PixelBuffer& pb, const std::wstring& path, ImageSaveFormat fmt, int jpegQuality) {
    if (!pb.Valid() || path.empty()) return false;
    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    if (fmt == ImageSaveFormat::Auto) {
        auto ext = GetExtensionLower(path);
        if (ext == L".jpg" || ext == L".jpeg") fmt = ImageSaveFormat::Jpeg;
        else if (ext == L".bmp") fmt = ImageSaveFormat::Bmp;
        else if (ext == L".tif" || ext == L".tiff") fmt = ImageSaveFormat::Tiff;
        else if (ext == L".webp") fmt = ImageSaveFormat::Webp;
        else fmt = ImageSaveFormat::Png;
    }

    GUID container = GUID_ContainerFormatPng;
    switch (fmt) {
    case ImageSaveFormat::Jpeg: container = GUID_ContainerFormatJpeg; break;
    case ImageSaveFormat::Bmp:  container = GUID_ContainerFormatBmp; break;
    case ImageSaveFormat::Tiff: container = GUID_ContainerFormatTiff; break;
    case ImageSaveFormat::Webp: container = GUID_ContainerFormatWebp; break;
    default: container = GUID_ContainerFormatPng; break;
    }

    // Atomic write via same-directory temp file so existing files are never corrupted on error
    std::wstring tmpPath = path + L".litetmp_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    bool committed = false;
    {
        ComPtr<IWICBitmapEncoder> encoder;
        HRESULT hr = factory->CreateEncoder(container, nullptr, encoder.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !encoder) return false;

        ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(stream.ReleaseAndGetAddressOf()))) return false;
        if (FAILED(stream->InitializeFromFilename(tmpPath.c_str(), GENERIC_WRITE))) return false;
        if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
            stream.Reset();
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        if (FAILED(encoder->CreateNewFrame(frame.ReleaseAndGetAddressOf(), props.ReleaseAndGetAddressOf()))) {
            encoder.Reset(); stream.Reset(); DeleteFileW(tmpPath.c_str());
            return false;
        }

        if (fmt == ImageSaveFormat::Jpeg && props) {
            PROPBAG2 opt{};
            opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT var{};
            VariantInit(&var);
            var.vt = VT_R4;
            var.fltVal = Clamp(jpegQuality, 10, 100) / 100.0f;
            props->Write(1, &opt, &var);
        }

        if (FAILED(frame->Initialize(props.Get())) ||
            FAILED(frame->SetSize(static_cast<UINT>(pb.width), static_cast<UINT>(pb.height)))) {
            frame.Reset(); encoder.Reset(); stream.Reset(); DeleteFileW(tmpPath.c_str());
            return false;
        }

        PixelBuffer straight = pb.premultiplied ? pb.ToStraightAlphaCopy() : pb;

        if (fmt == ImageSaveFormat::Jpeg || fmt == ImageSaveFormat::Bmp) {
            // Convert to 24bpp BGR on white/opaque background
            WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
            frame->SetPixelFormat(&pf);
            int bgrStride = ((straight.width * 3 + 3) & ~3);
            std::vector<uint8_t> bgr(static_cast<size_t>(bgrStride) * straight.height, 255);
            for (int y = 0; y < straight.height; ++y) {
                const uint8_t* src = straight.Row(y);
                uint8_t* dst = bgr.data() + static_cast<size_t>(y) * bgrStride;
                for (int x = 0; x < straight.width; ++x) {
                    uint32_t a = src[x * 4 + 3];
                    if (a == 255) {
                        dst[x * 3 + 0] = src[x * 4 + 0];
                        dst[x * 3 + 1] = src[x * 4 + 1];
                        dst[x * 3 + 2] = src[x * 4 + 2];
                    } else {
                        uint32_t inv = 255 - a;
                        dst[x * 3 + 0] = static_cast<uint8_t>((src[x * 4 + 0] * a + 255 * inv) / 255);
                        dst[x * 3 + 1] = static_cast<uint8_t>((src[x * 4 + 1] * a + 255 * inv) / 255);
                        dst[x * 3 + 2] = static_cast<uint8_t>((src[x * 4 + 2] * a + 255 * inv) / 255);
                    }
                }
            }
            if (FAILED(frame->WritePixels(static_cast<UINT>(straight.height), static_cast<UINT>(bgrStride),
                static_cast<UINT>(bgr.size()), bgr.data()))) {
                frame.Reset(); encoder.Reset(); stream.Reset(); DeleteFileW(tmpPath.c_str());
                return false;
            }
        } else {
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&pf);
            if (FAILED(frame->WritePixels(static_cast<UINT>(straight.height), static_cast<UINT>(straight.stride),
                static_cast<UINT>(straight.pixels.size()), straight.pixels.data()))) {
                frame.Reset(); encoder.Reset(); stream.Reset(); DeleteFileW(tmpPath.c_str());
                return false;
            }
        }

        committed = SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        props.Reset();
        frame.Reset();
        encoder.Reset();
        stream.Reset();
    }

    if (!committed) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool ImageCodec::EncodePngToMemory(const PixelBuffer& pb, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (!pb.Valid()) return false;
    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, memStream.ReleaseAndGetAddressOf()))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.ReleaseAndGetAddressOf()))) return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(frame.ReleaseAndGetAddressOf(), nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(static_cast<UINT>(pb.width), static_cast<UINT>(pb.height)))) return false;

    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&pf);

    PixelBuffer straight = pb.premultiplied ? pb.ToStraightAlphaCopy() : pb;
    if (FAILED(frame->WritePixels(static_cast<UINT>(straight.height), static_cast<UINT>(straight.stride),
        static_cast<UINT>(straight.pixels.size()), straight.pixels.data())))
        return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    STATSTG stat{};
    if (FAILED(memStream->Stat(&stat, STATFLAG_NONAME))) return false;
    size_t len = static_cast<size_t>(stat.cbSize.QuadPart);
    HGLOBAL hGlobal = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hGlobal)) || !hGlobal) return false;
    void* ptr = GlobalLock(hGlobal);
    if (!ptr) return false;
    outBytes.resize(len);
    std::memcpy(outBytes.data(), ptr, len);
    GlobalUnlock(hGlobal);
    return true;
}

ImageHistogram ImageCodec::ComputeHistogram(const PixelBuffer& pb) {
    ImageHistogram hist{};
    if (!pb.Valid()) return hist;
    int step = 1;
    int64_t totalPx = static_cast<int64_t>(pb.width) * pb.height;
    if (totalPx > 1000000) step = 2;
    if (totalPx > 4000000) step = 4;

    for (int y = 0; y < pb.height; y += step) {
        const uint8_t* row = pb.Row(y);
        for (int x = 0; x < pb.width; x += step) {
            const uint8_t* p = row + x * 4;
            uint8_t b = p[0], g = p[1], r = p[2], a = p[3];
            if (a == 0) continue;
            if (pb.premultiplied && a < 255) {
                r = static_cast<uint8_t>(std::min<uint32_t>(255, r * 255 / a));
                g = static_cast<uint8_t>(std::min<uint32_t>(255, g * 255 / a));
                b = static_cast<uint8_t>(std::min<uint32_t>(255, b * 255 / a));
            }
            uint8_t l = static_cast<uint8_t>((r * 77 + g * 150 + b * 29) >> 8);
            hist.r[r]++;
            hist.g[g]++;
            hist.b[b]++;
            hist.luma[l]++;
        }
    }
    for (int i = 0; i < 256; ++i) {
        hist.maxChannel = std::max({ hist.maxChannel, hist.r[i], hist.g[i], hist.b[i] });
        hist.maxLuma = std::max(hist.maxLuma, hist.luma[i]);
    }
    hist.valid = true;
    return hist;
}

bool ImageCodec::ResizePixels(const PixelBuffer& src, int newW, int newH, PixelBuffer& dst) {
    if (!src.Valid() || newW <= 0 || newH <= 0) return false;
    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    WICPixelFormatGUID pf = src.premultiplied ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat32bppBGRA;
    ComPtr<IWICBitmap> bmp;
    if (FAILED(factory->CreateBitmapFromMemory(
        static_cast<UINT>(src.width), static_cast<UINT>(src.height), pf,
        static_cast<UINT>(src.stride), static_cast<UINT>(src.pixels.size()),
        const_cast<BYTE*>(src.pixels.data()), bmp.ReleaseAndGetAddressOf())))
        return false;

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(factory->CreateBitmapScaler(scaler.ReleaseAndGetAddressOf()))) return false;
    if (FAILED(scaler->Initialize(bmp.Get(), static_cast<UINT>(newW), static_cast<UINT>(newH), WICBitmapInterpolationModeHighQualityCubic)))
        return false;

    dst.Allocate(newW, newH, src.premultiplied);
    return SUCCEEDED(scaler->CopyPixels(nullptr, static_cast<UINT>(dst.stride),
        static_cast<UINT>(dst.pixels.size()), dst.pixels.data()));
}

} // namespace lite
