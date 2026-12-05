#include "app_controller.hpp"
#include "app_scanner.hpp"
#include "config_store.hpp"
#include "fullscreen_monitor.hpp"
#include "resource.h"
#include "update_version.hpp"
#include "utf_util.hpp"

#include <shellapi.h>
#include <algorithm>

namespace gd {

namespace {

constexpr wchar_t kHostClassName[] = L"GlazeDockHostMsgClass";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\GlazeDockSingleInstanceMutex_v1";
constexpr int kHotkeyLibraryId = 1;
constexpr UINT_PTR kDebounceTimerId = 3001;
constexpr UINT kMsgRescanAsync = WM_APP + 10;
constexpr UINT kMsgTrayCallback = WM_APP + 11;
constexpr UINT kMsgQuitGraceful = WM_APP + 12;
constexpr UINT kMsgUpdateChecked = WM_APP + 13;
constexpr UINT kMsgUpdateProgress = WM_APP + 14;
constexpr UINT kMsgUpdateDownloaded = WM_APP + 15;
constexpr UINT kTrayIconId = 1;

constexpr UINT kCmdTrayOpenLib = 4001;
constexpr UINT kCmdTrayToggleImmersive = 4002;
constexpr UINT kCmdTrayToggleWidgets = 4003;
constexpr UINT kCmdTrayRescan = 4004;
constexpr UINT kCmdTrayOpenConfig = 4005;
constexpr UINT kCmdTrayExit = 4006;
constexpr UINT kCmdTrayToggleDesktopOnly = 4007;
constexpr UINT kCmdTrayResetPins = 4008;
constexpr UINT kCmdTrayFoldRunning = 4009;
constexpr UINT kCmdTrayToggleAutoStart = 4010;
constexpr UINT kCmdTrayCheckUpdates = 4011;

// 查找 Windows 桌面图标宿主窗口 SHELLDLL_DefView（不影响下层 Wallpaper Engine 动态壁纸）
HWND FindDesktopDefViewWindow() {
    HWND hProgman = FindWindowW(L"Progman", nullptr);
    if (hProgman) {
        if (HWND def = FindWindowExW(hProgman, nullptr, L"SHELLDLL_DefView", nullptr)) {
            return def;
        }
    }
    HWND worker = nullptr;
    while ((worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)) != nullptr) {
        if (HWND def = FindWindowExW(worker, nullptr, L"SHELLDLL_DefView", nullptr)) {
            return def;
        }
    }
    return nullptr;
}

// 加载嵌入的新版 GlazeDock .ico 托盘图标（自适应系统 DPI），失败时回退至内存生成图标
HICON CreateGlazeDockTrayIcon(HINSTANCE hInst) {
    if (hInst) {
        UINT sysDpi = GetDpiForSystem();
        int cx = std::max(16, GetSystemMetricsForDpi(SM_CXSMICON, sysDpi > 0 ? sysDpi : 96u));
        int cy = std::max(16, GetSystemMetricsForDpi(SM_CYSMICON, sysDpi > 0 ? sysDpi : 96u));
        HICON resIcon = reinterpret_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
        if (resIcon) {
            return resIcon;
        }
    }

    constexpr int S = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = S;
    bi.bV5Height = -S;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP hMask = CreateBitmap(S, S, 1, 1, nullptr);
    ReleaseDC(nullptr, hdc);

    if (!hColor || !hMask || !bits) {
        if (hColor) DeleteObject(hColor);
        if (hMask) DeleteObject(hMask);
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto* px = static_cast<uint32_t*>(bits);
    auto inRoundBox = [](float x, float y, float l, float t, float r, float b, float rad) {
        float cx = std::clamp(x, l + rad, r - rad);
        float cy = std::clamp(y, t + rad, b - rad);
        float dx = x - cx;
        float dy = y - cy;
        return (dx * dx + dy * dy) <= (rad * rad);
    };

    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float fx = static_cast<float>(x) + 0.5f;
            float fy = static_cast<float>(y) + 0.5f;
            uint32_t argb = 0;
            if (inRoundBox(fx, fy, 1.0f, 1.0f, 31.0f, 31.0f, 8.0f)) {
                float t = fy / 32.0f;
                uint8_t r = static_cast<uint8_t>(52 + (1.0f - t) * 34);
                uint8_t g = static_cast<uint8_t>(118 + (1.0f - t) * 44);
                uint8_t b = static_cast<uint8_t>(218 + (1.0f - t) * 32);

                bool inTile =
                    inRoundBox(fx, fy, 7.0f, 7.0f, 14.5f, 14.5f, 2.2f) ||
                    inRoundBox(fx, fy, 17.5f, 7.0f, 25.0f, 14.5f, 2.2f) ||
                    inRoundBox(fx, fy, 7.0f, 17.5f, 14.5f, 25.0f, 2.2f) ||
                    inRoundBox(fx, fy, 17.5f, 17.5f, 25.0f, 25.0f, 2.2f);
                if (inTile) {
                    r = 248; g = 251; b = 255;
                }
                argb = (0xFFu << 24) | (static_cast<uint32_t>(r) << 16) |
                       (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
            }
            px[y * S + x] = argb;
        }
    }

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon ? hIcon : LoadIconW(nullptr, IDI_APPLICATION);
}

} // namespace

AppController* AppController::instance_ = nullptr;

AppController::~AppController() {
    if (updateWorker_.joinable()) {
        updateWorker_.join();
    }
    if (fgEventHook_) { UnhookWinEvent(fgEventHook_); fgEventHook_ = nullptr; }
    if (minStartHook_) { UnhookWinEvent(minStartHook_); minStartHook_ = nullptr; }
    if (minEndHook_) { UnhookWinEvent(minEndHook_); minEndHook_ = nullptr; }
    if (locChangeHook_) { UnhookWinEvent(locChangeHook_); locChangeHook_ = nullptr; }
    if (destroyHook_) { UnhookWinEvent(destroyHook_); destroyHook_ = nullptr; }
    if (showHook_) { UnhookWinEvent(showHook_); showHook_ = nullptr; }
    RestoreImmersiveDesktop();
    updateWindow_.Destroy();
    controlCenterWindow_.Destroy();
    libraryWindow_.Destroy();
    dockWindow_.Destroy();
    iconCache_.InvalidateDeviceBitmaps();
    renderDevice_.Shutdown();
    RemoveTrayIcon();

    if (hostHwnd_) {
        UnregisterHotKey(hostHwnd_, kHotkeyLibraryId);
        DestroyWindow(hostHwnd_);
        hostHwnd_ = nullptr;
    }
    if (singleInstanceMutex_) {
        CloseHandle(singleInstanceMutex_);
        singleInstanceMutex_ = nullptr;
    }
    if (instance_ == this) {
        instance_ = nullptr;
    }
}

int AppController::Run(HINSTANCE hInst) {
    hInst_ = hInst;
    instance_ = this;

    singleInstanceMutex_ = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (singleInstanceMutex_ && GetLastError() == ERROR_ALREADY_EXISTS) {
        // 若已有实例运行，尝试唤醒其资源库并退出当前重复进程
        if (HWND existing = FindWindowW(kHostClassName, nullptr)) {
            PostMessageW(existing, WM_HOTKEY, kHotkeyLibraryId, 0);
        }
        return 0;
    }

    if (!renderDevice_.Initialize()) {
        MessageBoxW(nullptr, L"无法初始化 Direct3D 11 / Direct2D / DirectComposition 图形设备。",
                    L"GlazeDock", MB_ICONERROR | MB_OK);
        return 1;
    }

    // 加载本地配置并扫描真实应用 + 缓存高清 PNG 图标
    std::filesystem::path cfgPath = GetConfigPath();
    LoadConfig(config_, cfgPath);
    ScanAndMergeApps(config_);
    iconCache_.ExtractMissingIcons(config_.apps, renderDevice_.WicFactory(), false);
    SaveConfig(config_, cfgPath);

    // 注册隐藏消息宿主窗口
    HICON hAppIconBig = reinterpret_cast<HICON>(LoadImageW(
        hInst_, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hAppIconSm = reinterpret_cast<HICON>(LoadImageW(
        hInst_, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = AppController::HostWndProc;
    wc.hInstance = hInst_;
    wc.hIcon = hAppIconBig;
    wc.hIconSm = hAppIconSm;
    wc.lpszClassName = kHostClassName;
    RegisterClassExW(&wc);

    hostHwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClassName, L"GlazeDockHost", WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, hInst_, this);
    if (!hostHwnd_) return 1;

    msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    InitTrayIcon();

    // 注册全局快捷键（默认 Alt + Space）
    if (!RegisterHotKey(hostHwnd_, kHotkeyLibraryId,
                        config_.hotkey.modifiers | MOD_NOREPEAT, config_.hotkey.vk)) {
        // 若 Alt+Space 被占用则回退注册 Alt+Shift+Space，不阻断启动
        RegisterHotKey(hostHwnd_, kHotkeyLibraryId,
                       MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_SPACE);
    }

    // 初始化 Dock 与全屏 App 资源库窗口
    DockWindow::Callbacks dockCb;
    dockCb.onLaunchOrToggleApp = [this](const std::string& id) { OnLaunchOrToggleApp(id); };
    dockCb.onLaunchNewInstance = [this](const std::string& id) { OnLaunchNewInstance(id); };
    dockCb.onGetAppWindows = [this](const std::string& id) { return OnGetAppWindows(id); };
    dockCb.onActivateWindow = [this](HWND hwnd) { OnActivateWindow(hwnd); };
    dockCb.onMinimizeOrRestoreApp = [this](const std::string& id) { OnMinimizeOrRestoreApp(id); };
    dockCb.onCloseApp = [this](const std::string& id) { OnCloseApp(id); };
    dockCb.onOpenLibrary = [this](const RECT& originRect) { libraryWindow_.Toggle(&originRect); };
    dockCb.onOpenRunningApps = [this](const RECT& originRect) { libraryWindow_.ToggleRunningApps(originRect); };
    dockCb.onOpenControlCenter = [this](const RECT& anchorRect) { controlCenterWindow_.ToggleAtAnchor(anchorRect); };
    dockCb.onPinnedOrderChanged = [this](const std::vector<std::string>& order) { OnPinnedOrderChanged(order); };
    dockCb.onTogglePin = [this](const std::string& id, bool pin) { OnTogglePin(id, pin); };
    dockCb.onGetLibraryApps = [this]() {
        std::vector<AppEntry> list;
        for (const auto& a : config_.apps) {
            if (!a.hidden) list.push_back(a);
        }
        return list;
    };
    dockCb.onOpenFileLocation = [this](const std::string& id) { OnOpenFileLocation(id); };
    dockCb.onToggleImmersive = [this]() { OnToggleImmersive(); };
    dockCb.onToggleTaskbarWidgets = [this]() { OnToggleTaskbarWidgets(); };
    dockCb.onToggleDesktopOnlyApps = [this]() { OnToggleDesktopOnlyApps(); };
    dockCb.onToggleFoldRunningIntoStack = [this]() { OnToggleFoldRunningIntoStack(); };
    dockCb.onOpenTaskbarSettings = [this]() { OnOpenTaskbarSettings(); };
    dockCb.onRescanApps = [this]() { PostMessageW(hostHwnd_, kMsgRescanAsync, 0, 0); };
    dockCb.onOpenConfigDir = [this]() { OnOpenConfigDir(); };
    dockCb.onResetDefaultPins = [this]() { OnResetDefaultPins(); };
    dockCb.onToggleAutoStart = [this]() { OnToggleAutoStart(); };
    dockCb.onCheckUpdates = [this]() { OnCheckUpdates(); };
    dockCb.onExitApp = [this]() { PostQuitMessage(0); };
    dockCb.onDeviceLost = [this]() { RecoverGraphicsDevice(); };

    if (!dockWindow_.Create(hInst_, renderDevice_, iconCache_, std::move(dockCb))) {
        return 1;
    }

    LibraryWindow::Callbacks libCb;
    libCb.onLaunchApp = [this](const std::string& id) { OnLaunchApp(id); };
    libCb.onLaunchNewInstance = [this](const std::string& id) { OnLaunchNewInstance(id); };
    libCb.onGetAppWindows = [this](const std::string& id) { return OnGetAppWindows(id); };
    libCb.onActivateWindow = [this](HWND hwnd) { OnActivateWindow(hwnd); };
    libCb.onMinimizeOrRestoreApp = [this](const std::string& id) { OnMinimizeOrRestoreApp(id); };
    libCb.onCloseApp = [this](const std::string& id) { OnCloseApp(id); };
    libCb.onMoveCategory = [this](const std::string& id, const std::string& cat) { OnMoveCategory(id, cat); };
    libCb.onSetHidden = [this](const std::string& id, bool hidden) { OnSetHidden(id, hidden); };
    libCb.onTogglePin = [this](const std::string& id, bool pin) { OnTogglePin(id, pin); };
    libCb.onOpenFileLocation = [this](const std::string& id) { OnOpenFileLocation(id); };
    libCb.onVisibilityChanged = [this](bool libOpen, bool runOpen) {
        dockWindow_.SetFolderOpenState(libOpen, runOpen);
    };
    libCb.onDeviceLost = [this]() { RecoverGraphicsDevice(); };

    if (!libraryWindow_.Create(hInst_, renderDevice_, iconCache_, std::move(libCb))) {
        return 1;
    }

    ControlCenterWindow::Callbacks ccCb;
    ccCb.onVolumeChanged = [this]() { dockWindow_.RefreshAudioStatus(); };
    ccCb.onDeviceLost = [this]() { RecoverGraphicsDevice(); };
    if (!controlCenterWindow_.Create(hInst_, renderDevice_, std::move(ccCb))) {
        return 1;
    }

    UpdateWindow::Callbacks updCb;
    updCb.onCheckNow = [this]() { StartUpdateCheck(true); };
    updCb.onStartDownload = [this]() { StartUpdateDownload(); };
    updCb.onRestartAndApply = [this]() { OnRestartAndApplyUpdate(); };
    updCb.onDeviceLost = [this]() { RecoverGraphicsDevice(); };
    if (!updateWindow_.Create(hInst_, renderDevice_, std::move(updCb))) {
        return 1;
    }

    std::wstring cachedVer = CachedLatestVersion();
    if (!cachedVer.empty()) {
        auto cmp = CompareReleaseVersions(cachedVer, GLAZEDOCK_VERSION);
        if (cmp && *cmp > 0) {
            UpdateCheckResult pre;
            pre.succeeded = true;
            pre.hasUpdate = true;
            pre.latestVersion = cachedVer;
            pre.exeUrl = L"https://github.com/elaysia-feng/GlazeDock/releases/download/v" + cachedVer + L"/GlazeDock.exe";
            pre.shaSumsUrl = L"https://github.com/elaysia-feng/GlazeDock/releases/download/v" + cachedVer + L"/SHA256SUMS.txt";
            pre.releaseNotes = L"检测到缓存的新版本 v" + cachedVer + L"，点击「立即下载更新」可获取完整更新说明并校验证书安装。";
            latestReleaseInfo_ = std::move(pre);
        }
    }
    SyncUpdateStatusText();

    libraryWindow_.SetConfig(&config_);
    dockWindow_.SetImmersiveEnabled(config_.immersiveMode);
    dockWindow_.SetShowTaskbarWidgets(config_.showTaskbarWidgets);
    dockWindow_.SetDesktopOnlyAppsEnabled(config_.desktopOnlyApps);
    dockWindow_.SetFoldRunningIntoStack(config_.foldRunningIntoStack);
    dockWindow_.SetAutoStartEnabled(IsAutoStartEnabled());
    if (config_.immersiveMode) {
        ApplyImmersiveDesktop(true);
    }
    RefreshDockData();
    dockWindow_.TriggerStartupEntrance();
    renderDevice_.TrimMemory();

    // 使用事件钩子监听前台窗口、最小化及前景窗口位置/最大化状态变更（纯事件驱动，静止时不占用任何 CPU）
    fgEventHook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    minStartHook_ = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZESTART,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    minEndHook_ = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    locChangeHook_ = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    destroyHook_ = SetWinEventHook(
        EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    showHook_ = SetWinEventHook(
        EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
        nullptr, AppController::WinEventProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    RefreshDynamicState();
    StartUpdateCheck(false);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void CALLBACK AppController::WinEventProc(HWINEVENTHOOK /*hook*/, DWORD event, HWND hwnd,
                                          LONG idObject, LONG idChild,
                                          DWORD /*idEventThread*/, DWORD /*dwmsEventTime*/) {
    if (!instance_) return;
    if (event == EVENT_SYSTEM_FOREGROUND ||
        event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_SYSTEM_MINIMIZEEND) {
        instance_->lastTrackedFg_ = nullptr;
        instance_->ScheduleStateRefresh();
        return;
    }

    // 监听外部顶层窗口显示（捕捉无焦点/ToolWindow 全屏置顶截图覆盖层，立即退让 Z 序或恢复）
    if (event == EVENT_OBJECT_SHOW &&
        idObject == OBJID_WINDOW &&
        idChild == CHILDID_SELF &&
        hwnd != nullptr) {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((style & WS_CHILD) == 0 && (exStyle & WS_EX_TOPMOST) != 0) {
            instance_->ScheduleStateRefresh();
        }
        return;
    }

    // 监听外部顶层窗口销毁，使应用退出时 Dock 指示点与缩隐离场动效即时响应
    if (event == EVENT_OBJECT_DESTROY &&
        idObject == OBJID_WINDOW &&
        idChild == CHILDID_SELF &&
        hwnd != nullptr) {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if ((style & WS_CHILD) == 0) {
            if (hwnd == instance_->lastTrackedFg_) {
                instance_->lastTrackedFg_ = nullptr;
            }
            instance_->ScheduleStateRefresh();
        }
        return;
    }

    // 仅当当前激活的前景顶层窗口本身发生尺寸/位置/最大化改变时才刷新，杜绝内部控件移动带来的无效唤醒
    if (event == EVENT_OBJECT_LOCATIONCHANGE &&
        idObject == OBJID_WINDOW &&
        idChild == CHILDID_SELF &&
        hwnd != nullptr &&
        hwnd == GetForegroundWindow()) {
        RECT wr{};
        if (GetWindowRect(hwnd, &wr)) {
            bool zoomed = (IsZoomed(hwnd) != FALSE);
            if (hwnd != instance_->lastTrackedFg_ ||
                zoomed != instance_->lastTrackedFgZoomed_ ||
                std::abs(wr.left - instance_->lastTrackedFgRect_.left) > 2 ||
                std::abs(wr.top - instance_->lastTrackedFgRect_.top) > 2 ||
                std::abs(wr.right - instance_->lastTrackedFgRect_.right) > 2 ||
                std::abs(wr.bottom - instance_->lastTrackedFgRect_.bottom) > 2) {
                instance_->lastTrackedFg_ = hwnd;
                instance_->lastTrackedFgRect_ = wr;
                instance_->lastTrackedFgZoomed_ = zoomed;
                instance_->ScheduleStateRefresh();
            }
        }
    }
}

LRESULT CALLBACK AppController::HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppController* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<AppController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hostHwnd_ = hwnd;
    } else {
        self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleHostMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppController::HandleHostMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_HOTKEY:
            if (wParam == kHotkeyLibraryId) {
                libraryWindow_.Toggle();
                return 0;
            }
            break;
        case WM_TIMER:
            if (wParam == kDebounceTimerId) {
                KillTimer(hostHwnd_, kDebounceTimerId);
                refreshTimerPending_ = false;
                RefreshDynamicState();
                return 0;
            }
            break;
        case WM_SETTINGCHANGE: {
            const wchar_t* area = reinterpret_cast<const wchar_t*>(lParam);
            bool themeChanged = (area && _wcsicmp(area, L"ImmersiveColorSet") == 0);
            if (wParam == SPI_SETDESKWALLPAPER || lParam == 0 || themeChanged) {
                dockWindow_.InvalidateBackdrop(!themeChanged);
            }
            return 0;
        }
        case WM_TIMECHANGE:
            dockWindow_.RefreshClockAndSchedule();
            return 0;
        case WM_DISPLAYCHANGE:
            dockWindow_.InvalidateBackdrop(true);
            dockWindow_.Reposition();
            RefreshDockData();
            return 0;
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                dockWindow_.InvalidateBackdrop(true);
                dockWindow_.RefreshClockAndSchedule();
                ScheduleStateRefresh();
            }
            return TRUE;
        case kMsgRescanAsync:
            RescanAndSync();
            return 0;
        case kMsgQuitGraceful:
            PostQuitMessage(0);
            return 0;
        case kMsgUpdateChecked: {
            std::optional<UpdateCheckResult> res;
            {
                std::lock_guard<std::mutex> lock(updateMutex_);
                res = std::move(pendingCheckResult_);
                pendingCheckResult_.reset();
            }
            updateChecking_ = false;
            bool wasManual = updateManualReq_;
            updateManualReq_ = false;
            if (!res) return 0;

            if (!res->succeeded) {
                SyncUpdateStatusText();
                if (wasManual || updateWindow_.IsVisible()) {
                    updateWindow_.SetErrorState(res->error);
                    if (!updateWindow_.IsVisible()) updateWindow_.Show(true);
                }
                return 0;
            }

            if (res->hasUpdate) {
                latestReleaseInfo_ = *res;
                CacheLatestVersion(res->latestVersion);
                SyncUpdateStatusText();
                if (wasManual || updateWindow_.IsVisible()) {
                    updateWindow_.SetAvailableState(res->latestVersion, res->releaseNotes);
                    if (!updateWindow_.IsVisible()) updateWindow_.Show(true);
                } else {
                    dockWindow_.ShowStatusToast(L"发现 GlazeDock 新版本 v" + res->latestVersion + L" · 右键菜单可更新");
                }
            } else {
                latestReleaseInfo_.reset();
                CacheLatestVersion({});
                SyncUpdateStatusText();
                if (wasManual || updateWindow_.IsVisible()) {
                    updateWindow_.SetUpToDateState(res->latestVersion);
                    if (!updateWindow_.IsVisible()) updateWindow_.Show(true);
                }
            }
            return 0;
        }
        case kMsgUpdateProgress: {
            uint64_t dl = 0, tot = 0;
            {
                std::lock_guard<std::mutex> lock(updateMutex_);
                dl = pendingDlBytes_;
                tot = pendingDlTotal_;
            }
            if (updateDownloading_ && latestReleaseInfo_) {
                updateWindow_.SetDownloadingState(latestReleaseInfo_->latestVersion, dl, tot);
            }
            return 0;
        }
        case kMsgUpdateDownloaded: {
            std::optional<UpdateDownloadResult> res;
            {
                std::lock_guard<std::mutex> lock(updateMutex_);
                res = std::move(pendingDownloadResult_);
                pendingDownloadResult_.reset();
            }
            updateDownloading_ = false;
            SyncUpdateStatusText();
            if (!res) return 0;

            if (res->succeeded) {
                downloadedUpdateExe_ = res->downloadedExePath;
                updateWindow_.SetReadyToInstallState(res->version, res->sha256Verified);
                if (!updateWindow_.IsVisible()) updateWindow_.Show(true);
            } else {
                updateWindow_.SetErrorState(res->error);
                if (!updateWindow_.IsVisible()) updateWindow_.Show(true);
            }
            return 0;
        }
        case kMsgTrayCallback: {
            UINT evt = LOWORD(lParam);
            if (evt == WM_LBUTTONUP || evt == WM_LBUTTONDBLCLK) {
                libraryWindow_.Toggle();
            } else if (evt == WM_RBUTTONUP || evt == WM_CONTEXTMENU) {
                ShowTrayMenu();
            }
            return 0;
        }
        default:
            if (msgTaskbarCreated_ != 0 && msg == msgTaskbarCreated_) {
                trayAdded_ = false;
                InitTrayIcon();
                return 0;
            }
            break;
    }
    return DefWindowProcW(hostHwnd_, msg, wParam, lParam);
}

void AppController::ScheduleStateRefresh() {
    if (!hostHwnd_ || refreshTimerPending_) return;
    refreshTimerPending_ = true;
    SetTimer(hostHwnd_, kDebounceTimerId, 90, nullptr);
}

void AppController::RefreshDynamicState() {
    if (!dockWindow_.IsContextMenuOpen()) {
        RECT monRect{}, capRect{};
        dockWindow_.GetMonitorAndCapsuleScreenRect(monRect, capRect);
        HWND topOverlay = FindFullscreenTopmostOverlay(monRect);
        dockWindow_.YieldBelowWindow(topOverlay);
        if (topOverlay != nullptr) {
            if (libraryWindow_.IsVisible()) libraryWindow_.YieldBelowWindow(topOverlay);
            if (controlCenterWindow_.IsVisible()) controlCenterWindow_.YieldBelowWindow(topOverlay);
            if (updateWindow_.IsVisible()) updateWindow_.YieldBelowWindow(topOverlay);
        } else {
            WindowOcclusionState occ = GetForegroundOcclusionState(monRect, capRect);
            dockWindow_.SetOcclusionState(occ);
        }
    }
    RefreshDockData();
}

void AppController::RefreshDockData() {
    std::unordered_set<std::string> runningIds;
    std::unordered_set<std::string> visibleRunningIds;
    std::string activeAppId;
    std::vector<AppEntry> extras;
    auto dynamicIds = GetDynamicRecentOrRunningAppIds(config_, 3, &runningIds, &activeAppId, &extras, &visibleRunningIds);
    for (auto& ex : extras) {
        auto it = runtimeMetaCache_.find(ex.id);
        if (it != runtimeMetaCache_.end()) {
            ex.needsBackingPlate = it->second.needsBackingPlate;
            ex.launchCount = it->second.launchCount;
            ex.lastLaunchTime = it->second.lastLaunchTime;
        } else {
            iconCache_.ExtractSingleIcon(ex, renderDevice_.WicFactory(), false);
            runtimeMetaCache_[ex.id] = ex;
        }
    }
    runtimeExtraApps_ = std::move(extras);

    // 汇总并排序全部正在运行的应用（排序：前台激活 > 有可见桌面窗口 > 后台托盘常驻）
    std::vector<AppEntry> runningAppsOrdered;
    std::unordered_set<std::string> seenRunIds;
    auto pushIfRunning = [&](const AppEntry& e) {
        if (!runningIds.count(e.id) || !seenRunIds.insert(e.id).second) return;
        runningAppsOrdered.push_back(e);
    };
    for (const auto& a : config_.apps) pushIfRunning(a);
    for (const auto& ex : runtimeExtraApps_) pushIfRunning(ex);

    std::stable_sort(runningAppsOrdered.begin(), runningAppsOrdered.end(), [&](const AppEntry& a, const AppEntry& b) {
        bool aAct = (!activeAppId.empty() && a.id == activeAppId);
        bool bAct = (!activeAppId.empty() && b.id == activeAppId);
        if (aAct != bAct) return aAct > bAct;
        bool aVis = visibleRunningIds.count(a.id) > 0;
        bool bVis = visibleRunningIds.count(b.id) > 0;
        if (aVis != bVis) return aVis > bVis;
        if (a.lastLaunchTime != b.lastLaunchTime) return a.lastLaunchTime > b.lastLaunchTime;
        if (a.launchCount != b.launchCount) return a.launchCount > b.launchCount;
        return ToLowerUtf8(a.name) < ToLowerUtf8(b.name);
    });

    dockWindow_.UpdateItems(config_, configRevision_, dynamicIds, runningIds, activeAppId, runtimeExtraApps_, runningAppsOrdered);
    libraryWindow_.SetConfig(&config_);
    libraryWindow_.SetRunningApps(runningAppsOrdered, activeAppId);
}

void AppController::RescanAndSync() {
    ScanAndMergeApps(config_);
    iconCache_.ExtractMissingIcons(config_.apps, renderDevice_.WicFactory(), false);
    ++configRevision_;
    SaveConfig(config_, GetConfigPath());
    RefreshDockData();
}

void AppController::RecoverGraphicsDevice() {
    if (recovering_) return;
    recovering_ = true;

    iconCache_.InvalidateDeviceBitmaps();
    if (renderDevice_.Recreate()) {
        dockWindow_.RecreateSurface();
        libraryWindow_.RecreateSurface();
        controlCenterWindow_.RecreateSurface();
        updateWindow_.RecreateSurface();
        RefreshDockData();
    }

    recovering_ = false;
}

AppEntry* AppController::FindAppMutable(const std::string& appId) {
    for (auto& a : config_.apps) {
        if (a.id == appId) return &a;
    }
    return nullptr;
}

const AppEntry* AppController::FindAppOrRuntime(const std::string& appId) const {
    for (const auto& a : config_.apps) {
        if (a.id == appId) return &a;
    }
    for (const auto& a : runtimeExtraApps_) {
        if (a.id == appId) return &a;
    }
    return nullptr;
}

void AppController::OnLaunchApp(const std::string& appId) {
    AppEntry* app = FindAppMutable(appId);
    if (app) {
        AppActivateResult res = ActivateOrToggleAppEx(*app, false);
        if (res == AppActivateResult::ElevatedTrayBlocked) {
            dockWindow_.ShowStatusToast(Utf8ToWide(app->name) + L" 已在托盘以管理员运行 · 请从系统托盘打开");
            return;
        }
        if (res == AppActivateResult::Activated ||
            res == AppActivateResult::Minimized ||
            res == AppActivateResult::LaunchedNew) {
            ++configRevision_;
            SaveConfig(config_, GetConfigPath());
            ScheduleStateRefresh();
        }
        return;
    }
    for (auto& ex : runtimeExtraApps_) {
        if (ex.id == appId) {
            AppActivateResult res = ActivateOrToggleAppEx(ex, false);
            if (res == AppActivateResult::ElevatedTrayBlocked) {
                dockWindow_.ShowStatusToast(Utf8ToWide(ex.name) + L" 已在托盘以管理员运行 · 请从系统托盘打开");
                return;
            }
            if (res == AppActivateResult::Activated ||
                res == AppActivateResult::Minimized ||
                res == AppActivateResult::LaunchedNew) {
                runtimeMetaCache_[ex.id] = ex;
            }
            ScheduleStateRefresh();
            return;
        }
    }
}

void AppController::OnLaunchOrToggleApp(const std::string& appId) {
    AppEntry* app = FindAppMutable(appId);
    if (app) {
        AppActivateResult res = ActivateOrToggleAppEx(*app, true);
        if (res == AppActivateResult::ElevatedTrayBlocked) {
            dockWindow_.ShowStatusToast(Utf8ToWide(app->name) + L" 已在托盘以管理员运行 · 请从系统托盘打开");
            return;
        }
        if (res == AppActivateResult::Activated ||
            res == AppActivateResult::Minimized ||
            res == AppActivateResult::LaunchedNew) {
            ++configRevision_;
            SaveConfig(config_, GetConfigPath());
            ScheduleStateRefresh();
        }
        return;
    }
    for (auto& ex : runtimeExtraApps_) {
        if (ex.id == appId) {
            AppActivateResult res = ActivateOrToggleAppEx(ex, true);
            if (res == AppActivateResult::ElevatedTrayBlocked) {
                dockWindow_.ShowStatusToast(Utf8ToWide(ex.name) + L" 已在托盘以管理员运行 · 请从系统托盘打开");
                return;
            }
            if (res == AppActivateResult::Activated ||
                res == AppActivateResult::Minimized ||
                res == AppActivateResult::LaunchedNew) {
                runtimeMetaCache_[ex.id] = ex;
            }
            ScheduleStateRefresh();
            return;
        }
    }
}

void AppController::OnLaunchNewInstance(const std::string& appId) {
    AppEntry* app = FindAppMutable(appId);
    if (app) {
        if (LaunchNewAppInstance(*app, true)) {
            ++configRevision_;
            SaveConfig(config_, GetConfigPath());
            ScheduleStateRefresh();
        }
        return;
    }
    for (auto& ex : runtimeExtraApps_) {
        if (ex.id == appId) {
            if (LaunchNewAppInstance(ex, true)) {
                runtimeMetaCache_[ex.id] = ex;
            }
            ScheduleStateRefresh();
            return;
        }
    }
}

std::vector<AppWindowInfo> AppController::OnGetAppWindows(const std::string& appId) const {
    if (const AppEntry* app = FindAppOrRuntime(appId)) {
        return FindAppWindowsForEntry(*app);
    }
    return {};
}

void AppController::OnActivateWindow(HWND hwnd) {
    if (ActivateSpecificWindow(hwnd)) {
        ScheduleStateRefresh();
    }
}

void AppController::OnMinimizeOrRestoreApp(const std::string& appId) {
    if (const AppEntry* app = FindAppOrRuntime(appId)) {
        MinimizeOrRestoreAppEntry(*app);
        ScheduleStateRefresh();
    }
}

void AppController::OnCloseApp(const std::string& appId) {
    if (const AppEntry* app = FindAppOrRuntime(appId)) {
        CloseAppEntry(*app);
        ScheduleStateRefresh();
    }
}

void AppController::OnTogglePin(const std::string& appId, bool pin) {
    if (pin && !FindAppMutable(appId)) {
        // 若用户从 Dock 动态区固定一个尚未加入 config_.apps 的运行时外部应用，先持久收入 config_.apps
        const AppEntry* extra = nullptr;
        for (const auto& ex : runtimeExtraApps_) {
            if (ex.id == appId) {
                extra = &ex;
                break;
            }
        }
        if (!extra) {
            auto itMeta = runtimeMetaCache_.find(appId);
            if (itMeta != runtimeMetaCache_.end()) {
                extra = &itMeta->second;
            }
        }
        if (extra) {
            config_.apps.push_back(*extra);
        }
    }

    auto& pins = config_.pinnedIds;
    auto it = std::find(pins.begin(), pins.end(), appId);
    if (pin && it == pins.end()) {
        // 文件资源管理器对齐 macOS Finder，固定时放到最左侧
        const AppEntry* entry = FindAppOrRuntime(appId);
        if (entry && IsExplorerAppEntry(*entry)) {
            pins.insert(pins.begin(), appId);
        } else {
            pins.push_back(appId);
        }
    } else if (!pin && it != pins.end()) {
        pins.erase(it);
    }
    ++configRevision_;
    SaveConfig(config_, GetConfigPath());
    RefreshDockData();
}

void AppController::OnResetDefaultPins() {
    auto preset = BuildPresetPinnedIds(config_.apps, 14);
    if (preset.empty()) return;
    config_.pinnedIds = std::move(preset);
    ++configRevision_;
    SaveConfig(config_, GetConfigPath());
    RefreshDockData();
    dockWindow_.ShowStatusToast(L"已恢复 macOS 风格 14 项默认固定布局");
}

void AppController::OnPinnedOrderChanged(const std::vector<std::string>& newOrder) {
    config_.pinnedIds = newOrder;
    ++configRevision_;
    SaveConfig(config_, GetConfigPath());
    RefreshDockData();
}

void AppController::OnMoveCategory(const std::string& appId, const std::string& newCat) {
    if (AppEntry* app = FindAppMutable(appId)) {
        app->category = newCat;
        app->categoryLocked = true;
        ++configRevision_;
        SaveConfig(config_, GetConfigPath());
        RefreshDockData();
    }
}

void AppController::OnSetHidden(const std::string& appId, bool hidden) {
    if (AppEntry* app = FindAppMutable(appId)) {
        app->hidden = hidden;
        if (hidden) {
            auto& pins = config_.pinnedIds;
            pins.erase(std::remove(pins.begin(), pins.end(), appId), pins.end());
        }
        ++configRevision_;
        SaveConfig(config_, GetConfigPath());
        RefreshDockData();
    }
}

void AppController::OnOpenFileLocation(const std::string& appId) {
    if (const AppEntry* app = FindAppOrRuntime(appId)) {
        OpenAppFileLocation(*app);
    }
}

void AppController::OnOpenConfigDir() {
    std::wstring dirW = GetDataDir().wstring();
    ShellExecuteW(nullptr, L"open", dirW.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void AppController::ApplyImmersiveDesktop(bool enable) {
    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND hDefView = FindDesktopDefViewWindow();

    if (!hasSavedDesktopState_) {
        if (hTaskbar) {
            APPBARDATA abd{};
            abd.cbSize = sizeof(abd);
            abd.hWnd = hTaskbar;
            origTaskbarState_ = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
        }
        if (hDefView) {
            origDesktopIconsVisible_ = (IsWindowVisible(hDefView) != FALSE);
        }
        hasSavedDesktopState_ = true;
    }

    if (enable) {
        if (hTaskbar) {
            APPBARDATA abd{};
            abd.cbSize = sizeof(abd);
            abd.hWnd = hTaskbar;
            abd.lParam = static_cast<LPARAM>(origTaskbarState_ | ABS_AUTOHIDE);
            SHAppBarMessage(ABM_SETSTATE, &abd);
        }
        if (hDefView && IsWindowVisible(hDefView)) {
            ShowWindow(hDefView, SW_HIDE);
        }
        immersiveApplied_ = true;
    } else {
        RestoreImmersiveDesktop();
    }

    dockWindow_.SetImmersiveEnabled(enable);
    dockWindow_.Reposition();
    dockWindow_.InvalidateBackdrop();
}

void AppController::RestoreImmersiveDesktop() {
    if (!hasSavedDesktopState_ || !immersiveApplied_) return;

    if (HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = hTaskbar;
        abd.lParam = static_cast<LPARAM>(origTaskbarState_);
        SHAppBarMessage(ABM_SETSTATE, &abd);
    }
    if (origDesktopIconsVisible_) {
        if (HWND hDefView = FindDesktopDefViewWindow()) {
            ShowWindow(hDefView, SW_SHOWNA);
        }
    }
    immersiveApplied_ = false;
}

void AppController::OnToggleImmersive() {
    config_.immersiveMode = !config_.immersiveMode;
    ApplyImmersiveDesktop(config_.immersiveMode);
    SaveConfig(config_, GetConfigPath());
}

void AppController::OnToggleTaskbarWidgets() {
    config_.showTaskbarWidgets = !config_.showTaskbarWidgets;
    dockWindow_.SetShowTaskbarWidgets(config_.showTaskbarWidgets);
    SaveConfig(config_, GetConfigPath());
}

void AppController::OnToggleDesktopOnlyApps() {
    config_.desktopOnlyApps = !config_.desktopOnlyApps;
    dockWindow_.SetDesktopOnlyAppsEnabled(config_.desktopOnlyApps);
    RescanAndSync();
}

void AppController::OnToggleFoldRunningIntoStack() {
    config_.foldRunningIntoStack = !config_.foldRunningIntoStack;
    dockWindow_.SetFoldRunningIntoStack(config_.foldRunningIntoStack);
    SaveConfig(config_, GetConfigPath());
}

void AppController::OnToggleAutoStart() {
    bool target = !IsAutoStartEnabled();
    bool ok = SetAutoStartEnabled(target);
    bool actual = IsAutoStartEnabled();
    dockWindow_.SetAutoStartEnabled(actual);
    if (!ok) {
        dockWindow_.ShowStatusToast(L"设置开机自动启动失败（请检查启动目录权限）");
        return;
    }
    dockWindow_.ShowStatusToast(actual ? L"已开启开机自动启动" : L"已关闭开机自动启动");
}

void AppController::OnOpenTaskbarSettings() {
    ShellExecuteW(nullptr, L"open", L"ms-settings:taskbar", nullptr, nullptr, SW_SHOWNORMAL);
}

void AppController::SyncUpdateStatusText() {
    if (updateChecking_) {
        dockWindow_.SetUpdateStatusLabel(L"检查中");
    } else if (updateDownloading_) {
        dockWindow_.SetUpdateStatusLabel(L"下载中");
    } else if (!downloadedUpdateExe_.empty() && latestReleaseInfo_) {
        dockWindow_.SetUpdateStatusLabel(L"v" + latestReleaseInfo_->latestVersion + L" 就绪");
    } else if (latestReleaseInfo_ && latestReleaseInfo_->hasUpdate) {
        dockWindow_.SetUpdateStatusLabel(L"新版本 v" + latestReleaseInfo_->latestVersion);
    } else {
        dockWindow_.SetUpdateStatusLabel({});
    }
}

void AppController::OnCheckUpdates() {
    if (updateDownloading_ && latestReleaseInfo_) {
        uint64_t dl = 0, tot = 0;
        {
            std::lock_guard<std::mutex> lock(updateMutex_);
            dl = pendingDlBytes_;
            tot = pendingDlTotal_;
        }
        updateWindow_.SetDownloadingState(latestReleaseInfo_->latestVersion, dl, tot);
        updateWindow_.Show(true);
        return;
    }
    if (!downloadedUpdateExe_.empty() && latestReleaseInfo_) {
        updateWindow_.SetReadyToInstallState(latestReleaseInfo_->latestVersion, true);
        updateWindow_.Show(true);
        return;
    }
    StartUpdateCheck(true);
}

void AppController::StartUpdateCheck(bool manual) {
    if (updateChecking_) {
        if (manual) {
            updateManualReq_ = true;
            updateWindow_.SetCheckingState();
            updateWindow_.Show(true);
        }
        return;
    }
    if (updateDownloading_) return;
    if (!manual && !IsUpdateCheckDueToday()) return;

    if (updateWorker_.joinable()) {
        updateWorker_.join();
    }
    RecordUpdateCheckToday();
    updateChecking_ = true;
    updateManualReq_ = manual;
    SyncUpdateStatusText();

    if (manual) {
        updateWindow_.SetCheckingState();
        updateWindow_.Show(true);
    }

    HWND target = hostHwnd_;
    try {
        updateWorker_ = std::thread([this, target]() {
            UpdateCheckResult res = CheckLatestRelease();
            {
                std::lock_guard<std::mutex> lock(updateMutex_);
                pendingCheckResult_ = std::move(res);
            }
            PostMessageW(target, kMsgUpdateChecked, 0, 0);
        });
    } catch (...) {
        updateChecking_ = false;
        SyncUpdateStatusText();
        if (manual) {
            updateWindow_.SetErrorState(L"无法启动后台更新检测线程。");
            updateWindow_.Show(true);
        }
    }
}

void AppController::StartUpdateDownload() {
    if (updateDownloading_ || updateChecking_) return;
    if (!latestReleaseInfo_ || !latestReleaseInfo_->hasUpdate) {
        StartUpdateCheck(true);
        return;
    }

    if (updateWorker_.joinable()) {
        updateWorker_.join();
    }
    updateDownloading_ = true;
    {
        std::lock_guard<std::mutex> lock(updateMutex_);
        pendingDlBytes_ = 0;
        pendingDlTotal_ = 0;
    }
    SyncUpdateStatusText();
    updateWindow_.SetDownloadingState(latestReleaseInfo_->latestVersion, 0, 0);
    if (!updateWindow_.IsVisible()) updateWindow_.Show(true);

    UpdateCheckResult infoCopy = *latestReleaseInfo_;
    HWND target = hostHwnd_;
    try {
        updateWorker_ = std::thread([this, target, infoCopy]() {
            ULONGLONG lastPostMs = 0;
            UpdateDownloadResult res = DownloadVerifiedUpdate(
                infoCopy,
                [this, target, &lastPostMs](uint64_t dl, uint64_t tot) {
                    {
                        std::lock_guard<std::mutex> lock(updateMutex_);
                        pendingDlBytes_ = dl;
                        pendingDlTotal_ = tot;
                    }
                    ULONGLONG now = GetTickCount64();
                    if (now - lastPostMs >= 50 || (tot > 0 && dl >= tot)) {
                        lastPostMs = now;
                        PostMessageW(target, kMsgUpdateProgress, 0, 0);
                    }
                });
            {
                std::lock_guard<std::mutex> lock(updateMutex_);
                pendingDownloadResult_ = std::move(res);
            }
            PostMessageW(target, kMsgUpdateDownloaded, 0, 0);
        });
    } catch (...) {
        updateDownloading_ = false;
        SyncUpdateStatusText();
        updateWindow_.SetErrorState(L"无法启动后台下载线程。");
    }
}

void AppController::OnRestartAndApplyUpdate() {
    if (downloadedUpdateExe_.empty()) return;
    std::wstring errW;
    if (ApplyDownloadedUpdateAndRestart(downloadedUpdateExe_, errW)) {
        PostQuitMessage(0);
    } else {
        updateWindow_.SetErrorState(errW);
    }
}

void AppController::InitTrayIcon() {
    if (!hostHwnd_ || trayAdded_) return;
    if (!trayIcon_) {
        trayIcon_ = CreateGlazeDockTrayIcon(hInst_);
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hostHwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kMsgTrayCallback;
    nid.hIcon = trayIcon_;
    wcsncpy_s(nid.szTip, L"GlazeDock (左键打开 App 资源库 / 右键菜单)", _TRUNCATE);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        trayAdded_ = true;
    }
}

void AppController::RemoveTrayIcon() {
    if (trayAdded_ && hostHwnd_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hostHwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        trayAdded_ = false;
    }
    if (trayIcon_) {
        DestroyIcon(trayIcon_);
        trayIcon_ = nullptr;
    }
}

void AppController::ShowTrayMenu() {
    if (!hostHwnd_) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCmdTrayOpenLib, L"打开 App 资源库");
    AppendMenuW(menu, MF_STRING | (config_.immersiveMode ? MF_CHECKED : 0),
                kCmdTrayToggleImmersive, L"沉浸桌面模式（自动隐藏任务栏与桌面图标）");
    AppendMenuW(menu, MF_STRING | (config_.showTaskbarWidgets ? MF_CHECKED : 0),
                kCmdTrayToggleWidgets, L"显示任务栏时钟与音量微区");
    AppendMenuW(menu, MF_STRING | (config_.desktopOnlyApps ? MF_CHECKED : 0),
                kCmdTrayToggleDesktopOnly, L"资源库仅显示桌面应用");
    AppendMenuW(menu, MF_STRING | (config_.foldRunningIntoStack ? MF_CHECKED : 0),
                kCmdTrayFoldRunning, L"将运行中应用收纳进「正在运行」叠层");
    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0),
                kCmdTrayToggleAutoStart, L"开机自动启动");
    AppendMenuW(menu, MF_STRING, kCmdTrayResetPins, L"恢复默认常用固定布局 (14 项)");
    AppendMenuW(menu, MF_STRING, kCmdTrayRescan, L"重新扫描应用");
    AppendMenuW(menu, MF_STRING, kCmdTrayOpenConfig, L"打开配置目录");
    {
        std::wstring updLabel = L"检查更新\t当前 v";
        updLabel += GLAZEDOCK_VERSION;
        if (updateChecking_) updLabel += L" · 检查中";
        else if (updateDownloading_) updLabel += L" · 下载中";
        else if (latestReleaseInfo_ && latestReleaseInfo_->hasUpdate) updLabel += L" · 新版本";
        AppendMenuW(menu, MF_STRING, kCmdTrayCheckUpdates, updLabel.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdTrayExit, L"退出 GlazeDock");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hostHwnd_);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                pt.x, pt.y, hostHwnd_, nullptr);
    PostMessageW(hostHwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case kCmdTrayOpenLib:
            libraryWindow_.Toggle();
            break;
        case kCmdTrayToggleImmersive:
            OnToggleImmersive();
            break;
        case kCmdTrayToggleWidgets:
            OnToggleTaskbarWidgets();
            break;
        case kCmdTrayToggleDesktopOnly:
            OnToggleDesktopOnlyApps();
            break;
        case kCmdTrayFoldRunning:
            OnToggleFoldRunningIntoStack();
            break;
        case kCmdTrayToggleAutoStart:
            OnToggleAutoStart();
            break;
        case kCmdTrayResetPins:
            OnResetDefaultPins();
            break;
        case kCmdTrayRescan:
            RescanAndSync();
            break;
        case kCmdTrayOpenConfig:
            OnOpenConfigDir();
            break;
        case kCmdTrayCheckUpdates:
            OnCheckUpdates();
            break;
        case kCmdTrayExit:
            PostQuitMessage(0);
            break;
        default:
            break;
    }
}

bool RequestExistingInstanceQuit(DWORD waitMs) {
    HWND existing = FindWindowW(kHostClassName, nullptr);
    if (!existing) return true;
    PostMessageW(existing, kMsgQuitGraceful, 0, 0);
    ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < waitMs) {
        if (!FindWindowW(kHostClassName, nullptr)) return true;
        Sleep(40);
    }
    return FindWindowW(kHostClassName, nullptr) == nullptr;
}

} // namespace gd
