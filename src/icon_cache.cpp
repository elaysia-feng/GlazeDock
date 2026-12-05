#include "icon_cache.hpp"
#include "utf_util.hpp"

#include <windows.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace gd {

namespace {

bool ExtractHbitmapBgra(HBITMAP hbm, int& outW, int& outH, std::vector<uint8_t>& outPremulBgra, bool& outNeedsPlate) {
    if (!hbm) return false;
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return false;
    }

    outW = bm.bmWidth;
    outH = bm.bmHeight;
    outPremulBgra.resize(static_cast<size_t>(outW) * outH * 4);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = outW;
    bmi.bmiHeader.biHeight = -outH; // 自上而下
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(nullptr);
    int lines = GetDIBits(hdc, hbm, 0, static_cast<UINT>(outH), outPremulBgra.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) return false;

    const size_t pixelCount = static_cast<size_t>(outW) * outH;
    bool hasAnyAlpha = false;
    for (size_t i = 0; i < pixelCount; ++i) {
        if (outPremulBgra[i * 4 + 3] != 0) {
            hasAnyAlpha = true;
            break;
        }
    }

    if (!hasAnyAlpha) {
        // 旧式无 Alpha 图标：将非纯黑像素设为不透明
        for (size_t i = 0; i < pixelCount; ++i) {
            uint8_t b = outPremulBgra[i * 4 + 0];
            uint8_t g = outPremulBgra[i * 4 + 1];
            uint8_t r = outPremulBgra[i * 4 + 2];
            outPremulBgra[i * 4 + 3] = (b == 0 && g == 0 && r == 0) ? 0 : 255;
        }
    } else {
        // 统一检查并钳制通道值，防止 RGB > Alpha 造成 Direct2D 合成溢色
        for (size_t i = 0; i < pixelCount; ++i) {
            uint8_t a = outPremulBgra[i * 4 + 3];
            if (a == 0) {
                outPremulBgra[i * 4 + 0] = 0;
                outPremulBgra[i * 4 + 1] = 0;
                outPremulBgra[i * 4 + 2] = 0;
            } else {
                // 若存在任意通道明显大于 Alpha，说明来自非预乘源，执行一次预乘
                if (outPremulBgra[i * 4 + 0] > a ||
                    outPremulBgra[i * 4 + 1] > a ||
                    outPremulBgra[i * 4 + 2] > a) {
                    outPremulBgra[i * 4 + 0] = static_cast<uint8_t>((outPremulBgra[i * 4 + 0] * a + 127) / 255);
                    outPremulBgra[i * 4 + 1] = static_cast<uint8_t>((outPremulBgra[i * 4 + 1] * a + 127) / 255);
                    outPremulBgra[i * 4 + 2] = static_cast<uint8_t>((outPremulBgra[i * 4 + 2] * a + 127) / 255);
                }
            }
        }
    }

    // 统计外围边角及整体透明比例，判断是否为需要圆角背板衬底的异形/透明图标
    size_t transparentCount = 0;
    for (size_t i = 0; i < pixelCount; ++i) {
        if (outPremulBgra[i * 4 + 3] < 210) {
            ++transparentCount;
        }
    }
    double transparentRatio = static_cast<double>(transparentCount) / static_cast<double>(pixelCount);
    outNeedsPlate = (transparentRatio > 0.14);
    return true;
}

bool ResampleCroppedPremulBgra(IWICImagingFactory* wic,
                               const uint8_t* src,
                               int srcW,
                               int srcH,
                               int cropX0,
                               int cropY0,
                               int cropW,
                               int cropH,
                               int dstW,
                               int dstH,
                               std::vector<uint8_t>& outDst) {
    if (!src || cropW <= 0 || cropH <= 0 || dstW <= 0 || dstH <= 0) return false;
    outDst.assign(static_cast<size_t>(dstW) * dstH * 4, 0);

    std::vector<uint8_t> cropped(static_cast<size_t>(cropW) * cropH * 4);
    for (int y = 0; y < cropH; ++y) {
        const uint8_t* rowSrc = src + (static_cast<size_t>(cropY0 + y) * srcW + cropX0) * 4;
        std::copy_n(rowSrc, static_cast<size_t>(cropW) * 4,
                    cropped.data() + static_cast<size_t>(y) * cropW * 4);
    }

    if (wic) {
        ComPtr<IWICBitmap> memBmp;
        if (SUCCEEDED(wic->CreateBitmapFromMemory(
                static_cast<UINT>(cropW),
                static_cast<UINT>(cropH),
                GUID_WICPixelFormat32bppPBGRA,
                static_cast<UINT>(cropW * 4),
                static_cast<UINT>(cropped.size()),
                cropped.data(),
                memBmp.GetAddressOf())) && memBmp) {
            ComPtr<IWICBitmapScaler> scaler;
            if (SUCCEEDED(wic->CreateBitmapScaler(scaler.GetAddressOf())) && scaler) {
                if (SUCCEEDED(scaler->Initialize(memBmp.Get(),
                                                 static_cast<UINT>(dstW),
                                                 static_cast<UINT>(dstH),
                                                 WICBitmapInterpolationModeCubic))) {
                    if (SUCCEEDED(scaler->CopyPixels(nullptr,
                                                     static_cast<UINT>(dstW * 4),
                                                     static_cast<UINT>(outDst.size()),
                                                     outDst.data()))) {
                        return true;
                    }
                }
            }
        }
    }

    // 回退双线性预乘采样（确保无 WIC 工厂的纯算法调用也能高质量放大）
    for (int y = 0; y < dstH; ++y) {
        float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(cropH) / static_cast<float>(dstH) - 0.5f;
        int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, cropH - 1);
        int y1 = std::min(y0 + 1, cropH - 1);
        float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
        for (int x = 0; x < dstW; ++x) {
            float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(cropW) / static_cast<float>(dstW) - 0.5f;
            int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, cropW - 1);
            int x1 = std::min(x0 + 1, cropW - 1);
            float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);

            const uint8_t* p00 = cropped.data() + (static_cast<size_t>(y0) * cropW + x0) * 4;
            const uint8_t* p10 = cropped.data() + (static_cast<size_t>(y0) * cropW + x1) * 4;
            const uint8_t* p01 = cropped.data() + (static_cast<size_t>(y1) * cropW + x0) * 4;
            const uint8_t* p11 = cropped.data() + (static_cast<size_t>(y1) * cropW + x1) * 4;

            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;

            uint8_t* dstPx = outDst.data() + (static_cast<size_t>(y) * dstW + x) * 4;
            for (int c = 0; c < 4; ++c) {
                float val = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                dstPx[c] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(val)), 0, 255));
            }
            uint8_t a = dstPx[3];
            dstPx[0] = std::min(dstPx[0], a);
            dstPx[1] = std::min(dstPx[1], a);
            dstPx[2] = std::min(dstPx[2], a);
        }
    }
    return true;
}

bool SavePngWithWic(IWICImagingFactory* wic,
                    const std::filesystem::path& pngPath,
                    int width,
                    int height,
                    const std::vector<uint8_t>& premulBgra) {
    if (!wic || width <= 0 || height <= 0 || premulBgra.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(pngPath.parent_path(), ec);

    std::filesystem::path tmpPath = pngPath;
    tmpPath += L".tmp";

    {
        ComPtr<IWICStream> stream;
        if (FAILED(wic->CreateStream(stream.GetAddressOf())) || !stream) return false;
        if (FAILED(stream->InitializeFromFilename(tmpPath.c_str(), GENERIC_WRITE))) return false;

        ComPtr<IWICBitmapEncoder> encoder;
        if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())) || !encoder) return false;
        if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

        ComPtr<IWICBitmapFrameEncode> frame;
        if (FAILED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)) || !frame) return false;
        if (FAILED(frame->Initialize(nullptr))) return false;
        if (FAILED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) return false;

        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        if (FAILED(frame->SetPixelFormat(&fmt))) return false;

        // 将预乘 BGRA 转为直通 Alpha BGRA 以匹配 PNG 的 GUID_WICPixelFormat32bppBGRA 标准
        std::vector<uint8_t> straight = premulBgra;
        const size_t pxCount = static_cast<size_t>(width) * height;
        for (size_t i = 0; i < pxCount; ++i) {
            uint8_t a = straight[i * 4 + 3];
            if (a > 0 && a < 255) {
                straight[i * 4 + 0] = static_cast<uint8_t>(std::min(255, (straight[i * 4 + 0] * 255 + a / 2) / a));
                straight[i * 4 + 1] = static_cast<uint8_t>(std::min(255, (straight[i * 4 + 1] * 255 + a / 2) / a));
                straight[i * 4 + 2] = static_cast<uint8_t>(std::min(255, (straight[i * 4 + 2] * 255 + a / 2) / a));
            }
        }

        UINT stride = static_cast<UINT>(width * 4);
        if (FAILED(frame->WritePixels(static_cast<UINT>(height), stride,
                                      static_cast<UINT>(straight.size()),
                                      straight.data()))) {
            return false;
        }

        if (FAILED(frame->Commit())) return false;
        if (FAILED(encoder->Commit())) return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), pngPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

} // namespace

bool NormalizeIconPremulBgra(int& ioW,
                             int& ioH,
                             std::vector<uint8_t>& ioPremulBgra,
                             bool& outNeedsPlate,
                             IWICImagingFactory* wic) {
    if (ioW <= 0 || ioH <= 0 || ioPremulBgra.size() < static_cast<size_t>(ioW) * ioH * 4) {
        outNeedsPlate = true;
        return false;
    }

    bool repaired = false;
    if (ioW >= 96 && ioH >= 96) {
        int margin = std::clamp(std::min(ioW, ioH) / 10, 12, 28);
        int fxMin = ioW, fxMax = -1, fyMin = ioH, fyMax = -1;
        int ixMin = ioW, ixMax = -1, iyMin = ioH, iyMax = -1;

        // 统计全图有效包围盒与去掉 Windows 缩略图外框后的内区包围盒，以及中间环带占比
        int coreL = static_cast<int>(std::lround(ioW * 0.28f));
        int coreR = static_cast<int>(std::lround(ioW * 0.72f));
        int coreT = static_cast<int>(std::lround(ioH * 0.28f));
        int coreB = static_cast<int>(std::lround(ioH * 0.72f));
        size_t ringTotal = 0;
        size_t ringOpaque = 0;
        size_t centerTotal = 0;
        size_t centerOpaque = 0;

        for (int y = 0; y < ioH; ++y) {
            for (int x = 0; x < ioW; ++x) {
                uint8_t a = ioPremulBgra[(static_cast<size_t>(y) * ioW + x) * 4 + 3];
                bool opq = (a > 20);
                if (opq) {
                    fxMin = std::min(fxMin, x);
                    fxMax = std::max(fxMax, x);
                    fyMin = std::min(fyMin, y);
                    fyMax = std::max(fyMax, y);
                }
                if (x >= margin && x < ioW - margin && y >= margin && y < ioH - margin) {
                    if (opq) {
                        ixMin = std::min(ixMin, x);
                        ixMax = std::max(ixMax, x);
                        iyMin = std::min(iyMin, y);
                        iyMax = std::max(iyMax, y);
                    }
                    bool inCore = (x >= coreL && x < coreR && y >= coreT && y < coreB);
                    if (inCore) {
                        ++centerTotal;
                        if (opq) ++centerOpaque;
                    } else {
                        ++ringTotal;
                        if (opq) ++ringOpaque;
                    }
                }
            }
        }

        int fbw = (fxMax >= fxMin) ? (fxMax - fxMin + 1) : 0;
        int fbh = (fyMax >= fyMin) ? (fyMax - fyMin + 1) : 0;
        int ibw = (ixMax >= ixMin) ? (ixMax - ixMin + 1) : 0;
        int ibh = (iyMax >= iyMin) ? (iyMax - iyMin + 1) : 0;
        double ringFrac = ringTotal > 0 ? static_cast<double>(ringOpaque) / static_cast<double>(ringTotal) : 1.0;
        double ctrFrac = centerTotal > 0 ? static_cast<double>(centerOpaque) / static_cast<double>(centerTotal) : 0.0;

        bool hasFramedMini = (ibw >= 10 && ibh >= 10 &&
                              std::max(ibw, ibh) <= static_cast<int>(ioW * 0.56f) &&
                              ringFrac < 0.08 && ctrFrac > 0.04);
        bool hasTinyWhole = (!hasFramedMini && fbw >= 10 && fbh >= 10 &&
                             std::max(fbw, fbh) <= static_cast<int>(ioW * 0.60f));

        if (hasFramedMini || hasTinyWhole) {
            int cx0 = hasFramedMini ? ixMin : fxMin;
            int cy0 = hasFramedMini ? iyMin : fyMin;
            int cx1 = (hasFramedMini ? ixMax : fxMax) + 1;
            int cy1 = (hasFramedMini ? iyMax : fyMax) + 1;
            int cw = std::max(1, cx1 - cx0);
            int ch = std::max(1, cy1 - cy0);

            constexpr int kCanvasSize = 256;
            constexpr int kTargetInner = 236;
            float scale = static_cast<float>(kTargetInner) / static_cast<float>(std::max(cw, ch));
            int scaledW = std::clamp(static_cast<int>(std::lround(cw * scale)), 1, kTargetInner);
            int scaledH = std::clamp(static_cast<int>(std::lround(ch * scale)), 1, kTargetInner);

            std::vector<uint8_t> resampled;
            if (ResampleCroppedPremulBgra(wic, ioPremulBgra.data(), ioW, ioH,
                                          cx0, cy0, cw, ch, scaledW, scaledH, resampled)) {
                std::vector<uint8_t> canvas(static_cast<size_t>(kCanvasSize) * kCanvasSize * 4, 0);
                int offX = (kCanvasSize - scaledW) / 2;
                int offY = (kCanvasSize - scaledH) / 2;
                for (int y = 0; y < scaledH; ++y) {
                    const uint8_t* srcRow = resampled.data() + static_cast<size_t>(y) * scaledW * 4;
                    uint8_t* dstRow = canvas.data() + (static_cast<size_t>(offY + y) * kCanvasSize + offX) * 4;
                    std::copy_n(srcRow, static_cast<size_t>(scaledW) * 4, dstRow);
                }
                ioW = kCanvasSize;
                ioH = kCanvasSize;
                ioPremulBgra = std::move(canvas);
                repaired = true;
            }
        }
    }

    // 在规整后的像素上重新判定背板需求（透明占比 > 14% 或纯深色透明线条图标，如 ChatGPT）
    const size_t pixelCount = static_cast<size_t>(ioW) * ioH;
    size_t transparentCount = 0;
    size_t visibleCount = 0;
    double lumaSum = 0.0;
    for (size_t i = 0; i < pixelCount; ++i) {
        uint8_t a = ioPremulBgra[i * 4 + 3];
        if (a < 210) {
            ++transparentCount;
        }
        if (a >= 32) {
            double af = static_cast<double>(a) / 255.0;
            double b = static_cast<double>(ioPremulBgra[i * 4 + 0]) / af;
            double g = static_cast<double>(ioPremulBgra[i * 4 + 1]) / af;
            double r = static_cast<double>(ioPremulBgra[i * 4 + 2]) / af;
            lumaSum += 0.299 * r + 0.587 * g + 0.114 * b;
            ++visibleCount;
        }
    }
    double transparentRatio = static_cast<double>(transparentCount) / static_cast<double>(pixelCount);
    double meanLuma = visibleCount > 0 ? (lumaSum / static_cast<double>(visibleCount)) : 255.0;
    outNeedsPlate = (transparentRatio > 0.14) || (transparentRatio > 0.06 && meanLuma < 85.0);
    return repaired;
}

bool IconCache::InspectAndRepairCachedPng(IWICImagingFactory* wic,
                                          const std::filesystem::path& pngPath,
                                          bool& outNeedsPlate) {
    outNeedsPlate = false;
    if (!wic || pngPath.empty()) return false;

    std::vector<uint8_t> pixels;
    int w = 0, h = 0;
    {
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromFilename(pngPath.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf())) || !decoder) {
            return false;
        }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || !frame) return false;

        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateFormatConverter(conv.GetAddressOf())) || !conv) return false;
        if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            return false;
        }

        UINT uw = 0, uh = 0;
        if (FAILED(conv->GetSize(&uw, &uh)) || uw == 0 || uh == 0) return false;
        w = static_cast<int>(uw);
        h = static_cast<int>(uh);
        pixels.resize(static_cast<size_t>(w) * h * 4);
        if (FAILED(conv->CopyPixels(nullptr, static_cast<UINT>(w * 4),
                                    static_cast<UINT>(pixels.size()), pixels.data()))) {
            return false;
        }
    }

    if (NormalizeIconPremulBgra(w, h, pixels, outNeedsPlate, wic)) {
        SavePngWithWic(wic, pngPath, w, h, pixels);
    }
    return true;
}

bool IconCache::ExtractSingleIcon(AppEntry& app, IWICImagingFactory* wic, bool forceRefresh) {
    if (!wic) return false;

    std::filesystem::path pngPath = Utf8ToWide(app.iconCachePath);
    if (pngPath.empty()) {
        pngPath = GetIconCacheDir() / (Utf8ToWide(app.id) + L".png");
        app.iconCachePath = WideToUtf8(pngPath.wstring());
    }

    std::error_code ec;
    if (!forceRefresh && std::filesystem::exists(pngPath, ec) &&
        std::filesystem::file_size(pngPath, ec) > 0) {
        auto pit = plateCache_.find(app.id);
        if (pit != plateCache_.end()) {
            app.needsBackingPlate = pit->second;
            return true;
        }
        bool needsPlate = app.needsBackingPlate;
        if (InspectAndRepairCachedPng(wic, pngPath, needsPlate)) {
            app.needsBackingPlate = needsPlate;
            plateCache_[app.id] = needsPlate;
        }
        return true;
    }

    auto tryPath = [&](const std::wstring& srcPath) -> HBITMAP {
        if (srcPath.empty()) return nullptr;
        ComPtr<IShellItemImageFactory> factory;
        HRESULT hr = SHCreateItemFromParsingName(srcPath.c_str(), nullptr,
                                                 IID_PPV_ARGS(factory.GetAddressOf()));
        if (FAILED(hr) || !factory) return nullptr;

        HBITMAP hbm = nullptr;
        SIZE sz{256, 256};
        hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
        if (FAILED(hr) || !hbm) {
            hr = factory->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK, &hbm);
        }
        return SUCCEEDED(hr) ? hbm : nullptr;
    };

    // 优先使用 .lnk / .url 本身提取（保留快捷方式自定义图标），失败则回落到 targetPath；若是 .url 且无图标再解析 INI IconFile
    HBITMAP hbm = tryPath(Utf8ToWide(app.lnkPath));
    if (!hbm) {
        hbm = tryPath(Utf8ToWide(app.targetPath));
    }
    if (!hbm) {
        std::wstring lnkW = Utf8ToWide(app.lnkPath.empty() ? app.targetPath : app.lnkPath);
        if (ToLowerWide(std::filesystem::path(lnkW).extension().wstring()) == L".url") {
            wchar_t iconFile[MAX_PATH * 2] = {};
            if (GetPrivateProfileStringW(L"InternetShortcut", L"IconFile", L"", iconFile, MAX_PATH * 2, lnkW.c_str()) > 0) {
                wchar_t exp[MAX_PATH * 2] = {};
                DWORD n = ExpandEnvironmentStringsW(iconFile, exp, MAX_PATH * 2);
                hbm = tryPath((n > 0 && n < MAX_PATH * 2) ? exp : iconFile);
            }
        }
    }
    if (!hbm) return false;

    int w = 0, h = 0;
    std::vector<uint8_t> pixels;
    bool needsPlate = false;
    bool ok = ExtractHbitmapBgra(hbm, w, h, pixels, needsPlate);
    DeleteObject(hbm);
    if (!ok) return false;

    NormalizeIconPremulBgra(w, h, pixels, needsPlate, wic);
    app.needsBackingPlate = needsPlate;
    plateCache_[app.id] = needsPlate;
    return SavePngWithWic(wic, pngPath, w, h, pixels);
}

int IconCache::ExtractMissingIcons(std::vector<AppEntry>& apps, IWICImagingFactory* wic, bool forceRefresh) {
    int count = 0;
    for (auto& app : apps) {
        if (ExtractSingleIcon(app, wic, forceRefresh)) {
            ++count;
        }
    }
    return count;
}

ID2D1Bitmap1* IconCache::GetBitmap(const AppEntry& app, ID2D1DeviceContext* ctx, IWICImagingFactory* wic) {
    if (!ctx || !wic || app.id.empty()) return nullptr;

    auto it = bitmaps_.find(app.id);
    if (it != bitmaps_.end()) {
        return it->second.Get();
    }
    if (failedIds_[app.id]) return nullptr;

    std::wstring pngPath = Utf8ToWide(app.iconCachePath);
    if (pngPath.empty()) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(pngPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) || !decoder) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || !frame) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.GetAddressOf())) || !conv) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    // 适当缩放到最大 128x128 放入显存（确保高 DPI 悬停放大至 89+ DIP 时依旧锐利）
    UINT srcW = 0, srcH = 0;
    conv->GetSize(&srcW, &srcH);
    IWICBitmapSource* sourcePtr = conv.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (srcW > 128 || srcH > 128) {
        if (SUCCEEDED(wic->CreateBitmapScaler(scaler.GetAddressOf())) && scaler) {
            if (SUCCEEDED(scaler->Initialize(conv.Get(), 128, 128, WICBitmapInterpolationModeFant))) {
                sourcePtr = scaler.Get();
            }
        }
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

    ComPtr<ID2D1Bitmap1> bmp;
    HRESULT hr = ctx->CreateBitmapFromWicBitmap(sourcePtr, &props, bmp.GetAddressOf());
    if (FAILED(hr) || !bmp) {
        failedIds_[app.id] = true;
        return nullptr;
    }

    ID2D1Bitmap1* rawPtr = bmp.Get();
    bitmaps_[app.id] = std::move(bmp);
    return rawPtr;
}

void IconCache::InvalidateDeviceBitmaps() {
    bitmaps_.clear();
    failedIds_.clear();
}

void IconCache::TrimMemory(size_t maxKeep) {
    if (bitmaps_.size() <= maxKeep) return;
    bitmaps_.clear();
}

} // namespace gd
