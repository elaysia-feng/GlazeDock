#pragma once

#include "com_ptr.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <cstdint>
#include <string>

namespace gd {

// 自适应玻璃视觉配色方案（根据 Windows 系统浅/深色主题自动匹配）
struct GlassPalette {
    bool lightTheme = true;
    D2D1_COLOR_F glassTop{};
    D2D1_COLOR_F glassBottom{};
    D2D1_COLOR_F sheenTop{};
    D2D1_COLOR_F rimTop{};
    D2D1_COLOR_F rimMid{};
    D2D1_COLOR_F rimBottom{};
    D2D1_COLOR_F innerRim{};
    float backdropOpacity = 0.70f;
    float noiseOpacity = 0.028f;
};

// 只读检测 Windows 系统浅色主题设置 (HKCU\...\Personalize\SystemUsesLightTheme)
bool IsSystemLightTheme();

// 返回适配当前系统的液态玻璃配色（variant: 0=Dock胶囊, 1=资源库卡片, 2=浮层/Tooltip）
GlassPalette GetGlassPalette(int variant = 0);

// 集中管理 D3D11 / DXGI / Direct2D 1.1 / DirectComposition / DirectWrite / WIC 核心设备
class RenderDevice {
public:
    RenderDevice() = default;
    ~RenderDevice();

    bool Initialize();
    void Shutdown();
    bool Recreate();
    void TrimMemory();

    bool IsValid() const {
        return d3dDevice_ && dxgiFactory_ && d2dFactory_ && d2dDevice_ && dcompDevice_ && dwriteFactory_ && wicFactory_;
    }

    ID3D11Device* D3DDevice() const { return d3dDevice_.Get(); }
    ID3D11DeviceContext* D3DContext() const { return d3dContext_.Get(); }
    IDXGIDevice* DxgiDevice() const { return dxgiDevice_.Get(); }
    IDXGIFactory2* DxgiFactory() const { return dxgiFactory_.Get(); }
    ID2D1Factory1* D2DFactory() const { return d2dFactory_.Get(); }
    ID2D1Device* D2DDevice() const { return d2dDevice_.Get(); }
    IDCompositionDevice* DCompDevice() const { return dcompDevice_.Get(); }
    IDWriteFactory* DWriteFactory() const { return dwriteFactory_.Get(); }
    IWICImagingFactory* WicFactory() const { return wicFactory_.Get(); }

private:
    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dContext_;
    ComPtr<IDXGIDevice> dxgiDevice_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<IDCompositionDevice> dcompDevice_;
    ComPtr<IDWriteFactory> dwriteFactory_;
    ComPtr<IWICImagingFactory> wicFactory_;
};

// 单窗口透明合成表面：SwapChainForComposition + ID2D1DeviceContext + IDCompositionTarget/Visual
class CompositionSurface {
public:
    CompositionSurface() = default;
    ~CompositionSurface();

    bool Initialize(RenderDevice& device, HWND hwnd, UINT widthPx, UINT heightPx, float dpi);
    void Shutdown();
    bool Resize(UINT widthPx, UINT heightPx, float dpi);

    // 绑定目标并进入 Direct2D 绘制状态（已设置 DPI 并清屏为全透明）
    ID2D1DeviceContext* BeginDraw();

    // 结束绘制、Present 并 Commit DirectComposition；返回 HRESULT 用于检测设备丢失
    HRESULT EndDrawAndPresent();

    ID2D1DeviceContext* D2DContext() const { return d2dContext_.Get(); }
    UINT WidthPx() const { return widthPx_; }
    UINT HeightPx() const { return heightPx_; }
    float Dpi() const { return dpi_; }

private:
    bool CreateTargetBitmap();

    RenderDevice* device_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT widthPx_ = 0;
    UINT heightPx_ = 0;
    float dpi_ = 96.0f;

    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1DeviceContext> d2dContext_;
    ComPtr<ID2D1Bitmap1> targetBitmap_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
};

// 检测 HRESULT 是否属于设备重置/丢失错误
inline bool IsDeviceLostError(HRESULT hr) {
    return hr == DXGI_ERROR_DEVICE_REMOVED ||
           hr == DXGI_ERROR_DEVICE_RESET ||
           hr == D2DERR_RECREATE_TARGET;
}

// 读取当前桌面壁纸并缩放/裁剪到目标尺寸，生成 ID2D1Bitmap1（用于离屏玻璃底纹）
ComPtr<ID2D1Bitmap1> LoadWallpaperBitmap(ID2D1DeviceContext* ctx, IWICImagingFactory* wic,
                                         UINT targetWidthPx, UINT targetHeightPx);

// 截取指定屏幕矩形区域的桌面图像并生成 ID2D1Bitmap1（失败时自动回落到壁纸）
ComPtr<ID2D1Bitmap1> CaptureScreenOrWallpaperBitmap(ID2D1DeviceContext* ctx, IWICImagingFactory* wic,
                                                    const RECT& screenRectPx);

// 使用 GPU 端 CLSID_D2D1Saturation + CLSID_D2D1GaussianBlur 执行高饱和度通透模糊，输出离屏 ID2D1Bitmap1 缓存
ComPtr<ID2D1Bitmap1> CreateBlurredBitmap(ID2D1DeviceContext* ctx, ID2D1Bitmap1* source,
                                         float stdDevDip, float saturation = 1.32f);

// 生成 64x64 轻量化 Acrylic 微颗粒磨砂噪点平铺画刷（纯内存生成，零磁盘 IO）
ComPtr<ID2D1BitmapBrush> CreateNoiseBrush(ID2D1DeviceContext* ctx, float opacity = 0.028f);

// 统一液态玻璃面板绘制（含多层软投影、折射模糊底纹、光学渐变、Acrylic 噪点、三段式镜面高光边与内轮廓高光）
void DrawLiquidGlassPanel(ID2D1Factory1* d2dFactory,
                          ID2D1DeviceContext* ctx,
                          const D2D1_RECT_F& rect,
                          float radius,
                          const GlassPalette& palette,
                          float alpha = 1.0f,
                          ID2D1Bitmap1* backdrop = nullptr,
                          const D2D1_RECT_F* backdropSrcRect = nullptr,
                          ID2D1BitmapBrush* noiseBrush = nullptr,
                          int shadowLayers = 4,
                          float specularFocusX = -1.0f,
                          float specularFocusStrength = 0.0f);

// 统一圆角矩形（Squircle）图标绘制：含贴地微投影、自动珠光圆角背板、顶部微光，无锯齿黑边
void DrawSquircleIcon(ID2D1Factory1* d2dFactory,
                      ID2D1DeviceContext* ctx,
                      ID2D1Bitmap1* bitmap,
                      const D2D1_RECT_F& rect,
                      float radius,
                      bool needsBackingPlate,
                      float opacity = 1.0f,
                      float elevation = 0.0f);

// 绘制带柔和微投影的高可读性 DirectWrite 文本
void DrawTextWithShadow(ID2D1DeviceContext* ctx,
                        const std::wstring& text,
                        IDWriteTextFormat* fmt,
                        const D2D1_RECT_F& rect,
                        const D2D1_COLOR_F& textColor,
                        float shadowAlpha = 0.42f);

// 绘制带文字截断、居中的 DirectWrite 文本辅助
ComPtr<IDWriteTextFormat> CreateTextFormat(IDWriteFactory* dwrite,
                                           float fontSizeDip,
                                           DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_CENTER,
                                           DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

} // namespace gd
