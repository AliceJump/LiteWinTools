#include "core/ImageCodec.h"
#include <wincodec.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <fstream>
#include <sstream>
#include <cwctype>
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

bool LoadSvgFile(const std::wstring& path, DecodedImage& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::string data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (data.empty()) return false;

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    out.isSvg = true;
    out.svgUtf8 = std::move(data);
    out.meta.formatName = L"SVG (Vector)";
    out.meta.width = 800;
    out.meta.height = 600;
    out.meta.frameCount = 1;

    // Best-effort parse viewBox or width/height attributes from <svg ...>
    auto svgPos = out.svgUtf8.find("<svg");
    if (svgPos != std::string::npos) {
        auto endTag = out.svgUtf8.find('>', svgPos);
        if (endTag != std::string::npos) {
            std::string hdr = out.svgUtf8.substr(svgPos, endTag - svgPos);
            auto vb = hdr.find("viewBox");
            if (vb != std::string::npos) {
                auto q1 = hdr.find_first_of("\"'", vb);
                auto q2 = (q1 != std::string::npos) ? hdr.find(hdr[q1], q1 + 1) : std::string::npos;
                if (q1 != std::string::npos && q2 != std::string::npos) {
                    std::string vbs = hdr.substr(q1 + 1, q2 - q1 - 1);
                    for (char& c : vbs) if (c == ',') c = ' ';
                    std::istringstream iss(vbs);
                    double vx = 0, vy = 0, vw = 0, vh = 0;
                    if ((iss >> vx >> vy >> vw >> vh) && vw > 0 && vh > 0) {
                        out.meta.width = static_cast<int>(std::lround(vw));
                        out.meta.height = static_cast<int>(std::lround(vh));
                    }
                }
            }
        }
    }
    return true;
}

bool LoadTgaFile(const std::wstring& path, DecodedImage& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (buf.size() < 18) return false;

    uint8_t idLen = buf[0];
    uint8_t colorMapType = buf[1];
    uint8_t imgType = buf[2];
    int width = buf[12] | (buf[13] << 8);
    int height = buf[14] | (buf[15] << 8);
    uint8_t bpp = buf[16];
    uint8_t desc = buf[17];
    if (colorMapType != 0 || width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
    if (imgType != 2 && imgType != 3 && imgType != 10) return false;
    if (bpp != 8 && bpp != 24 && bpp != 32) return false;

    size_t pos = 18 + idLen;
    if (pos >= buf.size()) return false;

    bool topDown = (desc & 0x20) != 0;
    int bytesPerPx = bpp / 8;
    PixelBuffer pb;
    pb.Allocate(width, height, false);

    size_t totalPx = static_cast<size_t>(width) * height;
    std::vector<uint8_t> raw(totalPx * bytesPerPx);
    if (imgType == 2 || imgType == 3) {
        if (pos + raw.size() > buf.size()) return false;
        std::memcpy(raw.data(), buf.data() + pos, raw.size());
    } else {
        // RLE type 10
        size_t pxWritten = 0;
        while (pxWritten < totalPx && pos < buf.size()) {
            uint8_t pkt = buf[pos++];
            size_t cnt = (pkt & 0x7F) + 1;
            if (pkt & 0x80) {
                if (pos + bytesPerPx > buf.size()) return false;
                for (size_t i = 0; i < cnt && pxWritten < totalPx; ++i, ++pxWritten) {
                    std::memcpy(raw.data() + pxWritten * bytesPerPx, buf.data() + pos, bytesPerPx);
                }
                pos += bytesPerPx;
            } else {
                if (pos + cnt * bytesPerPx > buf.size()) return false;
                size_t copyCnt = std::min(cnt, totalPx - pxWritten);
                std::memcpy(raw.data() + pxWritten * bytesPerPx, buf.data() + pos, copyCnt * bytesPerPx);
                pxWritten += copyCnt;
                pos += cnt * bytesPerPx;
            }
        }
    }

    for (int y = 0; y < height; ++y) {
        int dstY = topDown ? y : (height - 1 - y);
        uint8_t* dst = pb.Row(dstY);
        const uint8_t* src = raw.data() + static_cast<size_t>(y) * width * bytesPerPx;
        for (int x = 0; x < width; ++x) {
            if (bytesPerPx == 1) {
                uint8_t v = src[x];
                dst[x * 4 + 0] = v; dst[x * 4 + 1] = v; dst[x * 4 + 2] = v; dst[x * 4 + 3] = 255;
            } else if (bytesPerPx == 3) {
                dst[x * 4 + 0] = src[x * 3 + 0];
                dst[x * 4 + 1] = src[x * 3 + 1];
                dst[x * 4 + 2] = src[x * 3 + 2];
                dst[x * 4 + 3] = 255;
            } else {
                dst[x * 4 + 0] = src[x * 4 + 0];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 2];
                dst[x * 4 + 3] = src[x * 4 + 3];
            }
        }
    }
    pb.ConvertToPremultiplied();

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    out.meta.formatName = L"TGA";
    out.meta.width = width;
    out.meta.height = height;
    out.meta.bpp = bpp;
    out.frames.push_back({ std::move(pb), 100 });
    return true;
}

bool LoadPnmFile(const std::wstring& path, DecodedImage& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    auto readToken = [&]() -> std::string {
        std::string tok;
        char c = 0;
        while (ifs.get(c)) {
            if (c == '#') {
                std::string dummy;
                std::getline(ifs, dummy);
                continue;
            }
            if (!std::isspace(static_cast<unsigned char>(c))) {
                tok.push_back(c);
                while (ifs.get(c) && !std::isspace(static_cast<unsigned char>(c))) {
                    tok.push_back(c);
                }
                break;
            }
        }
        return tok;
    };
    std::string magic = readToken();
    if (magic != "P5" && magic != "P6" && magic != "P2" && magic != "P3") return false;
    int w = std::atoi(readToken().c_str());
    int h = std::atoi(readToken().c_str());
    int maxv = std::atoi(readToken().c_str());
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || maxv <= 0 || maxv > 65535) return false;

    PixelBuffer pb;
    pb.Allocate(w, h, true);
    if (magic == "P6" || magic == "P5") {
        int ch = (magic == "P6") ? 3 : 1;
        std::vector<uint8_t> raw(static_cast<size_t>(w) * h * ch);
        ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        if (ifs.gcount() < static_cast<std::streamsize>(raw.size())) return false;
        for (int y = 0; y < h; ++y) {
            uint8_t* dst = pb.Row(y);
            const uint8_t* src = raw.data() + static_cast<size_t>(y) * w * ch;
            for (int x = 0; x < w; ++x) {
                if (ch == 3) {
                    dst[x * 4 + 0] = src[x * 3 + 2];
                    dst[x * 4 + 1] = src[x * 3 + 1];
                    dst[x * 4 + 2] = src[x * 3 + 0];
                } else {
                    dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = src[x];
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
                    int r = std::atoi(readToken().c_str()) * 255 / maxv;
                    int g = std::atoi(readToken().c_str()) * 255 / maxv;
                    int b = std::atoi(readToken().c_str()) * 255 / maxv;
                    dst[x * 4 + 0] = static_cast<uint8_t>(Clamp(b, 0, 255));
                    dst[x * 4 + 1] = static_cast<uint8_t>(Clamp(g, 0, 255));
                    dst[x * 4 + 2] = static_cast<uint8_t>(Clamp(r, 0, 255));
                } else {
                    int v = std::atoi(readToken().c_str()) * 255 / maxv;
                    uint8_t u = static_cast<uint8_t>(Clamp(v, 0, 255));
                    dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = u;
                }
                dst[x * 4 + 3] = 255;
            }
        }
    }

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    out.meta.formatName = (magic == "P6" || magic == "P3") ? L"PPM" : L"PGM";
    out.meta.width = w;
    out.meta.height = h;
    out.frames.push_back({ std::move(pb), 100 });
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

bool ImageCodec::IsSupportedExtension(std::wstring_view extLower) {
    static const std::unordered_set<std::wstring_view> kExts = {
        L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".bmp", L".dib",
        L".gif", L".tif", L".tiff", L".ico", L".webp", L".heic", L".heif",
        L".avif", L".jxl", L".dds", L".wdp", L".hdp", L".jxr", L".svg",
        L".tga", L".ppm", L".pgm",
        // Common camera RAW formats supported by Windows Raw Image Extension
        L".dng", L".cr2", L".cr3", L".crw", L".nef", L".nrw", L".arw",
        L".raf", L".orf", L".rw2", L".pef", L".srw", L".raw", L".sr2"
    };
    return kExts.count(extLower) > 0;
}

bool ImageCodec::LoadImageFile(const std::wstring& path, DecodedImage& out, int maxDimension, bool loadAllFrames) {
    auto ext = GetExtensionLower(path);
    if (ext == L".svg") return LoadSvgFile(path, out);
    if (ext == L".tga") return LoadTgaFile(path, out);
    if (ext == L".ppm" || ext == L".pgm") return LoadPnmFile(path, out);

    ScopedComInit com;
    auto factory = CreateWicFactory();
    if (!factory) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.ReleaseAndGetAddressOf());
    if (FAILED(hr) || !decoder) return false;

    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) return false;

    GUID containerGuid{};
    decoder->GetContainerFormat(&containerGuid);

    out = DecodedImage{};
    FillBasicFileMeta(path, out.meta);
    out.meta.formatName = FormatNameFromGuid(containerGuid, ext);
    out.meta.frameCount = static_cast<int>(frameCount);

    ComPtr<IWICBitmapFrameDecode> firstFrame;
    if (FAILED(decoder->GetFrame(0, firstFrame.ReleaseAndGetAddressOf())) || !firstFrame) return false;

    firstFrame->GetResolution(&out.meta.dpiX, &out.meta.dpiY);
    ReadExifMetadata(firstFrame.Get(), out.meta);

    bool isGif = (containerGuid == GUID_ContainerFormatGif);
    bool isWebp = (containerGuid == GUID_ContainerFormatWebp);

    if (isGif && frameCount > 1 && loadAllFrames) {
        // Proper GIF logical canvas compositing with disposal modes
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

        // Cap decoded frames to keep RAM bounded on huge GIFs
        const uint64_t kMaxAnimBytes = 128ULL * 1024 * 1024;
        uint64_t frameBytes = static_cast<uint64_t>(canvasW) * canvasH * 4;
        UINT maxFrames = frameCount;
        if (frameBytes > 0 && frameBytes * maxFrames > kMaxAnimBytes) {
            maxFrames = std::max(1u, static_cast<UINT>(kMaxAnimBytes / frameBytes));
        }

        PixelBuffer canvas;
        canvas.Allocate(canvasW, canvasH, true);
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
            if (!ConvertWicFrameToPremul(factory.Get(), fr.Get(), 1, 0, sub)) continue;

            if (disposal == 3) savedPrev = canvas;
            AlphaCompositePremulOver(canvas, sub, left, top);

            uint32_t delayMs = (delayCs <= 1) ? 100u : static_cast<uint32_t>(delayCs) * 10u;
            out.frames.push_back({ canvas, delayMs });

            if (disposal == 2) {
                // Clear frame rect to transparent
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
        out.meta.width = canvasW;
        out.meta.height = canvasH;
        out.meta.frameCount = static_cast<int>(out.frames.size());
        return !out.frames.empty();
    }

    // Standard single-frame, multi-page TIFF/ICO, or animated WebP
    UINT toLoad = loadAllFrames ? std::min<UINT>(frameCount, 120u) : 1u;
    for (UINT i = 0; i < toLoad; ++i) {
        ComPtr<IWICBitmapFrameDecode> fr;
        if (i == 0) fr = firstFrame;
        else if (FAILED(decoder->GetFrame(i, fr.ReleaseAndGetAddressOf()))) break;

        PixelBuffer pb;
        if (!ConvertWicFrameToPremul(factory.Get(), fr.Get(), i == 0 ? out.meta.orientation : 1, maxDimension, pb)) {
            if (i == 0) return false;
            break;
        }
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
    }

    if (out.frames.empty()) return false;
    out.meta.width = out.frames[0].pixels.width;
    out.meta.height = out.frames[0].pixels.height;
    out.isAnimated = (isGif || isWebp) && out.frames.size() > 1;
    out.isMultiPage = !out.isAnimated && out.frames.size() > 1;
    return true;
}

bool ImageCodec::LoadThumbnail(const std::wstring& path, int maxSide, PixelBuffer& outPremul) {
    auto ext = GetExtensionLower(path);
    if (ext == L".svg" || ext == L".tga" || ext == L".ppm" || ext == L".pgm") {
        DecodedImage tmp;
        if (!LoadImageFile(path, tmp, maxSide, false)) return false;
        if (tmp.isSvg) return false;
        return ResizePixels(tmp.frames[0].pixels,
            std::max(1, tmp.meta.width > tmp.meta.height ? maxSide : tmp.meta.width * maxSide / std::max(1, tmp.meta.height)),
            std::max(1, tmp.meta.height >= tmp.meta.width ? maxSide : tmp.meta.height * maxSide / std::max(1, tmp.meta.width)),
            outPremul);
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

    ComPtr<IWICBitmapEncoder> encoder;
    HRESULT hr = factory->CreateEncoder(container, nullptr, encoder.ReleaseAndGetAddressOf());
    if (FAILED(hr) && fmt == ImageSaveFormat::Webp) {
        // Fallback to PNG if WebP encoder is unavailable
        fmt = ImageSaveFormat::Png;
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.ReleaseAndGetAddressOf());
    }
    if (FAILED(hr) || !encoder) return false;

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.ReleaseAndGetAddressOf()))) return false;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(frame.ReleaseAndGetAddressOf(), props.ReleaseAndGetAddressOf()))) return false;

    if (fmt == ImageSaveFormat::Jpeg && props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var{};
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = Clamp(jpegQuality, 10, 100) / 100.0f;
        props->Write(1, &opt, &var);
    }

    if (FAILED(frame->Initialize(props.Get()))) return false;
    if (FAILED(frame->SetSize(static_cast<UINT>(pb.width), static_cast<UINT>(pb.height)))) return false;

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
            static_cast<UINT>(bgr.size()), bgr.data())))
            return false;
    } else {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        frame->SetPixelFormat(&pf);
        if (FAILED(frame->WritePixels(static_cast<UINT>(straight.height), static_cast<UINT>(straight.stride),
            static_cast<UINT>(straight.pixels.size()), straight.pixels.data())))
            return false;
    }

    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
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
