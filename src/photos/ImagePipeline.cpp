#include "photos/ImagePipeline.h"
#include "core/ImageCodec.h"
#include <d2d1effects.h>
#include <d2d1effects_2.h>
#include <cmath>

namespace lite {

const wchar_t* ImagePipeline::PresetDisplayName(PhotoFilterPreset p) {
    switch (p) {
    case PhotoFilterPreset::Original:    return L"原图";
    case PhotoFilterPreset::Vivid:       return L"鲜明";
    case PhotoFilterPreset::WarmSun:     return L"暖阳";
    case PhotoFilterPreset::CoolBlue:    return L"冷调";
    case PhotoFilterPreset::BlackWhite:  return L"黑白";
    case PhotoFilterPreset::VintageFilm: return L"胶片";
    case PhotoFilterPreset::CyberNeon:   return L"霓虹";
    default: return L"原图";
    }
}

void ImagePipeline::GetOrientedSize(int srcW, int srcH, const EditParams& ep, int& outW, int& outH) {
    int q = ((ep.rotationQuarter % 4) + 4) % 4;
    if (q == 1 || q == 3) {
        outW = srcH;
        outH = srcW;
    } else {
        outW = srcW;
        outH = srcH;
    }
}

D2D1_MATRIX_3X2_F ImagePipeline::BuildOrientationMatrix(int srcW, int srcH, const EditParams& ep) {
    int outW = 0, outH = 0;
    GetOrientedSize(srcW, srcH, ep, outW, outH);

    float scx = srcW * 0.5f;
    float scy = srcH * 0.5f;
    float dcx = outW * 0.5f;
    float dcy = outH * 0.5f;

    int q = ((ep.rotationQuarter % 4) + 4) % 4;
    float deg = static_cast<float>(q * 90) + ep.straightenDeg;

    // Slight auto-zoom when straightening so corners don't leave empty black triangles
    float autoZoom = 1.0f;
    if (std::fabs(ep.straightenDeg) > 0.05f && srcW > 0 && srcH > 0) {
        float rad = std::fabs(ep.straightenDeg) * 3.14159265f / 180.0f;
        float c = std::cos(rad), s = std::sin(rad);
        float r1 = c + s * (static_cast<float>(srcH) / static_cast<float>(srcW));
        float r2 = c + s * (static_cast<float>(srcW) / static_cast<float>(srcH));
        autoZoom = std::max(r1, r2);
    }

    auto m = D2D1::Matrix3x2F::Translation(-scx, -scy);
    if (ep.flipH || ep.flipV) {
        m = m * D2D1::Matrix3x2F::Scale(ep.flipH ? -1.0f : 1.0f, ep.flipV ? -1.0f : 1.0f);
    }
    if (std::fabs(deg) > 0.01f) {
        m = m * D2D1::Matrix3x2F::Rotation(deg);
    }
    if (autoZoom > 1.001f) {
        m = m * D2D1::Matrix3x2F::Scale(autoZoom, autoZoom);
    }
    m = m * D2D1::Matrix3x2F::Translation(dcx, dcy);
    return m;
}

ImagePipeline::EffectChain ImagePipeline::BuildColorChain(ID2D1DeviceContext5* dc, ID2D1Image* input, const EditParams& ep) {
    EffectChain chain{};
    chain.output = input;
    if (!dc || !input || !ep.HasColorChanges()) return chain;

    auto attach = [&](const CLSID& clsid) -> ID2D1Effect* {
        ComPtr<ID2D1Effect> fx;
        if (FAILED(dc->CreateEffect(clsid, fx.ReleaseAndGetAddressOf())) || !fx) return nullptr;
        fx->SetInput(0, chain.output.Get());
        ComPtr<ID2D1Image> nextOut;
        fx->GetOutput(nextOut.ReleaseAndGetAddressOf());
        chain.output = nextOut;
        ID2D1Effect* raw = fx.Get();
        chain.nodes.push_back(std::move(fx));
        return raw;
    };

    // Combine preset base offsets with manual sliders
    float exp = ep.exposure;
    float con = ep.contrast;
    float sat = ep.saturation;
    float temp = ep.temperature;
    float tint = ep.tint;
    float vig = ep.vignette;

    switch (ep.preset) {
    case PhotoFilterPreset::Vivid:       sat += 0.35f; con += 0.16f; break;
    case PhotoFilterPreset::WarmSun:     temp += 0.38f; exp += 0.12f; sat += 0.12f; break;
    case PhotoFilterPreset::CoolBlue:    temp -= 0.42f; tint += 0.08f; con += 0.10f; break;
    case PhotoFilterPreset::BlackWhite:  sat = -1.0f; con += 0.25f; break;
    case PhotoFilterPreset::VintageFilm: temp += 0.22f; sat -= 0.25f; con -= 0.08f; vig = std::max(vig, 0.38f); break;
    case PhotoFilterPreset::CyberNeon:   temp -= 0.25f; tint += 0.38f; sat += 0.48f; con += 0.22f; break;
    default: break;
    }

    exp  = Clamp(exp, -2.0f, 2.0f);
    con  = Clamp(con, -1.0f, 1.0f);
    sat  = Clamp(sat, -1.0f, 1.0f);
    temp = Clamp(temp, -1.0f, 1.0f);
    tint = Clamp(tint, -1.0f, 1.0f);
    vig  = Clamp(vig, 0.0f, 1.0f);

    if (std::fabs(exp) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Exposure)) {
            fx->SetValue(D2D1_EXPOSURE_PROP_EXPOSURE_VALUE, exp);
        }
    }

    if (std::fabs(ep.brightness) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Brightness)) {
            float b = Clamp(ep.brightness, -0.5f, 0.5f);
            D2D1_VECTOR_2F whitePt = D2D1::Vector2F(1.0f, Clamp(1.0f + b * 0.6f, 0.3f, 1.0f));
            D2D1_VECTOR_2F blackPt = D2D1::Vector2F(Clamp(-b * 0.4f, 0.0f, 0.45f), Clamp(b * 0.45f, 0.0f, 0.45f));
            fx->SetValue(D2D1_BRIGHTNESS_PROP_WHITE_POINT, whitePt);
            fx->SetValue(D2D1_BRIGHTNESS_PROP_BLACK_POINT, blackPt);
        }
    }

    if (std::fabs(con) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Contrast)) {
            fx->SetValue(D2D1_CONTRAST_PROP_CONTRAST, con);
            fx->SetValue(D2D1_CONTRAST_PROP_CLAMP_INPUT, TRUE);
        }
    }

    if (std::fabs(ep.highlights) > 0.005f || std::fabs(ep.shadows) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1HighlightsShadows)) {
            fx->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_HIGHLIGHTS, Clamp(ep.highlights, -1.0f, 1.0f));
            fx->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_SHADOWS, Clamp(ep.shadows, -1.0f, 1.0f));
            fx->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_CLARITY, 0.0f);
        }
    }

    if (std::fabs(temp) > 0.005f || std::fabs(tint) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1TemperatureTint)) {
            fx->SetValue(D2D1_TEMPERATUREANDTINT_PROP_TEMPERATURE, temp);
            fx->SetValue(D2D1_TEMPERATUREANDTINT_PROP_TINT, tint);
        }
    }

    if (std::fabs(sat) > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Saturation)) {
            fx->SetValue(D2D1_SATURATION_PROP_SATURATION, Clamp(1.0f + sat, 0.0f, 2.0f));
        }
    }

    if (ep.preset == PhotoFilterPreset::VintageFilm) {
        if (auto* fx = attach(CLSID_D2D1ColorMatrix)) {
            D2D1_MATRIX_5X4_F m = D2D1::Matrix5x4F(
                0.96f, 0.06f, 0.02f, 0,
                0.04f, 0.94f, 0.02f, 0,
                0.02f, 0.06f, 0.84f, 0,
                0,     0,     0,     1,
                0.03f, 0.02f, 0.01f, 0);
            fx->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, m);
        }
    }

    if (ep.sharpen > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Sharpen)) {
            fx->SetValue(D2D1_SHARPEN_PROP_SHARPNESS, Clamp(ep.sharpen * 5.0f, 0.0f, 6.0f));
            fx->SetValue(D2D1_SHARPEN_PROP_THRESHOLD, 0.0f);
        }
    }

    if (vig > 0.005f) {
        if (auto* fx = attach(CLSID_D2D1Vignette)) {
            fx->SetValue(D2D1_VIGNETTE_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, 1.0f));
            fx->SetValue(D2D1_VIGNETTE_PROP_TRANSITION_SIZE, Clamp(vig * 0.65f, 0.05f, 0.85f));
            fx->SetValue(D2D1_VIGNETTE_PROP_STRENGTH, Clamp(vig * 0.85f, 0.05f, 0.9f));
        }
    }

    return chain;
}

bool ImagePipeline::BakeEditedImage(
    D2DContext& ctx,
    const PixelBuffer& srcPremul,
    const EditParams& ep,
    PixelBuffer& outStraight,
    int resizeOutW,
    int resizeOutH) {
    if (!srcPremul.Valid() || !ctx.IsValid()) return false;

    auto bmp = ctx.CreateBitmapFromPixels(srcPremul);
    if (!bmp) return false;

    int oriW = 0, oriH = 0;
    GetOrientedSize(srcPremul.width, srcPremul.height, ep, oriW, oriH);

    RectF cn = ep.hasCrop ? ep.cropNorm.Normalized() : RectF{ 0.0f, 0.0f, 1.0f, 1.0f };
    cn.left = Clamp(cn.left, 0.0f, 0.99f);
    cn.top = Clamp(cn.top, 0.0f, 0.99f);
    cn.right = Clamp(cn.right, cn.left + 0.01f, 1.0f);
    cn.bottom = Clamp(cn.bottom, cn.top + 0.01f, 1.0f);

    float cropX = cn.left * oriW;
    float cropY = cn.top * oriH;
    int cropW = std::max(1, static_cast<int>(std::lround(cn.Width() * oriW)));
    int cropH = std::max(1, static_cast<int>(std::lround(cn.Height() * oriH)));

    int finalW = (resizeOutW > 0) ? resizeOutW : cropW;
    int finalH = (resizeOutH > 0) ? resizeOutH : cropH;

    D2D1_MATRIX_3X2_F oriMat = BuildOrientationMatrix(srcPremul.width, srcPremul.height, ep);
    D2D1_MATRIX_3X2_F cropMat = D2D1::Matrix3x2F::Translation(-cropX, -cropY);
    D2D1_MATRIX_3X2_F scaleMat = D2D1::Matrix3x2F::Scale(
        static_cast<float>(finalW) / static_cast<float>(cropW),
        static_cast<float>(finalH) / static_cast<float>(cropH));

    return ctx.RenderOffscreen(finalW, finalH, [&](ID2D1DeviceContext5* dc) {
        auto chain = BuildColorChain(dc, bmp.Get(), ep);
        dc->SetTransform(oriMat * cropMat * scaleMat);
        dc->DrawImage(chain.output.Get(), D2D1::Point2F(0, 0),
            D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }, outStraight);
}

} // namespace lite
