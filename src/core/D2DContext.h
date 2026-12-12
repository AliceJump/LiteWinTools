#pragma once

#include "core/Common.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <d2d1_3.h>
#include <d2d1svg.h>
#include <dwrite.h>
#include <functional>

namespace lite {

inline D2D1_COLOR_F ToD2D(const ColorF& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}
inline D2D1_RECT_F ToD2D(const RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}
inline D2D1_POINT_2F ToD2D(const PointF& p) noexcept {
    return D2D1::Point2F(p.x, p.y);
}

class D2DContext {
public:
    D2DContext() = default;
    ~D2DContext() { Shutdown(); }

    D2DContext(const D2DContext&) = delete;
    D2DContext& operator=(const D2DContext&) = delete;

    // Initialize shared device + swapchain for a window (hwnd can be nullptr for offscreen-only)
    bool Initialize(HWND hwnd, uint32_t width = 0, uint32_t height = 0);
    void Shutdown();

    bool Resize(uint32_t width, uint32_t height);
    bool BeginDraw();
    // Returns false if device was lost and needs recreation
    bool EndDraw(bool vsync = true);

    bool IsValid() const noexcept { return d2dCtx_ != nullptr; }
    uint64_t DeviceGeneration() const noexcept { return deviceGeneration_; }
    uint32_t Width() const noexcept { return width_; }
    uint32_t Height() const noexcept { return height_; }
    HWND Hwnd() const noexcept { return hwnd_; }

    ID3D11Device* D3DDevice() const noexcept { return d3dDevice_.Get(); }
    ID3D11DeviceContext* D3DContext() const noexcept { return d3dCtx_.Get(); }
    ID2D1Factory6* D2DFactory() const noexcept { return d2dFactory_.Get(); }
    ID2D1Device5* D2DDevice() const noexcept { return d2dDevice_.Get(); }
    ID2D1DeviceContext5* DC() const noexcept { return d2dCtx_.Get(); }
    IDWriteFactory* DWrite() const noexcept { return dwrite_.Get(); }
    ID2D1SolidColorBrush* SolidBrush(const ColorF& c);
    ID2D1StrokeStyle* RoundSolidStroke();
    ID2D1StrokeStyle* RoundDashedStroke();
    ID2D1StrokeStyle* LassoDashedStroke();

    ComPtr<IDWriteTextFormat> CreateTextFormat(
        float fontSizePx,
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT palign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        const wchar_t* family = L"Segoe UI");

    IDWriteTextFormat* GetCachedTextFormat(
        float fontSizePx,
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT palign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        bool ellipsis = false,
        const wchar_t* family = L"Segoe UI");

    ComPtr<ID2D1Bitmap1> CreateBitmapFromPixels(const PixelBuffer& pb);

    // GPU offscreen render into BGRA32 straight-alpha PixelBuffer
    bool RenderOffscreen(
        int width, int height,
        const std::function<void(ID2D1DeviceContext5*)>& drawFn,
        PixelBuffer& outStraightAlpha);

    // Copy current swapchain backbuffer (must be called right before Present via RequestNextFrameCapture)
    bool CaptureBackBuffer(PixelBuffer& outStraightAlpha);
    void SetNextFrameCaptureTarget(PixelBuffer* outTarget) noexcept { nextCaptureTarget_ = outTarget; }

    void DrawTextSimple(
        std::wstring_view text,
        const RectF& rect,
        float fontSizePx,
        const ColorF& color,
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT palign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        bool ellipsis = true);

    PointF MeasureText(std::wstring_view text, float fontSizePx, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, float maxWidth = 10000.0f);

private:
    bool CreateDeviceResources();
    bool CreateSwapChainResources(uint32_t width, uint32_t height);
    void ReleaseSwapChainTarget();

    struct TextFormatCacheEntry {
        int sizeQuarterPx = 0;
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;
        DWRITE_PARAGRAPH_ALIGNMENT palign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
        bool ellipsis = false;
        std::wstring family;
        ComPtr<IDWriteTextFormat> format;
    };

    HWND hwnd_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint64_t deviceGeneration_ = 0;

    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dCtx_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Factory6> d2dFactory_;
    ComPtr<ID2D1Device5> d2dDevice_;
    ComPtr<ID2D1DeviceContext5> d2dCtx_;
    ComPtr<ID2D1Bitmap1> targetBitmap_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1SolidColorBrush> solidBrush_;
    ComPtr<ID2D1StrokeStyle> roundSolidStroke_;
    ComPtr<ID2D1StrokeStyle> roundDashedStroke_;
    ComPtr<ID2D1StrokeStyle> lassoDashedStroke_;
    std::vector<TextFormatCacheEntry> textFormatCache_;
    PixelBuffer* nextCaptureTarget_ = nullptr;
};

} // namespace lite
