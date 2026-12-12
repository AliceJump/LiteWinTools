#include "core/D2DContext.h"
#include <d2d1helper.h>

namespace lite {

bool D2DContext::Initialize(HWND hwnd, uint32_t width, uint32_t height) {
    Shutdown();
    hwnd_ = hwnd;
    if (!CreateDeviceResources()) return false;
    if (hwnd_) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        uint32_t w = width > 0 ? width : static_cast<uint32_t>(std::max<LONG>(1, rc.right - rc.left));
        uint32_t h = height > 0 ? height : static_cast<uint32_t>(std::max<LONG>(1, rc.bottom - rc.top));
        if (!CreateSwapChainResources(w, h)) return false;
    }
    return true;
}

void D2DContext::Shutdown() {
    textFormatCache_.clear();
    roundSolidStroke_.Reset();
    roundDashedStroke_.Reset();
    lassoDashedStroke_.Reset();
    solidBrush_.Reset();
    ReleaseSwapChainTarget();
    swapChain_.Reset();
    d2dCtx_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dwrite_.Reset();
    if (d3dCtx_) {
        d3dCtx_->ClearState();
        d3dCtx_->Flush();
    }
    d3dCtx_.Reset();
    d3dDevice_.Reset();
    width_ = height_ = 0;
    hwnd_ = nullptr;
}

bool D2DContext::CreateDeviceResources() {
    D2D1_FACTORY_OPTIONS opts{};
    HRESULT hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory6),
        &opts,
        d2dFactory_.PutVoid());
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) return false;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL chosen{};

    // Ultra-low-memory strategy:
    // Vendor GPU drivers (Intel igc64.dll 63MB + igd10um64xe.dll 25MB + JIT heap ~70MB,
    // or NVIDIA nvwgf2umx.dll ~80MB) bloat any D3D11 desktop app to 110-150 MB private RAM!
    // Windows WARP (AVX2 vectorized D3D11/D2D1.3 engine) supports ALL D2D1.3 Effects, SVG,
    // and DXGI Flip-Model SwapChains at silky desktop FPS while slashing private RAM by ~70%!
    // Users can still opt into hardware GPU via LITE_USE_HW_GPU=1 if desired.
    wchar_t hwEnv[8]{};
    bool preferHw = (GetEnvironmentVariableW(L"LITE_USE_HW_GPU", hwEnv, 8) > 0 && hwEnv[0] == L'1');

    if (preferHw) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
            d3dDevice_.ReleaseAndGetAddressOf(), &chosen, d3dCtx_.ReleaseAndGetAddressOf());
    } else {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
            d3dDevice_.ReleaseAndGetAddressOf(), &chosen, d3dCtx_.ReleaseAndGetAddressOf());
    }
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, preferHw ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
            d3dDevice_.ReleaseAndGetAddressOf(), &chosen, d3dCtx_.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3dDevice_.As(dxgiDevice))) return false;

    hr = d2dFactory_->CreateDevice(dxgiDevice.Get(), d2dDevice_.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2dCtx_.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    d2dCtx_->SetDpi(96.0f, 96.0f);
    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2dCtx_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    ++deviceGeneration_;
    return true;
}

void D2DContext::ReleaseSwapChainTarget() {
    if (d2dCtx_) d2dCtx_->SetTarget(nullptr);
    targetBitmap_.Reset();
}

bool D2DContext::CreateSwapChainResources(uint32_t width, uint32_t height) {
    if (!hwnd_ || !d3dDevice_ || !d2dCtx_) return false;
    width = std::max(1u, width);
    height = std::max(1u, height);

    if (!swapChain_) {
        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(d3dDevice_.As(dxgiDevice))) return false;
        if (FAILED(dxgiDevice->GetAdapter(adapter.ReleaseAndGetAddressOf()))) return false;
        if (FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), factory.PutVoid()))) return false;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

        HRESULT hr = factory->CreateSwapChainForHwnd(
            d3dDevice_.Get(), hwnd_, &desc, nullptr, nullptr, swapChain_.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return false;

        factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    } else {
        ReleaseSwapChainTarget();
        HRESULT hr = swapChain_->ResizeBuffers(2, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGISurface> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, __uuidof(IDXGISurface), backBuffer.PutVoid()))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);

    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(backBuffer.Get(), &bp, targetBitmap_.ReleaseAndGetAddressOf())))
        return false;

    d2dCtx_->SetTarget(targetBitmap_.Get());
    width_ = width;
    height_ = height;
    return true;
}

bool D2DContext::Resize(uint32_t width, uint32_t height) {
    if (!hwnd_ || width == 0 || height == 0) return true;
    if (width == width_ && height == height_ && targetBitmap_) return true;
    if (!d2dCtx_) return Initialize(hwnd_, width, height);
    if (!CreateSwapChainResources(width, height)) {
        return Initialize(hwnd_, width, height);
    }
    return true;
}

bool D2DContext::BeginDraw() {
    if (!d2dCtx_ || !targetBitmap_) return false;
    d2dCtx_->SetTarget(targetBitmap_.Get());
    d2dCtx_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dCtx_->BeginDraw();
    return true;
}

bool D2DContext::CaptureBackBuffer(PixelBuffer& outStraightAlpha) {
    if (!swapChain_ || !d3dDevice_ || !d3dCtx_ || width_ == 0 || height_ == 0) return false;
    ComPtr<ID3D11Texture2D> backTex;
    if (FAILED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), backTex.PutVoid()))) return false;
    D3D11_TEXTURE2D_DESC td{};
    backTex->GetDesc(&td);
    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(d3dDevice_->CreateTexture2D(&sd, nullptr, staging.ReleaseAndGetAddressOf()))) return false;
    d3dCtx_->CopyResource(staging.Get(), backTex.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dCtx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    outStraightAlpha.Allocate(static_cast<int>(td.Width), static_cast<int>(td.Height), false);
    for (UINT y = 0; y < td.Height; ++y) {
        const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
        uint8_t* dstRow = outStraightAlpha.Row(static_cast<int>(y));
        std::memcpy(dstRow, srcRow, static_cast<size_t>(td.Width) * 4);
        for (UINT x = 0; x < td.Width; ++x) dstRow[x * 4 + 3] = 255;
    }
    d3dCtx_->Unmap(staging.Get(), 0);
    return true;
}

bool D2DContext::EndDraw(bool vsync) {
    if (!d2dCtx_ || !swapChain_) return false;
    HRESULT hr = d2dCtx_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        Initialize(hwnd_, width_, height_);
        return false;
    }
    if (nextCaptureTarget_) {
        CaptureBackBuffer(*nextCaptureTarget_);
        nextCaptureTarget_ = nullptr;
    }
    // Flip-model swapchains are already vsync-composited by Win11 DWM;
    // using SyncInterval=0 avoids blocking the UI message loop when display is off/locked.
    (void)vsync;
    hr = swapChain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Initialize(hwnd_, width_, height_);
        return false;
    }
    return SUCCEEDED(hr);
}

ID2D1SolidColorBrush* D2DContext::SolidBrush(const ColorF& c) {
    if (!d2dCtx_) return nullptr;
    if (!solidBrush_) {
        d2dCtx_->CreateSolidColorBrush(ToD2D(c), solidBrush_.ReleaseAndGetAddressOf());
    } else {
        solidBrush_->SetColor(ToD2D(c));
    }
    return solidBrush_.Get();
}

ID2D1StrokeStyle* D2DContext::RoundSolidStroke() {
    if (!d2dFactory_) return nullptr;
    if (!roundSolidStroke_) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
        d2dFactory_->CreateStrokeStyle(props, nullptr, 0, roundSolidStroke_.ReleaseAndGetAddressOf());
    }
    return roundSolidStroke_.Get();
}

ID2D1StrokeStyle* D2DContext::RoundDashedStroke() {
    if (!d2dFactory_) return nullptr;
    if (!roundDashedStroke_) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
        float dashes[] = { 2.2f, 2.2f };
        d2dFactory_->CreateStrokeStyle(props, dashes, 2, roundDashedStroke_.ReleaseAndGetAddressOf());
    }
    return roundDashedStroke_.Get();
}

ID2D1StrokeStyle* D2DContext::LassoDashedStroke() {
    if (!d2dFactory_) return nullptr;
    if (!lassoDashedStroke_) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
        float dashes[] = { 3.0f, 3.0f };
        d2dFactory_->CreateStrokeStyle(props, dashes, 2, lassoDashedStroke_.ReleaseAndGetAddressOf());
    }
    return lassoDashedStroke_.Get();
}

ComPtr<IDWriteTextFormat> D2DContext::CreateTextFormat(
    float fontSizePx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT align,
    DWRITE_PARAGRAPH_ALIGNMENT palign,
    const wchar_t* family) {
    ComPtr<IDWriteTextFormat> fmt;
    if (!dwrite_) return fmt;
    dwrite_->CreateTextFormat(
        family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        fontSizePx, L"zh-CN", fmt.ReleaseAndGetAddressOf());
    if (fmt) {
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(palign);
    }
    return fmt;
}

IDWriteTextFormat* D2DContext::GetCachedTextFormat(
    float fontSizePx,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT align,
    DWRITE_PARAGRAPH_ALIGNMENT palign,
    bool ellipsis,
    const wchar_t* family) {
    if (!dwrite_) return nullptr;
    int szKey = std::max(4, static_cast<int>(std::lround(fontSizePx * 4.0f)));
    const wchar_t* fam = (family && *family) ? family : L"Segoe UI";
    for (auto& e : textFormatCache_) {
        if (e.sizeQuarterPx == szKey && e.weight == weight && e.align == align &&
            e.palign == palign && e.ellipsis == ellipsis && e.family == fam) {
            return e.format.Get();
        }
    }
    auto fmt = CreateTextFormat(static_cast<float>(szKey) * 0.25f, weight, align, palign, fam);
    if (!fmt) return nullptr;
    if (ellipsis) {
        DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        ComPtr<IDWriteInlineObject> ellip;
        dwrite_->CreateEllipsisTrimmingSign(fmt.Get(), ellip.ReleaseAndGetAddressOf());
        fmt->SetTrimming(&trim, ellip.Get());
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (textFormatCache_.size() >= 64) {
        textFormatCache_.erase(textFormatCache_.begin());
    }
    IDWriteTextFormat* raw = fmt.Get();
    textFormatCache_.push_back({ szKey, weight, align, palign, ellipsis, fam, std::move(fmt) });
    return raw;
}

ComPtr<ID2D1Bitmap1> D2DContext::CreateBitmapFromPixels(const PixelBuffer& pb) {
    ComPtr<ID2D1Bitmap1> bmp;
    if (!d2dCtx_ || !pb.Valid()) return bmp;

    const PixelBuffer* src = &pb;
    PixelBuffer temp;
    if (!pb.premultiplied) {
        temp = pb;
        temp.ConvertToPremultiplied();
        src = &temp;
    }

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    d2dCtx_->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(src->width), static_cast<UINT32>(src->height)),
        src->pixels.data(),
        static_cast<UINT32>(src->stride),
        &bp,
        bmp.ReleaseAndGetAddressOf());
    return bmp;
}

bool D2DContext::RenderOffscreen(
    int width, int height,
    const std::function<void(ID2D1DeviceContext5*)>& drawFn,
    PixelBuffer& outStraightAlpha) {
    if (width <= 0 || height <= 0 || !d3dDevice_ || !d2dCtx_) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    ComPtr<ID3D11Texture2D> gpuTex;
    if (FAILED(d3dDevice_->CreateTexture2D(&td, nullptr, gpuTex.ReleaseAndGetAddressOf()))) return false;

    ComPtr<IDXGISurface> surface;
    if (FAILED(gpuTex.As(surface))) return false;

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ComPtr<ID2D1Bitmap1> rtBmp;
    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, rtBmp.ReleaseAndGetAddressOf())))
        return false;

    ComPtr<ID2D1Image> prevTarget;
    d2dCtx_->GetTarget(prevTarget.ReleaseAndGetAddressOf());
    d2dCtx_->SetTarget(rtBmp.Get());
    d2dCtx_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));
    drawFn(d2dCtx_.Get());
    HRESULT hr = d2dCtx_->EndDraw();
    d2dCtx_->SetTarget(prevTarget.Get());
    if (FAILED(hr)) return false;

    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(d3dDevice_->CreateTexture2D(&sd, nullptr, staging.ReleaseAndGetAddressOf()))) return false;

    d3dCtx_->CopyResource(staging.Get(), gpuTex.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dCtx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    PixelBuffer premul;
    premul.Allocate(width, height, true);
    for (int y = 0; y < height; ++y) {
        const uint8_t* srcRow = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
        std::memcpy(premul.Row(y), srcRow, static_cast<size_t>(width) * 4);
    }
    d3dCtx_->Unmap(staging.Get(), 0);

    outStraightAlpha = premul.ToStraightAlphaCopy();
    return true;
}

void D2DContext::DrawTextSimple(
    std::wstring_view text,
    const RectF& rect,
    float fontSizePx,
    const ColorF& color,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT align,
    DWRITE_PARAGRAPH_ALIGNMENT palign,
    bool ellipsis) {
    if (!d2dCtx_ || text.empty()) return;
    auto* fmt = GetCachedTextFormat(fontSizePx, weight, align, palign, ellipsis);
    if (!fmt) return;
    d2dCtx_->DrawText(
        text.data(), static_cast<UINT32>(text.size()),
        fmt, ToD2D(rect), SolidBrush(color),
        D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

PointF D2DContext::MeasureText(std::wstring_view text, float fontSizePx, DWRITE_FONT_WEIGHT weight, float maxWidth) {
    if (!dwrite_ || text.empty()) return { 0.0f, fontSizePx };
    auto* fmt = GetCachedTextFormat(fontSizePx, weight, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (!fmt) return { 0.0f, fontSizePx };
    ComPtr<IDWriteTextLayout> layout;
    dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, maxWidth, 10000.0f, layout.ReleaseAndGetAddressOf());
    if (!layout) return { 0.0f, fontSizePx };
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    return { tm.widthIncludingTrailingWhitespace, tm.height };
}

} // namespace lite
