#include "core/FluentUI.h"
#include <algorithm>
#include <cmath>

namespace lite {

namespace {

ColorF HsvToColorF(float hDeg, float s, float v) noexcept {
    float h = std::fmod(hDeg, 360.0f);
    if (h < 0.0f) h += 360.0f;
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) { r = c; g = x; }
    else if (h < 120.0f) { r = x; g = c; }
    else if (h < 180.0f) { g = c; b = x; }
    else if (h < 240.0f) { g = x; b = c; }
    else if (h < 300.0f) { r = x; b = c; }
    else { r = c; b = x; }
    return {
        Clamp(r + m, 0.0f, 1.0f),
        Clamp(g + m, 0.0f, 1.0f),
        Clamp(b + m, 0.0f, 1.0f),
        1.0f
    };
}

ColorF LerpColorF(const ColorF& a, const ColorF& b, float t) noexcept {
    float k = Clamp(t, 0.0f, 1.0f);
    return {
        a.r + (b.r - a.r) * k,
        a.g + (b.g - a.g) * k,
        a.b + (b.b - a.b) * k,
        a.a + (b.a - a.a) * k
    };
}

PointF PillPerimPoint(const RectF& rc, float rad, float u) noexcept {
    constexpr float kHalfPi = 1.57079632679f;
    constexpr float kPi = 3.14159265359f;
    u = u - std::floor(u);
    float w = std::max(1.0f, rc.Width());
    float h = std::max(1.0f, rc.Height());
    float rr = std::min(std::max(0.5f, rad), std::min(w, h) * 0.5f);
    float topL = std::max(0.0f, w - 2.0f * rr);
    float sideL = std::max(0.0f, h - 2.0f * rr);
    float arcL = kHalfPi * rr;
    float perim = std::max(1.0f, 2.0f * topL + 2.0f * sideL + 4.0f * arcL);
    float d = u * perim;

    if (d < topL) return { rc.left + rr + d, rc.top };
    d -= topL;
    if (d < arcL) {
        float a = -kHalfPi + d / rr;
        return { rc.right - rr + rr * std::cos(a), rc.top + rr + rr * std::sin(a) };
    }
    d -= arcL;
    if (d < sideL) return { rc.right, rc.top + rr + d };
    d -= sideL;
    if (d < arcL) {
        float a = d / rr;
        return { rc.right - rr + rr * std::cos(a), rc.bottom - rr + rr * std::sin(a) };
    }
    d -= arcL;
    if (d < topL) return { rc.right - rr - d, rc.bottom };
    d -= topL;
    if (d < arcL) {
        float a = kHalfPi + d / rr;
        return { rc.left + rr + rr * std::cos(a), rc.bottom - rr + rr * std::sin(a) };
    }
    d -= arcL;
    if (d < sideL) return { rc.left, rc.bottom - rr - d };
    d -= sideL;
    float a = kPi + d / std::max(0.5f, rr);
    return { rc.left + rr + rr * std::cos(a), rc.top + rr + rr * std::sin(a) };
}

} // namespace

bool AdaptiveState::Step(const AdaptiveSample& target, float dtSeconds) noexcept {
    if (!initialized) {
        cur = target;
        initialized = true;
        return false;
    }
    float dt = Clamp(dtSeconds, 0.001f, 0.1f);
    float k = 1.0f - std::exp(-dt * 6.5f);
    cur.head = LerpColorF(cur.head, target.head, k);
    cur.tail = LerpColorF(cur.tail, target.tail, k);
    cur.bgMean = LerpColorF(cur.bgMean, target.bgMean, k);
    cur.luma += (target.luma - cur.luma) * k;

    float diff = std::fabs(cur.head.r - target.head.r) +
                 std::fabs(cur.head.g - target.head.g) +
                 std::fabs(cur.head.b - target.head.b) +
                 std::fabs(cur.luma - target.luma);
    if (diff < 0.004f) {
        cur = target;
        return false;
    }
    return true;
}

void SpringPill::SetTarget(const RectF& rc, float radius, float targetA) noexcept {
    tx = rc.left;
    ty = rc.top;
    tw = std::max(1.0f, rc.Width());
    th = std::max(1.0f, rc.Height());
    tr = std::max(1.0f, radius);
    targetAlpha = Clamp(targetA, 0.0f, 1.0f);
    if (!initialized && targetAlpha > 0.01f) {
        x = tx; y = ty; w = tw; h = th; r = tr;
        vx = vy = vw = vh = 0.0f;
        initialized = true;
    }
}

bool SpringPill::Step(float dtSeconds) noexcept {
    float dt = Clamp(dtSeconds, 0.001f, 0.033f);
    if (!initialized) {
        if (targetAlpha <= 0.001f) {
            alpha = 0.0f;
            return false;
        }
        x = tx; y = ty; w = tw; h = th; r = tr;
        vx = vy = vw = vh = 0.0f;
        initialized = true;
    }
    constexpr float k = 540.0f;
    constexpr float d = 36.0f;
    vx += (-k * (x - tx) - d * vx) * dt;
    vy += (-k * (y - ty) - d * vy) * dt;
    vw += (-k * (w - tw) - d * vw) * dt;
    vh += (-k * (h - th) - d * vh) * dt;
    x += vx * dt;
    y += vy * dt;
    w = std::max(1.0f, w + vw * dt);
    h = std::max(1.0f, h + vh * dt);
    r = tr;
    alpha += (targetAlpha - alpha) * std::min(1.0f, dt * 18.0f);

    if (alpha < 0.008f && targetAlpha <= 0.001f) {
        alpha = 0.0f;
        initialized = false;
        return false;
    }
    bool moving = std::fabs(x - tx) > 0.15f || std::fabs(y - ty) > 0.15f ||
                  std::fabs(w - tw) > 0.15f || std::fabs(h - th) > 0.15f ||
                  std::fabs(vx) > 0.6f || std::fabs(vy) > 0.6f ||
                  std::fabs(alpha - targetAlpha) > 0.008f;
    if (!moving) {
        x = tx; y = ty; w = tw; h = th; r = tr;
        vx = vy = vw = vh = 0.0f;
        alpha = targetAlpha;
    }
    return moving;
}

namespace ui {

float RelativeLuminance(const ColorF& c) noexcept {
    auto lin = [](float v) noexcept -> float {
        float s = Clamp(v, 0.0f, 1.0f);
        return (s <= 0.03928f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * lin(c.r) + 0.7152f * lin(c.g) + 0.0722f * lin(c.b);
}

AdaptiveSample SampleAdaptiveRect(const PixelBuffer& pb, const RectF& rect) noexcept {
    AdaptiveSample out{};
    if (!pb.Valid()) return out;

    RectF nr = rect.Normalized();
    float x0 = Clamp(nr.left, 0.0f, static_cast<float>(std::max(0, pb.width - 1)));
    float y0 = Clamp(nr.top, 0.0f, static_cast<float>(std::max(0, pb.height - 1)));
    float x1 = Clamp(nr.right, x0 + 1.0f, static_cast<float>(pb.width));
    float y1 = Clamp(nr.bottom, y0 + 1.0f, static_cast<float>(pb.height));
    float rw = std::max(1.0f, x1 - x0);
    float rh = std::max(1.0f, y1 - y0);

    constexpr int kRows = 4;
    constexpr int kCols = 8;
    double chromaR = 0.0, chromaG = 0.0, chromaB = 0.0, chromaW = 0.0;
    double rawR = 0.0, rawG = 0.0, rawB = 0.0;
    int rawN = 0;

    for (int gy = 0; gy < kRows; ++gy) {
        int py = std::clamp(static_cast<int>(y0 + ((gy * 2 + 1) * rh) / (kRows * 2.0f)), 0, pb.height - 1);
        const uint8_t* row = pb.Row(py);
        for (int gx = 0; gx < kCols; ++gx) {
            int px = std::clamp(static_cast<int>(x0 + ((gx * 2 + 1) * rw) / (kCols * 2.0f)), 0, pb.width - 1);
            const uint8_t* p = row + static_cast<size_t>(px) * 4;
            int b = p[0], g = p[1], r = p[2];
            rawR += r;
            rawG += g;
            rawB += b;
            ++rawN;

            int mx = std::max({ r, g, b });
            int mn = std::min({ r, g, b });
            if (mx < 18 || mn > 246) continue;
            double w = static_cast<double>(mx - mn) + 24.0;
            chromaR += r * w;
            chromaG += g * w;
            chromaB += b * w;
            chromaW += w;
        }
    }

    if (rawN > 0) {
        out.bgMean = {
            static_cast<float>(rawR / (rawN * 255.0)),
            static_cast<float>(rawG / (rawN * 255.0)),
            static_cast<float>(rawB / (rawN * 255.0)),
            1.0f
        };
        out.luma = RelativeLuminance(out.bgMean);
    }

    // ok-ap-lite ambient_colors.h Chameleon dominant hue extraction
    float hue = 195.0f;
    float sat = 0.64f;
    float val = 0.92f;
    if (chromaW > 1.0) {
        float rf = static_cast<float>((chromaR / chromaW) / 255.0);
        float gf = static_cast<float>((chromaG / chromaW) / 255.0);
        float bf = static_cast<float>((chromaB / chromaW) / 255.0);
        float mx = std::max({ rf, gf, bf });
        float mn = std::min({ rf, gf, bf });
        float delta = mx - mn;
        if (delta > 0.03f) {
            if (mx == rf) hue = 60.0f * std::fmod((gf - bf) / delta, 6.0f);
            else if (mx == gf) hue = 60.0f * ((bf - rf) / delta + 2.0f);
            else hue = 60.0f * ((rf - gf) / delta + 4.0f);
            if (hue < 0.0f) hue += 360.0f;
        }
        // Keep clear of pure crimson error red ([346°, 18°])
        if (hue < 18.0f) hue = 24.0f;
        else if (hue > 346.0f) hue = 338.0f;

        sat = std::clamp(mx > 0.01f ? (delta / mx) * 1.15f + 0.32f : 0.62f, 0.58f, 0.88f);
        val = std::clamp(mx * 0.40f + 0.68f, 0.84f, 0.98f);
    }

    float tailHue = std::fmod(hue + 38.0f, 360.0f);
    if (tailHue < 18.0f) tailHue = 26.0f;
    else if (tailHue > 346.0f) tailHue = 338.0f;

    out.head = HsvToColorF(hue, sat, val);
    out.tail = HsvToColorF(tailHue, std::clamp(sat * 0.92f, 0.52f, 0.85f), std::clamp(val * 0.96f, 0.80f, 0.96f));
    return out;
}

AdaptiveSurfaceTokens BuildSmokedAdaptiveTokens(
    const AdaptiveSample& localBg,
    const AdaptiveSample& accentSrc,
    float tintStrength) noexcept {
    AdaptiveSurfaceTokens tok{};
    float kTint = Clamp(tintStrength, 0.0f, 1.0f);

    ColorF head = accentSrc.head;
    tok.tail = accentSrc.tail;

    // Smoked dark glass base subtly tinted toward the screen's dominant Chameleon hue
    float sr = (15.0f + (head.r * 255.0f - 15.0f) * (0.14f * kTint)) / 255.0f;
    float sg = (19.0f + (head.g * 255.0f - 19.0f) * (0.14f * kTint)) / 255.0f;
    float sb = (27.0f + (head.b * 255.0f - 27.0f) * (0.15f * kTint)) / 255.0f;

    // Dynamic veil density: slightly denser over bright white pages to guarantee AAA icon legibility
    float surfAlpha = Clamp(0.71f + localBg.luma * 0.15f, 0.71f, 0.86f);

    // Anti-melt border compensation: boost ambient rim when hovering over pure black backgrounds
    float darkRimBoost = Clamp((0.22f - localBg.luma) * 1.4f, 0.0f, 0.28f);
    ColorF borderCol{
        Clamp((180.0f + (head.r * 255.0f - 180.0f) * 0.65f) / 255.0f, 0.0f, 1.0f),
        Clamp((195.0f + (head.g * 255.0f - 195.0f) * 0.65f) / 255.0f, 0.0f, 1.0f),
        Clamp((215.0f + (head.b * 255.0f - 215.0f) * 0.65f) / 255.0f, 0.0f, 1.0f),
        Clamp(0.22f + darkRimBoost, 0.18f, 0.54f)
    };

    tok.innerRim = head.WithAlpha(Clamp(0.16f + darkRimBoost * 0.5f, 0.12f, 0.34f));
    tok.shadowAlpha = Clamp(0.34f + localBg.luma * 0.18f, 0.34f, 0.52f);
    tok.fillApprox = {
        Clamp(localBg.bgMean.r * (1.0f - surfAlpha) + sr * surfAlpha, 0.0f, 1.0f),
        Clamp(localBg.bgMean.g * (1.0f - surfAlpha) + sg * surfAlpha, 0.0f, 1.0f),
        Clamp(localBg.bgMean.b * (1.0f - surfAlpha) + sb * surfAlpha, 0.0f, 1.0f),
        1.0f
    };

    ThemePalette& p = tok.pal;
    p.dark = true;
    p.windowBg = ColorF::FromRGBA(13, 17, 23);
    p.canvasBg = ColorF::FromRGBA(16, 20, 28);
    p.surfaceBg = { sr, sg, sb, surfAlpha };
    p.panelBg = { sr, sg, sb, Clamp(surfAlpha + 0.08f, 0.78f, 0.94f) };
    p.surfaceHover = head.WithAlpha(0.20f);
    p.surfacePressed = head.WithAlpha(0.30f);
    p.surfaceActive = head.WithAlpha(0.22f);
    p.border = borderCol.WithAlpha(borderCol.a * 0.65f);
    p.borderStrong = borderCol;
    p.textPrimary = ColorF::FromRGBA(240, 245, 252);
    p.textSecondary = ColorF::FromRGBA(162, 176, 196);
    p.accent = head;
    p.accentHover = LerpColorF(head, ColorF::FromRGBA(255, 255, 255), 0.16f);
    p.danger = ColorF::FromRGBA(248, 102, 98);
    p.success = ColorF::FromRGBA(91, 214, 154);
    return tok;
}

bool CreateBlurredBackdropBrush(
    D2DContext& ctx,
    const PixelBuffer& desktop,
    ComPtr<ID2D1Bitmap1>& outBmp,
    ComPtr<ID2D1BitmapBrush>& outBrush) {
    outBmp.Reset();
    outBrush.Reset();
    if (!ctx.DC() || !desktop.Valid()) return false;

    int step = std::clamp(std::min(desktop.width, desktop.height) / 145, 4, 12);
    int bw = std::max(16, (desktop.width + step - 1) / step);
    int bh = std::max(16, (desktop.height + step - 1) / step);

    PixelBuffer smallBuf;
    smallBuf.Allocate(bw, bh, true);
    if (!smallBuf.Valid()) return false;

    // Fast 2x2 sub-sampled block average downsample
    for (int y = 0; y < bh; ++y) {
        int sy0 = std::min(desktop.height - 1, y * step);
        int sy1 = std::min(desktop.height - 1, sy0 + (step >> 1));
        const uint8_t* r0 = desktop.Row(sy0);
        const uint8_t* r1 = desktop.Row(sy1);
        uint8_t* dst = smallBuf.Row(y);
        for (int x = 0; x < bw; ++x) {
            int sx0 = std::min(desktop.width - 1, x * step);
            int sx1 = std::min(desktop.width - 1, sx0 + (step >> 1));
            const uint8_t* p00 = r0 + static_cast<size_t>(sx0) * 4;
            const uint8_t* p01 = r0 + static_cast<size_t>(sx1) * 4;
            const uint8_t* p10 = r1 + static_cast<size_t>(sx0) * 4;
            const uint8_t* p11 = r1 + static_cast<size_t>(sx1) * 4;
            dst[x * 4 + 0] = static_cast<uint8_t>((p00[0] + p01[0] + p10[0] + p11[0] + 2) >> 2);
            dst[x * 4 + 1] = static_cast<uint8_t>((p00[1] + p01[1] + p10[1] + p11[1] + 2) >> 2);
            dst[x * 4 + 2] = static_cast<uint8_t>((p00[2] + p01[2] + p10[2] + p11[2] + 2) >> 2);
            dst[x * 4 + 3] = 255;
        }
    }

    // Two separable [1, 4, 6, 4, 1] / 16 Gaussian blur passes for smooth frosted glass
    PixelBuffer tmpBuf;
    tmpBuf.Allocate(bw, bh, true);
    if (tmpBuf.Valid()) {
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < bh; ++y) {
                const uint8_t* src = smallBuf.Row(y);
                uint8_t* dst = tmpBuf.Row(y);
                for (int x = 0; x < bw; ++x) {
                    const uint8_t* xm2 = src + static_cast<size_t>(std::max(0, x - 2)) * 4;
                    const uint8_t* xm1 = src + static_cast<size_t>(std::max(0, x - 1)) * 4;
                    const uint8_t* x0  = src + static_cast<size_t>(x) * 4;
                    const uint8_t* xp1 = src + static_cast<size_t>(std::min(bw - 1, x + 1)) * 4;
                    const uint8_t* xp2 = src + static_cast<size_t>(std::min(bw - 1, x + 2)) * 4;
                    for (int c = 0; c < 3; ++c) {
                        dst[x * 4 + c] = static_cast<uint8_t>((xm2[c] + 4 * xm1[c] + 6 * x0[c] + 4 * xp1[c] + xp2[c] + 8) >> 4);
                    }
                    dst[x * 4 + 3] = 255;
                }
            }
            for (int y = 0; y < bh; ++y) {
                const uint8_t* ym2 = tmpBuf.Row(std::max(0, y - 2));
                const uint8_t* ym1 = tmpBuf.Row(std::max(0, y - 1));
                const uint8_t* y0  = tmpBuf.Row(y);
                const uint8_t* yp1 = tmpBuf.Row(std::min(bh - 1, y + 1));
                const uint8_t* yp2 = tmpBuf.Row(std::min(bh - 1, y + 2));
                uint8_t* dst = smallBuf.Row(y);
                for (int x = 0; x < bw; ++x) {
                    size_t off = static_cast<size_t>(x) * 4;
                    for (int c = 0; c < 3; ++c) {
                        dst[off + c] = static_cast<uint8_t>((ym2[off + c] + 4 * ym1[off + c] + 6 * y0[off + c] + 4 * yp1[off + c] + yp2[off + c] + 8) >> 4);
                    }
                    dst[off + 3] = 255;
                }
            }
        }
    }

    outBmp = ctx.CreateBitmapFromPixels(smallBuf);
    if (!outBmp) return false;

    D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
        D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    float sx = static_cast<float>(desktop.width) / static_cast<float>(bw);
    float sy = static_cast<float>(desktop.height) / static_cast<float>(bh);
    D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(1.0f, D2D1::Matrix3x2F::Scale(sx, sy));
    return SUCCEEDED(ctx.DC()->CreateBitmapBrush(outBmp.Get(), bbp, bp, outBrush.ReleaseAndGetAddressOf())) && outBrush;
}

void DrawCard(D2DContext& ctx, const RectF& rect, float radius, const ThemePalette& pal, bool elevated) {
    auto* dc = ctx.DC();
    if (!dc) return;

    if (elevated) {
        for (int i = 3; i >= 1; --i) {
            float off = static_cast<float>(i) * 1.6f;
            RectF sr{ rect.left - off * 0.5f, rect.top + off * 0.6f, rect.right + off * 0.5f, rect.bottom + off * 1.3f };
            float a = (pal.dark ? 0.16f : 0.08f) * (4 - i) / 3.0f;
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(sr), radius + off * 0.4f, radius + off * 0.4f),
                ctx.SolidBrush(ColorF{ 0, 0, 0, a }));
        }
    }

    auto rr = D2D1::RoundedRect(ToD2D(rect), radius, radius);
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceBg));
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.borderStrong), 1.0f);
}

void DrawAdaptiveCard(
    D2DContext& ctx,
    const RectF& rect,
    float radius,
    const AdaptiveSurfaceTokens& tok,
    ID2D1Brush* backdropBlurBrush,
    const PointF* revealCursor,
    float dpiScale) {
    auto* dc = ctx.DC();
    if (!dc || rect.Empty()) return;

    // 1. Multi-layer elevation shadow compensated for local screen brightness
    for (int i = 3; i >= 1; --i) {
        float off = static_cast<float>(i) * 1.8f * dpiScale;
        RectF sr{ rect.left - off * 0.45f, rect.top + off * 0.65f, rect.right + off * 0.45f, rect.bottom + off * 1.35f };
        float a = (tok.shadowAlpha * 0.50f) * static_cast<float>(4 - i) / 3.0f;
        dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(sr), radius + off * 0.35f, radius + off * 0.35f),
            ctx.SolidBrush(ColorF{ 0.0f, 0.0f, 0.0f, a }));
    }

    auto rr = D2D1::RoundedRect(ToD2D(rect), radius, radius);

    // 2. Real blurred underlying desktop patch
    if (backdropBlurBrush) {
        dc->FillRoundedRectangle(rr, backdropBlurBrush);
    }

    // 3. Smoked hue-tinted adaptive veil
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(tok.pal.surfaceBg));

    // 4. Subtle inner ambient specular highlight rim
    if (rect.Width() > 4.0f && rect.Height() > 4.0f && tok.innerRim.a > 0.005f) {
        RectF inner = rect.Inflated(-0.8f, -0.8f);
        float irad = std::max(1.0f, radius - 0.8f);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(inner), irad, irad),
            ctx.SolidBrush(tok.innerRim), 1.0f);
    }

    // 5. Crisp anti-melt outer keyline
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(tok.pal.borderStrong), 1.0f);

    // 6. ok-ap-lite drawRevealBorder pointer proximity glow in screen's Chameleon hue
    if (revealCursor) {
        float maxR = 122.0f * dpiScale;
        float dx = std::max({ rect.left - revealCursor->x, 0.0f, revealCursor->x - rect.right });
        float dy = std::max({ rect.top - revealCursor->y, 0.0f, revealCursor->y - rect.bottom });
        if (dx * dx + dy * dy < maxR * maxR) {
            D2D1_GRADIENT_STOP stops[3] = {
                { 0.0f,  ToD2D(tok.pal.accent.WithAlpha(0.92f)) },
                { 0.55f, ToD2D(tok.tail.WithAlpha(0.36f)) },
                { 1.0f,  D2D1::ColorF(tok.tail.r, tok.tail.g, tok.tail.b, 0.0f) }
            };
            ComPtr<ID2D1GradientStopCollection> gsc;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, gsc.ReleaseAndGetAddressOf()))) {
                ComPtr<ID2D1RadialGradientBrush> rgb;
                auto props = D2D1::RadialGradientBrushProperties(
                    ToD2D(*revealCursor), D2D1::Point2F(0.0f, 0.0f), maxR, maxR);
                if (SUCCEEDED(dc->CreateRadialGradientBrush(props, gsc.Get(), rgb.ReleaseAndGetAddressOf()))) {
                    dc->DrawRoundedRectangle(rr, rgb.Get(), 1.65f);
                }
            }
        }
    }
}

void DrawSpringPill(D2DContext& ctx, const SpringPill& pill, const ThemePalette& pal) {
    auto* dc = ctx.DC();
    if (!dc || pill.alpha <= 0.015f || pill.w <= 1.0f || pill.h <= 1.0f) return;
    RectF rc{ pill.x, pill.y, pill.x + pill.w, pill.y + pill.h };
    auto rr = D2D1::RoundedRect(ToD2D(rc), pill.r, pill.r);
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.accent.WithAlpha(0.21f * pill.alpha)));
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(pal.accent.WithAlpha(0.54f * pill.alpha)), 1.0f);
}

void DrawPerimeterComet(
    D2DContext& ctx,
    const RectF& rect,
    float radius,
    float headU,
    float tailFrac,
    const ColorF& headCol,
    const ColorF& tailCol,
    float width,
    float baseAlpha) {
    auto* dc = ctx.DC();
    if (!dc || rect.Empty() || baseAlpha <= 0.01f) return;

    auto* roundStroke = ctx.RoundSolidStroke();
    constexpr int kSegs = 22;
    for (int i = 0; i < kSegs; ++i) {
        float t0 = static_cast<float>(i) / static_cast<float>(kSegs);
        float t1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);
        PointF p0 = PillPerimPoint(rect, radius, headU - t0 * tailFrac);
        PointF p1 = PillPerimPoint(rect, radius, headU - t1 * tailFrac);
        float fade = 1.0f - t0;
        float a = baseAlpha * fade * fade;
        if (a < 0.015f) continue;

        ColorF segCol = LerpColorF(headCol, tailCol, t0).WithAlpha(a);
        float segW = width * (0.45f + 0.55f * fade);

        // Dark contrast rim underneath so the Chameleon comet stays visible even over pure white
        dc->DrawLine(ToD2D(p0), ToD2D(p1),
            ctx.SolidBrush(ColorF{ 0.03f, 0.05f, 0.09f, a * 0.44f }),
            segW + 1.4f, roundStroke);
        dc->DrawLine(ToD2D(p0), ToD2D(p1),
            ctx.SolidBrush(segCol),
            segW, roundStroke);
    }
}

void DrawButton(D2DContext& ctx, const UIButton& btn, const ThemePalette& pal, float dpiScale, bool hovered, bool pressed, bool suppressHoverFill) {
    auto* dc = ctx.DC();
    if (!dc) return;

    if (btn.isSeparator) {
        float cx = (btn.rect.left + btn.rect.right) * 0.5f;
        float pad = 6.0f * dpiScale;
        dc->DrawLine(
            D2D1::Point2F(cx, btn.rect.top + pad),
            D2D1::Point2F(cx, btn.rect.bottom - pad),
            ctx.SolidBrush(pal.borderStrong), 1.0f);
        return;
    }

    float r = 6.5f * dpiScale;
    auto rr = D2D1::RoundedRect(ToD2D(btn.rect), r, r);

    if (btn.enabled) {
        if (btn.accentTint) {
            ColorF bg = pressed ? pal.accent.WithAlpha(0.85f) : (hovered ? pal.accentHover : pal.accent);
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(bg));
        } else if (btn.active) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceActive));
            // Crisp bottom indicator pill matching ok-ap-lite / Fluent adaptive style
            float barW = btn.rect.Width() * 0.44f;
            float cx = (btn.rect.left + btn.rect.right) * 0.5f;
            float barH = 2.2f * dpiScale;
            RectF ind{ cx - barW * 0.5f, btn.rect.bottom - barH - 1.2f * dpiScale, cx + barW * 0.5f, btn.rect.bottom - 1.2f * dpiScale };
            dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(ind), barH * 0.5f, barH * 0.5f), ctx.SolidBrush(pal.accent));
        } else if (pressed) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfacePressed));
        } else if (hovered && !suppressHoverFill) {
            dc->FillRoundedRectangle(rr, ctx.SolidBrush(pal.surfaceHover));
        }
    }

    ColorF fg = pal.textPrimary;
    if (!btn.enabled) {
        fg = pal.textSecondary.WithAlpha(0.42f);
    } else if (btn.accentTint) {
        fg = (RelativeLuminance(pal.accent) > 0.40f)
            ? ColorF::FromRGBA(10, 16, 24)
            : ColorF::FromRGBA(248, 251, 255);
    } else if (btn.dangerTint && hovered) {
        fg = pal.danger;
    } else if (btn.active || (suppressHoverFill && hovered)) {
        fg = pal.accent;
    }

    if (btn.icon != IconId::None && !btn.label.empty()) {
        float iconSz = 16.0f * dpiScale;
        float padX = 8.0f * dpiScale;
        RectF ir{ btn.rect.left + padX, (btn.rect.top + btn.rect.bottom - iconSz) * 0.5f,
                  btn.rect.left + padX + iconSz, (btn.rect.top + btn.rect.bottom + iconSz) * 0.5f };
        DrawVectorIcon(ctx, btn.icon, ir, fg);
        RectF tr{ ir.right + 5.0f * dpiScale, btn.rect.top, btn.rect.right - padX, btn.rect.bottom };
        ctx.DrawTextSimple(btn.label, tr, 12.5f * dpiScale, fg, DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else if (btn.icon != IconId::None) {
        float iconSz = std::min(btn.rect.Width(), btn.rect.Height()) * 0.56f;
        RectF ir{
            (btn.rect.left + btn.rect.right - iconSz) * 0.5f,
            (btn.rect.top + btn.rect.bottom - iconSz) * 0.5f,
            (btn.rect.left + btn.rect.right + iconSz) * 0.5f,
            (btn.rect.top + btn.rect.bottom + iconSz) * 0.5f
        };
        DrawVectorIcon(ctx, btn.icon, ir, fg);
    } else if (!btn.label.empty()) {
        ctx.DrawTextSimple(btn.label, btn.rect, 12.5f * dpiScale, fg, DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
}

static RectF ComputeTooltipRect(
    D2DContext& ctx,
    std::wstring_view text,
    PointF anchor,
    const RectF& viewport,
    float dpiScale,
    const RectF* excludeRect,
    float& outPadX,
    float& outPadY,
    float& outFontSz) {
    outFontSz = 12.0f * dpiScale;
    outPadX = 10.0f * dpiScale;
    outPadY = 5.0f * dpiScale;
    float margin = 6.0f * dpiScale;
    float maxBoxW = std::max(120.0f * dpiScale, viewport.Width() - margin * 2.0f);
    float maxTextW = std::min(560.0f * dpiScale, std::max(80.0f * dpiScale, maxBoxW - outPadX * 2.0f));
    PointF sz = ctx.MeasureText(text, outFontSz, DWRITE_FONT_WEIGHT_NORMAL, maxTextW);
    float w = std::ceil(sz.x) + outPadX * 2.0f;
    float h = std::ceil(sz.y) + outPadY * 2.0f;

    float gap = 8.0f * dpiScale;
    float x = anchor.x - w * 0.5f;
    float y = (excludeRect ? excludeRect->bottom : anchor.y) + gap;
    if (y + h > viewport.bottom - margin) {
        float topEdge = excludeRect ? excludeRect->top : anchor.y;
        y = topEdge - h - gap;
    }
    x = Clamp(x, viewport.left + margin, std::max(viewport.left + margin, viewport.right - w - margin));
    y = Clamp(y, viewport.top + margin, std::max(viewport.top + margin, viewport.bottom - h - margin));
    return { x, y, x + w, y + h };
}

void DrawTooltip(D2DContext& ctx, std::wstring_view text, PointF anchor, const RectF& viewport, const ThemePalette& pal, float dpiScale, const RectF* excludeRect) {
    if (text.empty() || !ctx.DC()) return;
    float padX = 0.0f, padY = 0.0f, fontSz = 0.0f;
    RectF rc = ComputeTooltipRect(ctx, text, anchor, viewport, dpiScale, excludeRect, padX, padY, fontSz);
    RectF textRc{ rc.left + padX, rc.top + padY, rc.right - padX, rc.bottom - padY };
    DrawCard(ctx, rc, 6.5f * dpiScale, pal, true);
    ctx.DrawTextSimple(text, textRc, fontSz, pal.textPrimary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void DrawAdaptiveTooltip(
    D2DContext& ctx,
    std::wstring_view text,
    PointF anchor,
    const RectF& viewport,
    const AdaptiveSurfaceTokens& tok,
    float dpiScale,
    const RectF* excludeRect,
    ID2D1Brush* backdropBlurBrush) {
    if (text.empty() || !ctx.DC()) return;
    float padX = 0.0f, padY = 0.0f, fontSz = 0.0f;
    RectF rc = ComputeTooltipRect(ctx, text, anchor, viewport, dpiScale, excludeRect, padX, padY, fontSz);
    RectF textRc{ rc.left + padX, rc.top + padY, rc.right - padX, rc.bottom - padY };
    DrawAdaptiveCard(ctx, rc, 6.5f * dpiScale, tok, backdropBlurBrush, nullptr, dpiScale);
    ctx.DrawTextSimple(text, textRc, fontSz, tok.pal.textPrimary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void DrawToast(D2DContext& ctx, const ToastState& toast, const RectF& viewport, const ThemePalette& pal, float dpiScale, ID2D1Brush* backdropBlurBrush) {
    if (!toast.Active() || !ctx.DC()) return;
    float fontSz = 13.0f * dpiScale;
    PointF sz = ctx.MeasureText(toast.text, fontSz, DWRITE_FONT_WEIGHT_MEDIUM, 520.0f * dpiScale);
    float padX = 16.0f * dpiScale;
    float padY = 9.0f * dpiScale;
    float w = std::ceil(sz.x) + padX * 2.0f;
    float h = std::ceil(sz.y) + padY * 2.0f;
    float cx = (viewport.left + viewport.right) * 0.5f;
    float y = viewport.top + 64.0f * dpiScale;

    RectF rc{ cx - w * 0.5f, y, cx + w * 0.5f, y + h };
    RectF textRc{ rc.left + padX, rc.top + padY, rc.right - padX, rc.bottom - padY };
    auto* dc = ctx.DC();
    auto rr = D2D1::RoundedRect(ToD2D(rc), h * 0.5f, h * 0.5f);
    if (backdropBlurBrush && !toast.isError) {
        dc->FillRoundedRectangle(rr, backdropBlurBrush);
    }
    ColorF bg = toast.isError ? pal.danger.WithAlpha(0.92f) : pal.surfaceBg;
    dc->FillRoundedRectangle(rr, ctx.SolidBrush(bg));
    dc->DrawRoundedRectangle(rr, ctx.SolidBrush(toast.isError ? pal.danger : pal.accent.WithAlpha(0.72f)), 1.2f);
    ctx.DrawTextSimple(toast.text, textRc, fontSz, toast.isError ? ColorF::FromHex(0xFFFFFF) : pal.textPrimary,
        DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
}

void DrawSlider(D2DContext& ctx, const UISlider& sl, const ThemePalette& pal, float dpiScale, bool hovered, bool dragging) {
    auto* dc = ctx.DC();
    if (!dc) return;

    float cy = (sl.trackRect.top + sl.trackRect.bottom) * 0.5f;
    float trackH = 4.0f * dpiScale;
    float t = (sl.maxVal > sl.minVal) ? Clamp((sl.value - sl.minVal) / (sl.maxVal - sl.minVal), 0.0f, 1.0f) : 0.0f;
    float knobX = Lerp(sl.trackRect.left, sl.trackRect.right, t);

    RectF lblRc{ sl.trackRect.left, sl.trackRect.top - 18.0f * dpiScale, sl.trackRect.right - 46.0f * dpiScale, sl.trackRect.top };
    ctx.DrawTextSimple(sl.label, lblRc, 12.0f * dpiScale, pal.textPrimary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    wchar_t vbuf[32]{};
    if (std::fabs(sl.maxVal - sl.minVal) <= 4.0f && sl.suffix.empty()) {
        swprintf_s(vbuf, L"%+.0f%%", sl.value * 100.0f);
    } else {
        swprintf_s(vbuf, L"%.0f%ls", sl.value, sl.suffix.c_str());
    }
    RectF valRc{ sl.trackRect.right - 52.0f * dpiScale, sl.trackRect.top - 18.0f * dpiScale, sl.trackRect.right, sl.trackRect.top };
    ctx.DrawTextSimple(vbuf, valRc, 11.5f * dpiScale, pal.textSecondary, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    RectF base{ sl.trackRect.left, cy - trackH * 0.5f, sl.trackRect.right, cy + trackH * 0.5f };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(base), trackH * 0.5f, trackH * 0.5f),
        ctx.SolidBrush(pal.borderStrong));

    float defT = (sl.maxVal > sl.minVal) ? Clamp((sl.defaultVal - sl.minVal) / (sl.maxVal - sl.minVal), 0.0f, 1.0f) : 0.0f;
    float x0 = Lerp(sl.trackRect.left, sl.trackRect.right, defT);
    RectF active{ std::min(x0, knobX), cy - trackH * 0.5f, std::max(x0, knobX), cy + trackH * 0.5f };
    dc->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(active), trackH * 0.5f, trackH * 0.5f),
        ctx.SolidBrush(pal.accent));

    float outerR = (dragging ? 8.5f : (hovered ? 8.0f : 7.0f)) * dpiScale;
    float innerR = (dragging ? 4.0f : (hovered ? 5.0f : 4.5f)) * dpiScale;
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), outerR, outerR), ctx.SolidBrush(pal.surfaceBg));
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), outerR, outerR), ctx.SolidBrush(pal.borderStrong), 1.0f);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), innerR, innerR), ctx.SolidBrush(pal.accent));
}

void DrawColorSwatch(D2DContext& ctx, const RectF& rect, const ColorF& color, bool selected, const ThemePalette& pal, float dpiScale) {
    auto* dc = ctx.DC();
    if (!dc) return;
    float cx = (rect.left + rect.right) * 0.5f;
    float cy = (rect.top + rect.bottom) * 0.5f;
    float r = std::min(rect.Width(), rect.Height()) * 0.35f;
    if (selected) {
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + 3.0f * dpiScale, r + 3.0f * dpiScale),
            ctx.SolidBrush(pal.accent), 1.9f * dpiScale);
    }
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), ctx.SolidBrush(color));
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), ctx.SolidBrush(ColorF{ 0.0f, 0.0f, 0.0f, 0.30f }), 1.0f);
}

void DrawCheckerboard(D2DContext& ctx, const RectF& rect, float tileSizePx, bool dark) {
    auto* dc = ctx.DC();
    if (!dc || rect.Empty()) return;
    ColorF c1 = dark ? ColorF::FromHex(0x242428) : ColorF::FromHex(0xE0E0E5);
    ColorF c2 = dark ? ColorF::FromHex(0x2E2E34) : ColorF::FromHex(0xF5F5F8);
    dc->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(ToD2D(rect), ctx.SolidBrush(c1));

    auto* b2 = ctx.SolidBrush(c2);
    float tile = std::max(6.0f, tileSizePx);
    int cols = static_cast<int>(std::ceil(rect.Width() / tile));
    int rows = static_cast<int>(std::ceil(rect.Height() / tile));
    if (cols * rows > 4000) {
        tile = std::sqrt((rect.Width() * rect.Height()) / 2500.0f);
        cols = static_cast<int>(std::ceil(rect.Width() / tile));
        rows = static_cast<int>(std::ceil(rect.Height() / tile));
    }
    for (int r = 0; r < rows; ++r) {
        float y = rect.top + r * tile;
        for (int c = (r & 1); c < cols; c += 2) {
            float x = rect.left + c * tile;
            dc->FillRectangle(D2D1::RectF(x, y, x + tile, y + tile), b2);
        }
    }
    dc->PopAxisAlignedClip();
}

} // namespace ui
} // namespace lite
