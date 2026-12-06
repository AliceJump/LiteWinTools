#pragma once

#include "core/D2DContext.h"
#include <string>

namespace lite {

enum class PhotoFilterPreset {
    Original = 0,
    Vivid,
    WarmSun,
    CoolBlue,
    BlackWhite,
    VintageFilm,
    CyberNeon
};

struct EditParams {
    // Geometry
    int rotationQuarter = 0;    // 0, 1 (90 CW), 2 (180), 3 (270 CW)
    bool flipH = false;
    bool flipV = false;
    float straightenDeg = 0.0f; // -45 .. +45

    // Normalized crop box in oriented image coordinates [0..1]
    bool hasCrop = false;
    RectF cropNorm{ 0.0f, 0.0f, 1.0f, 1.0f };

    // GPU color/tone adjustments
    float exposure = 0.0f;      // -2.0 .. +2.0
    float brightness = 0.0f;    // -0.5 .. +0.5
    float contrast = 0.0f;      // -1.0 .. +1.0
    float saturation = 0.0f;    // -1.0 .. +1.0
    float temperature = 0.0f;   // -1.0 .. +1.0
    float tint = 0.0f;          // -1.0 .. +1.0
    float highlights = 0.0f;    // -1.0 .. +1.0
    float shadows = 0.0f;       // -1.0 .. +1.0
    float sharpen = 0.0f;       //  0.0 .. +1.0
    float vignette = 0.0f;      //  0.0 .. +1.0
    PhotoFilterPreset preset = PhotoFilterPreset::Original;

    bool HasColorChanges() const noexcept {
        return std::fabs(exposure) > 0.005f || std::fabs(brightness) > 0.005f ||
               std::fabs(contrast) > 0.005f || std::fabs(saturation) > 0.005f ||
               std::fabs(temperature) > 0.005f || std::fabs(tint) > 0.005f ||
               std::fabs(highlights) > 0.005f || std::fabs(shadows) > 0.005f ||
               sharpen > 0.005f || vignette > 0.005f || preset != PhotoFilterPreset::Original;
    }

    bool HasAnyChanges() const noexcept {
        return (rotationQuarter % 4) != 0 || flipH || flipV ||
               std::fabs(straightenDeg) > 0.05f || hasCrop || HasColorChanges();
    }

    void ResetColor() noexcept {
        exposure = brightness = contrast = saturation = 0.0f;
        temperature = tint = highlights = shadows = sharpen = vignette = 0.0f;
        preset = PhotoFilterPreset::Original;
    }

    void ResetAll() noexcept {
        rotationQuarter = 0;
        flipH = flipV = false;
        straightenDeg = 0.0f;
        hasCrop = false;
        cropNorm = { 0.0f, 0.0f, 1.0f, 1.0f };
        ResetColor();
    }
};

class ImagePipeline {
public:
    static const wchar_t* PresetDisplayName(PhotoFilterPreset p);

    // Effective oriented dimensions after 90-deg rotation
    static void GetOrientedSize(int srcW, int srcH, const EditParams& ep, int& outW, int& outH);

    // Build real-time Direct2D GPU effect output image (returns input directly if no color edits)
    // Caller keeps temporary effect chain alive while drawing via returned Image + holder vector
    struct EffectChain {
        std::vector<ComPtr<ID2D1Effect>> nodes;
        ComPtr<ID2D1Image> output;
    };
    static EffectChain BuildColorChain(ID2D1DeviceContext5* dc, ID2D1Image* input, const EditParams& ep);

    // Compute D2D matrix mapping source image pixels (0..srcW, 0..srcH) -> oriented canvas (0..outW, 0..outH)
    static D2D1_MATRIX_3X2_F BuildOrientationMatrix(int srcW, int srcH, const EditParams& ep);

    // Bake all edits (color, filter, rotate, flip, straighten, crop, optional resize) into straight-alpha BGRA PixelBuffer
    static bool BakeEditedImage(
        D2DContext& ctx,
        const PixelBuffer& srcPremul,
        const EditParams& ep,
        PixelBuffer& outStraight,
        int resizeOutW = 0,
        int resizeOutH = 0);
};

} // namespace lite
