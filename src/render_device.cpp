// 必须在包含 Direct2D 效果头文件前包含 initguid.h，确保 MinGW/MSVC 下效果 CLSID 定义可用
#include <initguid.h>
#include "render_device.hpp"

#include <algorithm>
#include <vector>

namespace gd {

bool IsSystemLightTheme() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return true;
    }
    DWORD val = 1;
    DWORD sz = sizeof(val);
    LONG rc = RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, nullptr,
                               reinterpret_cast<LPBYTE>(&val), &sz);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS) return true;
    return val != 0;
}

GlassPalette GetGlassPalette(int variant) {
    GlassPalette p;
    p.lightTheme = IsSystemLightTheme();

    if (p.lightTheme) {
        if (variant == 0) {
            // 高级光学液态玻璃 Dock 胶囊：高饱和度通透折射 + 极轻盈珍珠水晶纱 + 柔和轮廓光
            p.glassTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.24f);
            p.glassBottom = D2D1::ColorF(0.93f, 0.96f, 1.00f, 0.16f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.28f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.84f);
            p.rimMid = D2D1::ColorF(0.86f, 0.94f, 1.00f, 0.24f);
            p.rimBottom = D2D1::ColorF(0.92f, 0.96f, 1.00f, 0.50f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.22f);
            p.backdropOpacity = 0.56f;
            p.noiseOpacity = 0.012f;
        } else if (variant == 1) {
            // 控制中心 / 资源库卡片：高级水晶磨砂方块（通透光感与柔和景深层次）
            p.glassTop = D2D1::ColorF(0.98f, 0.99f, 1.00f, 0.26f);
            p.glassBottom = D2D1::ColorF(0.86f, 0.91f, 0.98f, 0.22f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.22f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.78f);
            p.rimMid = D2D1::ColorF(0.88f, 0.94f, 1.00f, 0.22f);
            p.rimBottom = D2D1::ColorF(0.86f, 0.92f, 1.00f, 0.44f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.18f);
            p.backdropOpacity = 0.62f;
            p.noiseOpacity = 0.012f;
        } else {
            // 文件夹二级浮层 / 搜索框 / 更新弹窗 / Tooltip：深邃烟晶光学玻璃（高通透兼备文字锐利对比）
            p.glassTop = D2D1::ColorF(0.16f, 0.20f, 0.28f, 0.60f);
            p.glassBottom = D2D1::ColorF(0.09f, 0.12f, 0.18f, 0.72f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.20f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.74f);
            p.rimMid = D2D1::ColorF(0.88f, 0.94f, 1.00f, 0.22f);
            p.rimBottom = D2D1::ColorF(0.86f, 0.92f, 1.00f, 0.42f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.16f);
            p.backdropOpacity = 0.42f;
            p.noiseOpacity = 0.012f;
        }
    } else {
        if (variant == 0) {
            p.glassTop = D2D1::ColorF(0.22f, 0.26f, 0.34f, 0.42f);
            p.glassBottom = D2D1::ColorF(0.09f, 0.12f, 0.18f, 0.54f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.22f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.72f);
            p.rimMid = D2D1::ColorF(0.84f, 0.92f, 1.00f, 0.20f);
            p.rimBottom = D2D1::ColorF(0.80f, 0.88f, 1.00f, 0.38f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.14f);
            p.backdropOpacity = 0.50f;
            p.noiseOpacity = 0.012f;
        } else if (variant == 1) {
            p.glassTop = D2D1::ColorF(0.26f, 0.30f, 0.40f, 0.34f);
            p.glassBottom = D2D1::ColorF(0.11f, 0.14f, 0.21f, 0.46f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.18f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.56f);
            p.rimMid = D2D1::ColorF(0.84f, 0.92f, 1.00f, 0.18f);
            p.rimBottom = D2D1::ColorF(0.78f, 0.86f, 1.00f, 0.32f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.12f);
            p.backdropOpacity = 0.50f;
            p.noiseOpacity = 0.012f;
        } else {
            p.glassTop = D2D1::ColorF(0.14f, 0.17f, 0.24f, 0.66f);
            p.glassBottom = D2D1::ColorF(0.08f, 0.10f, 0.16f, 0.76f);
            p.sheenTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.18f);
            p.rimTop = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.60f);
            p.rimMid = D2D1::ColorF(0.86f, 0.93f, 1.00f, 0.20f);
            p.rimBottom = D2D1::ColorF(0.80f, 0.88f, 1.00f, 0.34f);
            p.innerRim = D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.12f);
            p.backdropOpacity = 0.44f;
            p.noiseOpacity = 0.012f;
        }
    }
    return p;
}

RenderDevice::~RenderDevice() {
    Shutdown();
}

bool RenderDevice::Initialize() {
    Shutdown();

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    static const D3D_FEATURE_LEVEL kLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        kLevels,
        static_cast<UINT>(std::size(kLevels)),
        D3D11_SDK_VERSION,
        d3dDevice_.GetAddressOf(),
        nullptr,
        d3dContext_.GetAddressOf());

    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            kLevels,
            static_cast<UINT>(std::size(kLevels)),
            D3D11_SDK_VERSION,
            d3dDevice_.GetAddressOf(),
            nullptr,
            d3dContext_.GetAddressOf());
    }
    if (FAILED(hr) || !d3dDevice_) return false;

    if (FAILED(d3dDevice_.As(&dxgiDevice_)) || !dxgiDevice_) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice_->GetAdapter(adapter.GetAddressOf())) || !adapter) return false;

    if (FAILED(adapter->GetParent(IID_PPV_ARGS(dxgiFactory_.GetAddressOf()))) || !dxgiFactory_) {
        return false;
    }

    D2D1_FACTORY_OPTIONS opts{};
    hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory1),
        &opts,
        reinterpret_cast<void**>(d2dFactory_.GetAddressOf()));
    if (FAILED(hr) || !d2dFactory_) return false;

    hr = d2dFactory_->CreateDevice(dxgiDevice_.Get(), d2dDevice_.GetAddressOf());
    if (FAILED(hr) || !d2dDevice_) return false;

    hr = DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(dcompDevice_.GetAddressOf()));
    if (FAILED(hr) || !dcompDevice_) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwriteFactory_.GetAddressOf()));
    if (FAILED(hr) || !dwriteFactory_) return false;

    hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(wicFactory_.GetAddressOf()));
    if (FAILED(hr) || !wicFactory_) return false;

    return true;
}

void RenderDevice::Shutdown() {
    wicFactory_.Reset();
    dwriteFactory_.Reset();
    dcompDevice_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgiFactory_.Reset();
    dxgiDevice_.Reset();
    d3dContext_.Reset();
    d3dDevice_.Reset();
}

bool RenderDevice::Recreate() {
    Shutdown();
    return Initialize();
}

void RenderDevice::TrimMemory() {
    if (dxgiDevice_) {
        ComPtr<IDXGIDevice3> dxgi3;
        if (SUCCEEDED(dxgiDevice_.As(&dxgi3)) && dxgi3) {
            dxgi3->Trim();
        }
    }
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

CompositionSurface::~CompositionSurface() {
    Shutdown();
}

bool CompositionSurface::Initialize(RenderDevice& device, HWND hwnd, UINT widthPx, UINT heightPx, float dpi) {
    Shutdown();
    if (!device.IsValid() || !hwnd) return false;

    device_ = &device;
    hwnd_ = hwnd;
    widthPx_ = std::max(widthPx, 1u);
    heightPx_ = std::max(heightPx, 1u);
    dpi_ = dpi > 0.0f ? dpi : 96.0f;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = widthPx_;
    desc.Height = heightPx_;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    HRESULT hr = device_->DxgiFactory()->CreateSwapChainForComposition(
        device_->D3DDevice(),
        &desc,
        nullptr,
        swapChain_.GetAddressOf());
    if (FAILED(hr) || !swapChain_) return false;

    hr = device_->D2DDevice()->CreateDeviceContext(
        D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
        d2dContext_.GetAddressOf());
    if (FAILED(hr) || !d2dContext_) return false;

    if (!CreateTargetBitmap()) return false;

    hr = device_->DCompDevice()->CreateTargetForHwnd(hwnd_, TRUE, dcompTarget_.GetAddressOf());
    if (FAILED(hr) || !dcompTarget_) return false;

    hr = device_->DCompDevice()->CreateVisual(dcompVisual_.GetAddressOf());
    if (FAILED(hr) || !dcompVisual_) return false;

    hr = dcompVisual_->SetContent(swapChain_.Get());
    if (FAILED(hr)) return false;

    hr = dcompTarget_->SetRoot(dcompVisual_.Get());
    if (FAILED(hr)) return false;

    hr = device_->DCompDevice()->Commit();
    if (FAILED(hr)) return false;

    return true;
}

void CompositionSurface::Shutdown() {
    if (d2dContext_) {
        d2dContext_->SetTarget(nullptr);
    }
    targetBitmap_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    d2dContext_.Reset();
    swapChain_.Reset();
    device_ = nullptr;
    hwnd_ = nullptr;
}

bool CompositionSurface::CreateTargetBitmap() {
    if (!swapChain_ || !d2dContext_) return false;
    d2dContext_->SetTarget(nullptr);
    targetBitmap_.Reset();

    ComPtr<IDXGISurface> dxgiSurface;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(dxgiSurface.GetAddressOf()));
    if (FAILED(hr) || !dxgiSurface) return false;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi_,
        dpi_);

    hr = d2dContext_->CreateBitmapFromDxgiSurface(dxgiSurface.Get(), &props, targetBitmap_.GetAddressOf());
    if (FAILED(hr) || !targetBitmap_) return false;

    d2dContext_->SetTarget(targetBitmap_.Get());
    d2dContext_->SetDpi(dpi_, dpi_);
    return true;
}

bool CompositionSurface::Resize(UINT widthPx, UINT heightPx, float dpi) {
    UINT w = std::max(widthPx, 1u);
    UINT h = std::max(heightPx, 1u);
    float d = dpi > 0.0f ? dpi : 96.0f;

    if (!swapChain_ || !d2dContext_) return false;
    if (w == widthPx_ && h == heightPx_) {
        if (d != dpi_) {
            dpi_ = d;
            return CreateTargetBitmap();
        }
        return true;
    }

    widthPx_ = w;
    heightPx_ = h;
    dpi_ = d;

    d2dContext_->SetTarget(nullptr);
    targetBitmap_.Reset();

    HRESULT hr = swapChain_->ResizeBuffers(0, widthPx_, heightPx_, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) return false;

    return CreateTargetBitmap();
}

ID2D1DeviceContext* CompositionSurface::BeginDraw() {
    if (!d2dContext_ || !targetBitmap_) return nullptr;
    d2dContext_->SetTarget(targetBitmap_.Get());
    d2dContext_->SetDpi(dpi_, dpi_);
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return d2dContext_.Get();
}

HRESULT CompositionSurface::EndDrawAndPresent() {
    if (!d2dContext_ || !swapChain_ || !device_) return E_FAIL;
    HRESULT hr = d2dContext_->EndDraw();
    if (FAILED(hr)) return hr;

    hr = swapChain_->Present(1, 0);
    if (FAILED(hr)) return hr;

    if (device_->DCompDevice()) {
        hr = device_->DCompDevice()->Commit();
    }
    return hr;
}

ComPtr<ID2D1Bitmap1> LoadWallpaperBitmap(ID2D1DeviceContext* ctx, IWICImagingFactory* wic,
                                         UINT targetWidthPx, UINT targetHeightPx) {
    if (!ctx || !wic || targetWidthPx == 0 || targetHeightPx == 0) return nullptr;

    wchar_t wpPath[MAX_PATH * 2] = {};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH * 2, wpPath, 0) || wpPath[0] == L'\0') {
        return nullptr;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(wpPath, nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) || !decoder) {
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || !frame) return nullptr;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) return nullptr;

    double scaleX = static_cast<double>(targetWidthPx) / static_cast<double>(srcW);
    double scaleY = static_cast<double>(targetHeightPx) / static_cast<double>(srcH);
    double scale = std::max(scaleX, scaleY);
    UINT scaledW = std::max(1u, static_cast<UINT>(srcW * scale + 0.5));
    UINT scaledH = std::max(1u, static_cast<UINT>(srcH * scale + 0.5));

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())) || !scaler) return nullptr;
    if (FAILED(scaler->Initialize(frame.Get(), scaledW, scaledH, WICBitmapInterpolationModeFant))) return nullptr;

    ComPtr<IWICBitmapClipper> clipper;
    if (FAILED(wic->CreateBitmapClipper(clipper.GetAddressOf())) || !clipper) return nullptr;
    WICRect crop{};
    crop.X = static_cast<INT>((scaledW > targetWidthPx) ? (scaledW - targetWidthPx) / 2 : 0);
    crop.Y = static_cast<INT>((scaledH > targetHeightPx) ? (scaledH - targetHeightPx) / 2 : 0);
    crop.Width = static_cast<INT>(std::min(targetWidthPx, scaledW));
    crop.Height = static_cast<INT>(std::min(targetHeightPx, scaledH));
    if (FAILED(clipper->Initialize(scaler.Get(), &crop))) return nullptr;

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.GetAddressOf())) || !conv) return nullptr;
    if (FAILED(conv->Initialize(clipper.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    float dpiX = 96.0f, dpiY = 96.0f;
    ctx->GetDpi(&dpiX, &dpiY);

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpiX,
        dpiY);

    ComPtr<ID2D1Bitmap1> outBmp;
    if (FAILED(ctx->CreateBitmapFromWicBitmap(conv.Get(), &props, outBmp.GetAddressOf()))) {
        return nullptr;
    }
    return outBmp;
}

ComPtr<ID2D1Bitmap1> CaptureScreenOrWallpaperBitmap(ID2D1DeviceContext* ctx, IWICImagingFactory* wic,
                                                    const RECT& screenRectPx) {
    if (!ctx) return nullptr;
    int width = static_cast<int>(screenRectPx.right - screenRectPx.left);
    int height = static_cast<int>(screenRectPx.bottom - screenRectPx.top);
    if (width <= 0 || height <= 0) return nullptr;

    int sampleW = std::max(48, width / 6);
    int sampleH = std::max(48, height / 6);
    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = hdcScreen ? CreateCompatibleDC(hdcScreen) : nullptr;
    HBITMAP hbm = (hdcScreen && hdcMem) ? CreateCompatibleBitmap(hdcScreen, sampleW, sampleH) : nullptr;

    ComPtr<ID2D1Bitmap1> result;
    if (hdcScreen && hdcMem && hbm) {
        HGDIOBJ oldObj = SelectObject(hdcMem, hbm);
        SetStretchBltMode(hdcMem, HALFTONE);
        BOOL copied = StretchBlt(hdcMem, 0, 0, sampleW, sampleH,
                                 hdcScreen, screenRectPx.left, screenRectPx.top, width, height, SRCCOPY);
        SelectObject(hdcMem, oldObj);

        if (copied) {
            std::vector<uint8_t> pixels(static_cast<size_t>(sampleW) * sampleH * 4);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = sampleW;
            bmi.bmiHeader.biHeight = -sampleH;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            if (GetDIBits(hdcMem, hbm, 0, static_cast<UINT>(sampleH), pixels.data(), &bmi, DIB_RGB_COLORS) > 0) {
                for (size_t i = 3; i < pixels.size(); i += 4) {
                    pixels[i] = 255;
                }
                float dpiX = 96.0f, dpiY = 96.0f;
                ctx->GetDpi(&dpiX, &dpiY);
                D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    dpiX,
                    dpiY);
                ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT>(sampleW), static_cast<UINT>(sampleH)),
                                  pixels.data(), static_cast<UINT>(sampleW * 4), &props,
                                  result.GetAddressOf());
            }
        }
    }

    if (hbm) DeleteObject(hbm);
    if (hdcMem) DeleteDC(hdcMem);
    if (hdcScreen) ReleaseDC(nullptr, hdcScreen);

    if (!result && wic) {
        result = LoadWallpaperBitmap(ctx, wic, static_cast<UINT>(sampleW), static_cast<UINT>(sampleH));
    }
    return result;
}

ComPtr<ID2D1Bitmap1> CreateBlurredBitmap(ID2D1DeviceContext* ctx, ID2D1Bitmap1* source,
                                         float stdDevDip, float saturation) {
    if (!ctx || !source) return nullptr;

    D2D1_SIZE_U pxSize = source->GetPixelSize();
    if (pxSize.width == 0 || pxSize.height == 0) return nullptr;

    float dpiX = 96.0f, dpiY = 96.0f;
    source->GetDpi(&dpiX, &dpiY);

    D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpiX,
        dpiY);

    ComPtr<ID2D1Bitmap1> blurred;
    if (FAILED(ctx->CreateBitmap(pxSize, nullptr, 0, &targetProps, blurred.GetAddressOf())) || !blurred) {
        return nullptr;
    }

    ComPtr<ID2D1Effect> blurEffect;
    if (FAILED(ctx->CreateEffect(CLSID_D2D1GaussianBlur, blurEffect.GetAddressOf())) || !blurEffect) {
        return nullptr;
    }

    // 串联 Saturation 提升底层壁纸色彩鲜活度，避免高斯模糊后发灰发闷
    ComPtr<ID2D1Effect> satEffect;
    if (std::abs(saturation - 1.0f) > 0.01f &&
        SUCCEEDED(ctx->CreateEffect(CLSID_D2D1Saturation, satEffect.GetAddressOf())) && satEffect) {
        satEffect->SetInput(0, source);
        // 属性 0 对应 Windows SDK 的 D2D1_SATURATION_PROP_SATURATION
        satEffect->SetValue(0u, saturation);
        blurEffect->SetInputEffect(0, satEffect.Get());
    } else {
        blurEffect->SetInput(0, source);
    }

    blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, stdDevDip);
    blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

    ComPtr<ID2D1Image> prevTarget;
    ctx->GetTarget(prevTarget.GetAddressOf());
    float oldDpiX = 96.0f, oldDpiY = 96.0f;
    ctx->GetDpi(&oldDpiX, &oldDpiY);

    ctx->SetTarget(blurred.Get());
    ctx->SetDpi(dpiX, dpiY);
    ctx->BeginDraw();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    ctx->DrawImage(blurEffect.Get());
    HRESULT hr = ctx->EndDraw();

    ctx->SetTarget(prevTarget.Get());
    ctx->SetDpi(oldDpiX, oldDpiY);

    if (FAILED(hr)) return nullptr;
    return blurred;
}

ComPtr<ID2D1BitmapBrush> CreateNoiseBrush(ID2D1DeviceContext* ctx, float opacity) {
    if (!ctx) return nullptr;
    constexpr UINT kSize = 64;
    std::vector<uint8_t> pixels(static_cast<size_t>(kSize) * kSize * 4);

    // 确定性 LCG 伪随机生成细腻的黑白单色微颗粒（PBGRA 预乘格式）
    uint32_t seed = 0x5A17C93Du;
    for (size_t i = 0; i < static_cast<size_t>(kSize) * kSize; ++i) {
        seed = seed * 1664525u + 1013904223u;
        uint8_t lum = static_cast<uint8_t>((seed >> 24) & 0xFF);
        // 仅保留适中分布的白/灰微粒
        uint8_t a = static_cast<uint8_t>((lum > 128) ? ((lum - 128) * 2) : ((128 - lum) * 2));
        uint8_t val = (lum > 128) ? a : 0;
        pixels[i * 4 + 0] = val;
        pixels[i * 4 + 1] = val;
        pixels[i * 4 + 2] = val;
        pixels[i * 4 + 3] = a;
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ComPtr<ID2D1Bitmap1> noiseBmp;
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(kSize, kSize), pixels.data(), kSize * 4, &props, noiseBmp.GetAddressOf())) ||
        !noiseBmp) {
        return nullptr;
    }

    D2D1_BITMAP_BRUSH_PROPERTIES1 bbp = D2D1::BitmapBrushProperties1(
        D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(opacity);

    ComPtr<ID2D1BitmapBrush1> brush1;
    if (FAILED(ctx->CreateBitmapBrush(noiseBmp.Get(), &bbp, &bp, brush1.GetAddressOf())) || !brush1) {
        return nullptr;
    }
    ComPtr<ID2D1BitmapBrush> brush(brush1.Get());
    return brush;
}

void DrawLiquidGlassPanel(ID2D1Factory1* d2dFactory,
                          ID2D1DeviceContext* ctx,
                          const D2D1_RECT_F& rect,
                          float radius,
                          const GlassPalette& palette,
                          float alpha,
                          ID2D1Bitmap1* backdrop,
                          const D2D1_RECT_F* backdropSrcRect,
                          ID2D1BitmapBrush* noiseBrush,
                          int shadowLayers,
                          float specularFocusX,
                          float specularFocusStrength) {
    if (!d2dFactory || !ctx || alpha <= 0.002f) return;

    float rectW = rect.right - rect.left;
    float rectH = rect.bottom - rect.top;

    // 1. 紧致接触阴影（Contact Shadow）+ 深柔环境悬浮投影（增强漂浮质感）
    if (shadowLayers > 0) {
        D2D1_ROUNDED_RECT contactRR = D2D1::RoundedRect(
            D2D1::RectF(rect.left - 0.5f, rect.top + 1.8f, rect.right + 0.5f, rect.bottom + 3.0f),
            radius + 0.5f, radius + 0.5f);
        ComPtr<ID2D1SolidColorBrush> cBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.01f, 0.02f, 0.06f, 0.18f * alpha), cBrush.GetAddressOf());
        if (cBrush) ctx->FillRoundedRectangle(contactRR, cBrush.Get());
    }
    for (int s = shadowLayers; s >= 1; --s) {
        float t = static_cast<float>(s);
        float expand = t * 2.8f;
        float offsetY = t * 2.0f + 1.5f;
        D2D1_ROUNDED_RECT shRR = D2D1::RoundedRect(
            D2D1::RectF(rect.left - expand, rect.top - expand * 0.16f + offsetY,
                        rect.right + expand, rect.bottom + expand + offsetY),
            radius + expand, radius + expand);
        ComPtr<ID2D1SolidColorBrush> shBrush;
        float shAlpha = (0.095f / (t + 0.35f)) * alpha;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.01f, 0.02f, 0.06f, shAlpha), shBrush.GetAddressOf());
        if (shBrush) ctx->FillRoundedRectangle(shRR, shBrush.Get());
    }

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, radius, radius);
    ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
    if (SUCCEEDED(d2dFactory->CreateRoundedRectangleGeometry(&rr, clipGeom.GetAddressOf())) && clipGeom) {
        D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
            rect,
            clipGeom.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::Matrix3x2F::Identity(),
            alpha);
        ctx->PushLayer(&lp, nullptr);

        // 2a. Vibrancy 模糊底纹（若有）
        if (backdrop && palette.backdropOpacity > 0.001f) {
            ctx->DrawBitmap(backdrop, rect, palette.backdropOpacity,
                            D2D1_INTERPOLATION_MODE_LINEAR, backdropSrcRect);
        }

        // 2b. 玻璃基底双色渐变遮罩
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, palette.glassTop},
            {1.0f, palette.glassBottom}
        };
        ComPtr<ID2D1GradientStopCollection> stopCol;
        ComPtr<ID2D1LinearGradientBrush> glassBrush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 2, stopCol.GetAddressOf())) && stopCol) {
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                    D2D1::Point2F(rect.left, rect.bottom)),
                stopCol.Get(), glassBrush.GetAddressOf());
        }
        if (glassBrush) {
            ctx->FillRectangle(rect, glassBrush.Get());
        }

        // 2c. 柔和穹顶透镜反光（椭圆径向渐晕，告别生硬矩形白条）
        {
            float domeCx = rect.left + rectW * 0.42f;
            float domeCy = rect.top + rectH * 0.04f;
            float domeRx = std::max(28.0f, rectW * 0.62f);
            float domeRy = std::max(14.0f, rectH * 0.56f);
            D2D1_GRADIENT_STOP domeStops[3] = {
                {0.00f, palette.sheenTop},
                {0.55f, D2D1::ColorF(1.0f, 1.0f, 1.0f, palette.sheenTop.a * 0.28f)},
                {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> domeCol;
            ComPtr<ID2D1RadialGradientBrush> domeBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(domeStops, 3, domeCol.GetAddressOf())) && domeCol) {
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(domeCx, domeCy), D2D1::Point2F(0, 0), domeRx, domeRy),
                    domeCol.Get(), domeBrush.GetAddressOf());
                if (domeBrush) {
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(domeCx, domeCy), domeRx, domeRy), domeBrush.Get());
                }
            }
        }

        // 2c-1. 胶囊两端全内反射焦散（End-Cap TIR Caustics），模拟厚玻璃端弧内部折光
        if (rectW > rectH * 1.5f) {
            float capR = rectH * 0.72f;
            float capCy = (rect.top + rect.bottom) * 0.5f;
            float causticA = palette.lightTheme ? 0.18f : 0.12f;
            D2D1_GRADIENT_STOP cStops[2] = {
                {0.0f, D2D1::ColorF(0.88f, 0.95f, 1.0f, causticA)},
                {1.0f, D2D1::ColorF(0.88f, 0.95f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> cCol;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(cStops, 2, cCol.GetAddressOf())) && cCol) {
                float leftCx = rect.left + rectH * 0.45f;
                float rightCx = rect.right - rectH * 0.45f;
                ComPtr<ID2D1RadialGradientBrush> lCapBrush, rCapBrush;
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(leftCx, capCy), D2D1::Point2F(0, 0), capR, capR),
                    cCol.Get(), lCapBrush.GetAddressOf());
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(rightCx, capCy), D2D1::Point2F(0, 0), capR, capR),
                    cCol.Get(), rCapBrush.GetAddressOf());
                if (lCapBrush) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(leftCx, capCy), capR, capR), lCapBrush.Get());
                if (rCapBrush) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rightCx, capCy), capR, capR), rCapBrush.Get());
            }
        }

        // 2c-2. 鼠标光标跟随液态高光斑（Interactive Specular Follow）
        if (specularFocusStrength > 0.01f && specularFocusX >= 0.0f) {
            float fx = std::clamp(specularFocusX, rect.left + 16.0f, rect.right - 16.0f);
            float fy = rect.top + rectH * 0.28f;
            float rx = std::min(120.0f, rectW * 0.32f);
            float ry = std::max(14.0f, rectH * 0.75f);
            D2D1_GRADIENT_STOP fStops[2] = {
                {0.0f, D2D1::ColorF(0.96f, 0.99f, 1.0f, 0.26f * specularFocusStrength)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> fCol;
            ComPtr<ID2D1RadialGradientBrush> fBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(fStops, 2, fCol.GetAddressOf())) && fCol) {
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(fx, fy), D2D1::Point2F(0, 0), rx, ry),
                    fCol.Get(), fBrush.GetAddressOf());
                if (fBrush) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fx, fy), rx, ry), fBrush.Get());
            }
        }

        // 2c-3. 底部柔和内折反光带（Bottom Bounce Sheen），增强厚玻璃折射纵深感
        float bounceH = std::min(16.0f, rectH * 0.24f);
        if (bounceH > 1.0f) {
            D2D1_RECT_F bounceR = D2D1::RectF(rect.left, rect.bottom - bounceH, rect.right, rect.bottom);
            float bounceAlpha = palette.lightTheme ? 0.16f : 0.10f;
            D2D1_GRADIENT_STOP bStops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, bounceAlpha)}
            };
            ComPtr<ID2D1GradientStopCollection> bnCol;
            ComPtr<ID2D1LinearGradientBrush> bnBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(bStops, 2, bnCol.GetAddressOf())) && bnCol) {
                ctx->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, bounceR.top),
                                                        D2D1::Point2F(0.0f, bounceR.bottom)),
                    bnCol.Get(), bnBrush.GetAddressOf());
            }
            if (bnBrush) {
                ctx->FillRectangle(bounceR, bnBrush.Get());
            }
        }

        // 2d. 细腻 Acrylic 微颗粒磨砂噪点
        if (noiseBrush) {
            noiseBrush->SetOpacity(palette.noiseOpacity);
            ctx->FillRectangle(rect, noiseBrush);
        }

        ctx->PopLayer();
    }

    // 3. 外部微深度分离描边 + 45° 对角五段式菲涅尔光学棱镜描边
    {
        ComPtr<ID2D1SolidColorBrush> sepBrush;
        D2D1_COLOR_F sepCol = palette.lightTheme
            ? D2D1::ColorF(0.04f, 0.07f, 0.14f, 0.15f * alpha)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.44f * alpha);
        ctx->CreateSolidColorBrush(sepCol, sepBrush.GetAddressOf());
        if (sepBrush) {
            ctx->DrawRoundedRectangle(rr, sepBrush.Get(), 0.75f);
        }

        auto scaleCol = [&](const D2D1_COLOR_F& c, float aMul) {
            return D2D1::ColorF(c.r, c.g, c.b, std::clamp(c.a * aMul * alpha, 0.0f, 1.0f));
        };
        D2D1_GRADIENT_STOP borderStops[5] = {
            {0.00f, scaleCol(palette.rimTop, 0.96f)},
            {0.24f, D2D1::ColorF(0.84f, 0.94f, 1.00f, std::min(1.0f, palette.rimMid.a * 0.95f) * alpha)},
            {0.52f, D2D1::ColorF(1.00f, 1.00f, 1.00f, (palette.lightTheme ? 0.07f : 0.05f) * alpha)},
            {0.78f, D2D1::ColorF(0.92f, 0.89f, 1.00f, std::min(1.0f, palette.rimMid.a * 0.80f) * alpha)},
            {1.00f, scaleCol(palette.rimBottom, 0.92f)}
        };
        ComPtr<ID2D1GradientStopCollection> bCol;
        ComPtr<ID2D1LinearGradientBrush> bBrush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(borderStops, 5, bCol.GetAddressOf())) && bCol) {
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                    D2D1::Point2F(rect.right, rect.bottom)),
                bCol.Get(), bBrush.GetAddressOf());
        }
        if (bBrush) {
            ctx->DrawRoundedRectangle(rr, bBrush.Get(), 1.05f);
        }
    }

    // 3.5 光标所在水平位置的顶部亮唇高光（沿玻璃顶边局部提亮）
    if (specularFocusStrength > 0.01f && specularFocusX >= 0.0f && rectW > 48.0f) {
        float fx = std::clamp(specularFocusX, rect.left + 20.0f, rect.right - 20.0f);
        float span = std::min(76.0f, rectW * 0.28f);
        float x0 = std::max(rect.left + radius * 0.4f, fx - span);
        float x1 = std::min(rect.right - radius * 0.4f, fx + span);
        if (x1 > x0 + 8.0f) {
            float yLine = rect.top + 0.6f;
            D2D1_GRADIENT_STOP lipStops[3] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
                {0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.56f * specularFocusStrength * alpha)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> lCol;
            ComPtr<ID2D1LinearGradientBrush> lBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(lipStops, 3, lCol.GetAddressOf())) && lCol) {
                ctx->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, yLine), D2D1::Point2F(x1, yLine)),
                    lCol.Get(), lBrush.GetAddressOf());
                if (lBrush) ctx->DrawLine(D2D1::Point2F(x0, yLine), D2D1::Point2F(x1, yLine), lBrush.Get(), 1.3f);
            }
        }
    }

    // 4. 柔和微光内倒角（仅顶部与左上微亮，底部消隐，体现 3D 玻璃厚度）
    if (rectW > 12.0f && rectH > 12.0f && palette.innerRim.a > 0.001f) {
        D2D1_ROUNDED_RECT innerRR = D2D1::RoundedRect(
            D2D1::RectF(rect.left + 1.25f, rect.top + 1.25f, rect.right - 1.25f, rect.bottom - 1.25f),
            std::max(1.0f, radius - 1.25f), std::max(1.0f, radius - 1.25f));
        D2D1_GRADIENT_STOP inStops[3] = {
            {0.00f, D2D1::ColorF(palette.innerRim.r, palette.innerRim.g, palette.innerRim.b, palette.innerRim.a * 1.10f * alpha)},
            {0.45f, D2D1::ColorF(palette.innerRim.r, palette.innerRim.g, palette.innerRim.b, palette.innerRim.a * 0.25f * alpha)},
            {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
        };
        ComPtr<ID2D1GradientStopCollection> inCol;
        ComPtr<ID2D1LinearGradientBrush> inBrush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(inStops, 3, inCol.GetAddressOf())) && inCol) {
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                    D2D1::Point2F(rect.left, rect.bottom)),
                inCol.Get(), inBrush.GetAddressOf());
            if (inBrush) ctx->DrawRoundedRectangle(innerRR, inBrush.Get(), 0.75f);
        }
    }
}

void DrawSquircleIcon(ID2D1Factory1* d2dFactory,
                      ID2D1DeviceContext* ctx,
                      ID2D1Bitmap1* bitmap,
                      const D2D1_RECT_F& rect,
                      float radius,
                      bool needsBackingPlate,
                      float opacity,
                      float elevation) {
    if (!d2dFactory || !ctx || opacity <= 0.002f) return;

    // 柔和贴地投影（悬停抬起时阴影更宽更柔）
    float w = rect.right - rect.left;
    if (w >= 26.0f) {
        float shExpand = 1.2f + elevation * 3.2f;
        float shY = 2.0f + elevation * 4.5f;
        D2D1_ROUNDED_RECT shRR = D2D1::RoundedRect(
            D2D1::RectF(rect.left - shExpand * 0.4f, rect.top + shY,
                        rect.right + shExpand * 0.4f, rect.bottom + shY + shExpand * 0.4f),
            radius, radius);
        ComPtr<ID2D1SolidColorBrush> shBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, (0.14f + elevation * 0.08f) * opacity),
                                   shBrush.GetAddressOf());
        if (shBrush) ctx->FillRoundedRectangle(shRR, shBrush.Get());
    }

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, radius, radius);

    ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
    if (FAILED(d2dFactory->CreateRoundedRectangleGeometry(&rr, clipGeom.GetAddressOf())) || !clipGeom) {
        return;
    }

    D2D1_LAYER_PARAMETERS1 layerParams = D2D1::LayerParameters1(
        rect,
        clipGeom.Get(),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::Matrix3x2F::Identity(),
        opacity,
        nullptr,
        D2D1_LAYER_OPTIONS1_NONE);

    ctx->PushLayer(&layerParams, nullptr);

    if (needsBackingPlate || !bitmap) {
        // 温润通透珍珠白背板：柔和浅白到淡雾蓝渐变，保证深色/线条图标在深浅壁纸上皆清晰
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, D2D1::ColorF(0.99f, 0.99f, 1.00f, 0.92f)},
            {1.0f, D2D1::ColorF(0.90f, 0.93f, 0.98f, 0.85f)}
        };
        ComPtr<ID2D1GradientStopCollection> stopCol;
        ComPtr<ID2D1LinearGradientBrush> plateBrush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 2, stopCol.GetAddressOf())) && stopCol) {
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(rect.left, rect.top),
                                                    D2D1::Point2F(rect.left, rect.bottom)),
                stopCol.Get(),
                plateBrush.GetAddressOf());
        }
        if (plateBrush) {
            ctx->FillRectangle(rect, plateBrush.Get());
        } else {
            ComPtr<ID2D1SolidColorBrush> fallback;
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.94f, 0.95f, 0.98f, 0.92f), fallback.GetAddressOf());
            if (fallback) ctx->FillRectangle(rect, fallback.Get());
        }
    }

    if (bitmap) {
        float h = rect.bottom - rect.top;
        float inset = needsBackingPlate ? (w * 0.11f) : 0.0f;
        D2D1_RECT_F imgRect = D2D1::RectF(
            rect.left + inset,
            rect.top + inset,
            rect.right - inset,
            rect.bottom - inset);
        if (imgRect.right > imgRect.left && imgRect.bottom > imgRect.top && h > 0.0f) {
            ctx->DrawBitmap(bitmap, imgRect, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        }
    }

    // 顶部极细微光泽反射提升图标立体感
    D2D1_RECT_F glossRect = D2D1::RectF(rect.left, rect.top, rect.right, rect.top + (rect.bottom - rect.top) * 0.45f);
    D2D1_GRADIENT_STOP gStops[2] = {
        {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)},
        {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)}
    };
    ComPtr<ID2D1GradientStopCollection> gCol;
    ComPtr<ID2D1LinearGradientBrush> gBrush;
    if (SUCCEEDED(ctx->CreateGradientStopCollection(gStops, 2, gCol.GetAddressOf())) && gCol) {
        ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, glossRect.top),
                                                D2D1::Point2F(0, glossRect.bottom)),
            gCol.Get(), gBrush.GetAddressOf());
    }
    if (gBrush) ctx->FillRectangle(glossRect, gBrush.Get());

    ctx->PopLayer();

    // 柔和内高光描边
    ComPtr<ID2D1SolidColorBrush> borderBrush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.22f + elevation * 0.14f) * opacity),
                               borderBrush.GetAddressOf());
    if (borderBrush) {
        ctx->DrawRoundedRectangle(rr, borderBrush.Get(), 0.75f);
    }
}

void DrawTextWithShadow(ID2D1DeviceContext* ctx,
                        const std::wstring& text,
                        IDWriteTextFormat* fmt,
                        const D2D1_RECT_F& rect,
                        const D2D1_COLOR_F& textColor,
                        float shadowAlpha) {
    if (!ctx || !fmt || text.empty() || textColor.a <= 0.002f) return;

    if (shadowAlpha > 0.002f) {
        ComPtr<ID2D1SolidColorBrush> shBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, shadowAlpha * textColor.a),
                                   shBrush.GetAddressOf());
        if (shBrush) {
            D2D1_RECT_F shRect = D2D1::RectF(rect.left, rect.top + 1.0f, rect.right, rect.bottom + 1.0f);
            ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, shRect, shBrush.Get());
        }
    }

    ComPtr<ID2D1SolidColorBrush> fgBrush;
    ctx->CreateSolidColorBrush(textColor, fgBrush.GetAddressOf());
    if (fgBrush) {
        ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, rect, fgBrush.Get());
    }
}

ComPtr<IDWriteTextFormat> CreateTextFormat(IDWriteFactory* dwrite,
                                           float fontSizeDip,
                                           DWRITE_FONT_WEIGHT weight,
                                           DWRITE_TEXT_ALIGNMENT hAlign,
                                           DWRITE_PARAGRAPH_ALIGNMENT vAlign) {
    if (!dwrite) return nullptr;
    ComPtr<IDWriteTextFormat> fmt;
    HRESULT hr = dwrite->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        fontSizeDip,
        L"zh-CN",
        fmt.GetAddressOf());
    if (FAILED(hr) || !fmt) return nullptr;

    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    DWRITE_TRIMMING trim{};
    trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt.Get(), ellipsis.GetAddressOf())) && ellipsis) {
        fmt->SetTrimming(&trim, ellipsis.Get());
    }
    return fmt;
}

} // namespace gd
