#include "app_controller.hpp"
#include "app_scanner.hpp"
#include "com_ptr.hpp"
#include "config_store.hpp"
#include "icon_cache.hpp"
#include "self_test.hpp"
#include "update_checker.hpp"
#include "utf_util.hpp"

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <cwchar>
#include <filesystem>

namespace {

// 无界面同步桌面应用并应用默认左侧常用预设（pwsh / ChatGPT / IDEA / PyCharm 等）
int RunSyncDesktopPreset() {
    gd::AppConfig cfg;
    const auto cfgPath = gd::GetConfigPath();
    gd::LoadConfig(cfg, cfgPath);
    cfg.desktopOnlyApps = true;
    gd::ScanAndMergeApps(cfg);
    auto presetPins = gd::BuildPresetPinnedIds(cfg.apps, 14);
    if (!presetPins.empty()) {
        cfg.pinnedIds = std::move(presetPins);
    }

    gd::ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(wic.ReleaseAndGetAddressOf()));
    if (SUCCEEDED(hr) && wic) {
        gd::IconCache iconCache;
        iconCache.ExtractMissingIcons(cfg.apps, wic.Get(), false);

        // 对缓存目录下全部已有图标 PNG（含历史运行时外部应用图标）执行小图灰框全量排查修复
        std::error_code ec;
        const auto iconDir = gd::GetIconCacheDir();
        if (std::filesystem::exists(iconDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(iconDir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                if (gd::ToLowerWide(entry.path().extension().wstring()) == L".png") {
                    bool dummyPlate = false;
                    gd::IconCache::InspectAndRepairCachedPng(wic.Get(), entry.path(), dummyPlate);
                }
            }
        }
    }

    return gd::SaveConfig(cfg, cfgPath) ? 0 : 1;
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE /*hPrev*/, LPSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    // 启用 Per-Monitor V2 高分屏感知
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    int exitCode = 0;
    const wchar_t* cmdLineW = GetCommandLineW();
    if (cmdLineW && wcsstr(cmdLineW, L"--self-test") != nullptr) {
        exitCode = gd::RunSelfTest(hInst);
    } else if (cmdLineW && wcsstr(cmdLineW, L"--sync-desktop-preset") != nullptr) {
        exitCode = RunSyncDesktopPreset();
    } else if (cmdLineW && wcsstr(cmdLineW, L"--quit") != nullptr) {
        exitCode = gd::RequestExistingInstanceQuit(2000) ? 0 : 1;
    } else {
        if (cmdLineW && wcsstr(cmdLineW, L"--replace") != nullptr) {
            gd::RequestExistingInstanceQuit(2500);
        }
        gd::CleanupOldUpdateBinaries();
        gd::AppController controller;
        exitCode = controller.Run(hInst);
    }

    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
    return exitCode;
}
