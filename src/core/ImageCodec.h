#pragma once

#include "core/Common.h"
#include <array>
#include <string>
#include <vector>

namespace lite {

enum class ImageSaveFormat {
    Auto,
    Png,
    Jpeg,
    Bmp,
    Tiff,
    Webp
};

struct ImageFrame {
    PixelBuffer pixels; // BGRA premultiplied
    uint32_t delayMs = 100;
};

struct ImageMetadata {
    std::wstring filePath;
    std::wstring fileName;
    std::wstring formatName;
    uint64_t fileSize = 0;
    int width = 0;
    int height = 0;
    int frameCount = 1;
    int bpp = 32;
    double dpiX = 96.0;
    double dpiY = 96.0;
    std::wstring modifiedTime;
    // EXIF fields
    std::wstring cameraMake;
    std::wstring cameraModel;
    std::wstring lensModel;
    std::wstring dateTaken;
    std::wstring focalLength;
    std::wstring aperture;
    std::wstring exposureTime;
    std::wstring isoSpeed;
    std::wstring exposureBias;
    std::wstring flash;
    std::wstring whiteBalance;
    std::wstring colorSpace;
    int orientation = 1;
};

struct ImageHistogram {
    std::array<uint32_t, 256> r{};
    std::array<uint32_t, 256> g{};
    std::array<uint32_t, 256> b{};
    std::array<uint32_t, 256> luma{};
    uint32_t maxChannel = 1;
    uint32_t maxLuma = 1;
    bool valid = false;
};

struct DecodedImage {
    std::vector<ImageFrame> frames;
    ImageMetadata meta;
    bool isAnimated = false;
    bool isMultiPage = false;
    bool isSvg = false;
    std::string svgUtf8; // populated when isSvg == true

    bool Valid() const noexcept { return (isSvg && !svgUtf8.empty()) || (!frames.empty() && frames[0].pixels.Valid()); }
    int Width() const noexcept { return meta.width; }
    int Height() const noexcept { return meta.height; }
};

class ImageCodec {
public:
    static bool IsSupportedExtension(std::wstring_view extLower);
    static std::wstring GetExtensionLower(std::wstring_view path);
    static bool IsWebpEncodeSupported();

    // Load full image (optionally downscale if maxDimension > 0 to cap RAM on huge images)
    static bool LoadImageFile(const std::wstring& path, DecodedImage& out, int maxDimension = 0, bool loadAllFrames = true);

    // Load full image directly from compressed file bytes in memory (preserves EXIF, GIF/WebP/TIFF frames, SVG/TGA/PNM)
    static bool LoadImageFromMemory(const uint8_t* data, size_t size, const std::wstring& virtualPath, DecodedImage& out, int maxDimension = 0, bool loadAllFrames = true);

    // Load compact thumbnail directly via WIC scaler (minimal RAM)
    static bool LoadThumbnail(const std::wstring& path, int maxSide, PixelBuffer& outPremul);

    // Decode from memory buffer (PNG/JPG/BMP/GIF/WebP etc.)
    static bool DecodeFromMemory(const uint8_t* data, size_t size, PixelBuffer& outPremul);

    // Save straight or premultiplied BGRA PixelBuffer to disk
    static bool SaveImageFile(const PixelBuffer& pb, const std::wstring& path, ImageSaveFormat fmt = ImageSaveFormat::Auto, int jpegQuality = 92);

    // Encode BGRA PixelBuffer to PNG bytes in memory
    static bool EncodePngToMemory(const PixelBuffer& pb, std::vector<uint8_t>& outBytes);

    // Compute RGB + Luma histogram (fast strided sampling on large images)
    static ImageHistogram ComputeHistogram(const PixelBuffer& pb);

    // Resize a PixelBuffer with high-quality WIC Cubic/Fant scaler
    static bool ResizePixels(const PixelBuffer& src, int newW, int newH, PixelBuffer& dst);
};

} // namespace lite
