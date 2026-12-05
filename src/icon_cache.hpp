#pragma once

#include "app_model.hpp"
#include "com_ptr.hpp"

#include <d2d1_1.h>
#include <wincodec.h>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace gd {

// 规范化预乘 BGRA 图标像素：剥离 Windows 缩略图 48x48 外围灰框并高清放大居中，同时精确计算是否需要背板衬底；返回是否发生裁剪/重采样修复
bool NormalizeIconPremulBgra(int& ioW,
                             int& ioH,
                             std::vector<uint8_t>& ioPremulBgra,
                             bool& outNeedsPlate,
                             IWICImagingFactory* wic = nullptr);

// 负责通过 IShellItemImageFactory 提取 256x256 高清图标、自动修复历史小图灰框缓存、以及按需解码为 ID2D1Bitmap1
class IconCache {
public:
    IconCache() = default;
    ~IconCache() = default;

    // 校验本地缓存 PNG 是否存在小图灰框，如有则原地高清放大覆写，并返回精确的 needsBackingPlate
    static bool InspectAndRepairCachedPng(IWICImagingFactory* wic,
                                          const std::filesystem::path& pngPath,
                                          bool& outNeedsPlate);

    // 批量为尚未生成缓存的条目提取 256x256 PNG（也可指定强制刷新）
    int ExtractMissingIcons(std::vector<AppEntry>& apps, IWICImagingFactory* wic, bool forceRefresh = false);

    // 为单个应用提取并写入 256x256 PNG 缓存
    bool ExtractSingleIcon(AppEntry& app, IWICImagingFactory* wic, bool forceRefresh = false);

    // 按需加载或返回已缓存的 ID2D1Bitmap1（用于渲染线程）
    ID2D1Bitmap1* GetBitmap(const AppEntry& app, ID2D1DeviceContext* ctx, IWICImagingFactory* wic);

    // 设备丢失时释放所有设备相关的 ID2D1Bitmap1 缓存
    void InvalidateDeviceBitmaps();

    // 释放当前空闲内存（如隐藏资源库时清理不再立即需要的图标纹理）
    void TrimMemory(size_t maxKeep = 64);

private:
    std::unordered_map<std::string, ComPtr<ID2D1Bitmap1>> bitmaps_;
    std::unordered_map<std::string, bool> failedIds_;
    std::unordered_map<std::string, bool> plateCache_;
};

} // namespace gd
