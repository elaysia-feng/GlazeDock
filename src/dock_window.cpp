#include "dock_window.hpp"
#include "resource.h"
#include "system_status.hpp"
#include "update_version.hpp"
#include "utf_util.hpp"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gd {

namespace {

constexpr wchar_t kDockClassName[] = L"GlazeDockBarWindowClass";
constexpr wchar_t kPeekClassName[] = L"GlazeDockPeekEdgeClass";

constexpr UINT_PTR kDockAnimTimerId = 1001;
constexpr UINT_PTR kClockTimerId = 1002;
constexpr UINT_PTR kPeekHideTimerId = 1003;
constexpr UINT_PTR kToastTimerId = 1004;

// 菜单命令 ID
constexpr UINT kCmdPinToggle = 2001;
constexpr UINT kCmdNewInstance = 2002;
constexpr UINT kCmdMinimizeApp = 2003;
constexpr UINT kCmdCloseApp = 2004;
constexpr UINT kCmdOpenLocation = 2005;
constexpr UINT kCmdToggleMute = 2006;
constexpr UINT kCmdSoundSettings = 2007;
constexpr UINT kCmdToggleImmersive = 2008;
constexpr UINT kCmdToggleTaskbarWidgets = 2009;
constexpr UINT kCmdTaskbarSettings = 2010;
constexpr UINT kCmdRescan = 2011;
constexpr UINT kCmdOpenConfigDir = 2012;
constexpr UINT kCmdExit = 2013;
constexpr UINT kCmdToggleDesktopOnly = 2014;
constexpr UINT kCmdActivateApp = 2015;
constexpr UINT kCmdResetDefaultPins = 2016;
constexpr UINT kCmdToggleFoldRunning = 2017;
constexpr UINT kCmdToggleAutoStart = 2018;
constexpr UINT kCmdCheckUpdates = 2019;
constexpr UINT kCmdWinSelectBase = 2100;
constexpr UINT kCmdPinPickBase = 2300;   // 「常驻栏」自定义固定应用：2300 ~ 2899
constexpr UINT kCmdPinPickMax = 600;

// 视觉与物理动效基准常量（DIP）—— 对齐 macOS 默认 Dock 尺寸，并在超宽时按工作区动态等比收缩
constexpr float kBaseIconSize = 60.0f;
constexpr float kBaseIconGap = 13.0f;
constexpr float kBaseIconRadius = 15.0f;
constexpr float kBaseCapsulePadX = 20.0f;
constexpr float kBaseCapsuleHeight = 86.0f;
constexpr float kBottomMargin = 14.0f;
constexpr float kWinHeightDip = 244.0f;
constexpr float kBaseSidePadDip = 128.0f;
constexpr float kBaseSeparatorSlotW = 18.0f;
constexpr float kBaseVolumeSlotW = 56.0f;
constexpr float kBaseClockSlotW = 82.0f;
constexpr float kBaseDesktopSlotW = 16.0f;
constexpr float kHoverScaleMax = 1.48f;         // macOS 经典 60 -> 88.8 DIP
constexpr float kBaseMagnifyRadiusDip = 172.0f; // 余弦钟形影响半径
constexpr float kSlideDistanceDip = 112.0f;     // 自动隐藏滑出底边距离
constexpr float kPi = 3.14159265f;

} // namespace

UINT ComputeMsToNextMinute(WORD second, WORD milliseconds) {
    int sec = std::clamp(static_cast<int>(second), 0, 59);
    int ms = std::clamp(static_cast<int>(milliseconds), 0, 999);
    int rem = (60 - sec) * 1000 - ms + 50;
    return static_cast<UINT>(std::max(80, rem));
}

namespace {

float EaseOutBackDock(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = t - 1.0f;
    constexpr float c1 = 1.48f;
    constexpr float c3 = c1 + 1.0f;
    return std::clamp(1.0f + c3 * u * u * u + c1 * u * u, 0.0f, 1.08f);
}

std::wstring EscapeMenuAmpersands(const std::wstring& src) {
    std::wstring out;
    out.reserve(src.size() + 4);
    for (wchar_t ch : src) {
        if (ch == L'&') out.push_back(L'&');
        out.push_back(ch);
    }
    return out;
}

} // namespace

float ComputeCosineMagnification(float distDip, float radiusDip) {
    if (radiusDip <= 0.001f) return 0.0f;
    float d = std::abs(distDip);
    if (d >= radiusDip) return 0.0f;
    float u = d / radiusDip;
    return 0.5f * std::cos(u * kPi) + 0.5f;
}

float ComputeMacBounceOffsetDip(float phase) {
    if (phase <= 0.0f || phase >= 1.0f) return 0.0f;
    // macOS 经典三段重力衰减弹跳：第一跳 38 DIP -> 第二跳 21 DIP -> 第三跳 9.5 DIP
    if (phase < 0.44f) {
        float u = phase / 0.44f;
        return 4.0f * u * (1.0f - u) * 38.0f;
    }
    if (phase < 0.76f) {
        float u = (phase - 0.44f) / 0.32f;
        return 4.0f * u * (1.0f - u) * 21.0f;
    }
    float u = (phase - 0.76f) / 0.24f;
    return 4.0f * u * (1.0f - u) * 9.5f;
}

float ComputeDockFitScale(float naturalCapsuleW, float workWidthDip) {
    if (naturalCapsuleW <= 1.0f || workWidthDip <= 1.0f) return 1.0f;
    float maxCapW = std::max(480.0f, workWidthDip * 0.90f);
    if (naturalCapsuleW <= maxCapW) return 1.0f;
    return std::clamp(maxCapW / naturalCapsuleW, 0.56f, 1.0f);
}

DockWindow::~DockWindow() {
    Destroy();
}

bool DockWindow::Create(HINSTANCE hInst, RenderDevice& device, IconCache& icons, Callbacks callbacks) {
    hInst_ = hInst;
    device_ = &device;
    icons_ = &icons;
    callbacks_ = std::move(callbacks);

    HICON hAppIconBig = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON hAppIconSm = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DockWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIcon = hAppIconBig;
    wc.hIconSm = hAppIconSm;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kDockClassName;
    RegisterClassExW(&wc);

    WNDCLASSEXW pwc{};
    pwc.cbSize = sizeof(pwc);
    pwc.lpfnWndProc = DockWindow::PeekWndProc;
    pwc.hInstance = hInst;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.lpszClassName = kPeekClassName;
    RegisterClassExW(&pwc);

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
    hwnd_ = CreateWindowExW(
        exStyle,
        kDockClassName,
        L"GlazeDock",
        WS_POPUP,
        0, 0, 400, 244,
        nullptr,
        nullptr,
        hInst,
        this);
    if (!hwnd_) return false;

    peekHwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kPeekClassName,
        L"GlazeDockPeekEdge",
        WS_POPUP,
        0, 0, 520, 5,
        nullptr,
        nullptr,
        hInst,
        this);
    if (peekHwnd_) {
        SetLayeredWindowAttributes(peekHwnd_, 0, 1, LWA_ALPHA);
    }

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;

    if (!surface_.Initialize(*device_, hwnd_, 400, 244, dpi_)) {
        Destroy();
        return false;
    }

    RefreshSystemWidgetsData();
    ScheduleNextMinuteClockTimer();
    RebuildLayoutAndPosition();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    RequestRender();
    return true;
}

void DockWindow::ClearDeviceCachedResources() {
    noiseBrush_.Reset();
    blurredBackdrop_.Reset();
    wallpaperFullCache_.Reset();
    fmtTip_.Reset();
    fmtClockTime_.Reset();
    fmtClockDate_.Reset();
    fmtBadge_.Reset();
}

void DockWindow::Destroy() {
    StopAnimTimer();
    if (hwnd_) {
        KillTimer(hwnd_, kClockTimerId);
        KillTimer(hwnd_, kPeekHideTimerId);
        KillTimer(hwnd_, kToastTimerId);
    }
    ClearDeviceCachedResources();
    surface_.Shutdown();
    if (peekHwnd_) {
        DestroyWindow(peekHwnd_);
        peekHwnd_ = nullptr;
    }
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void DockWindow::InvalidateBackdrop(bool reloadWallpaper) {
    if (reloadWallpaper) {
        wallpaperFullCache_.Reset();
        wallpaperDirty_ = true;
    }
    blurredBackdrop_.Reset();
    backdropDirty_ = true;
    paletteDirty_ = true;
    needsPostPaintTrim_ = true;
    RequestRender();
}

void DockWindow::RefreshClockAndSchedule() {
    if (!showTaskbarWidgets_) return;
    RefreshSystemWidgetsData();
    ScheduleNextMinuteClockTimer();
    RequestRender();
}

void DockWindow::RefreshAudioStatus() {
    GetSystemAudioState(audioLevel_, audioMuted_);
    RequestRender();
}

void DockWindow::ShowStatusToast(const std::wstring& text, UINT durationMs) {
    if (!hwnd_) return;
    if (!text.empty()) {
        toastTextW_ = text;
        toastVisible_ = true;
        SetTimer(hwnd_, kToastTimerId, std::max<UINT>(800, durationMs), nullptr);
    } else {
        toastVisible_ = false;
        KillTimer(hwnd_, kToastTimerId);
    }
    StartAnimTimer();
    RequestRender();
}

void DockWindow::TriggerStartupEntrance() {
    if (!hwnd_) return;
    if (occlusionState_ == WindowOcclusionState::None || peeking_) {
        startupActive_ = true;
        startupAnim_ = 0.0f;
        StartAnimTimer();
        RequestRender();
    }
}

void DockWindow::SetFoldRunningIntoStack(bool fold) {
    if (foldRunningIntoStack_ == fold) return;
    foldRunningIntoStack_ = fold;
    RebuildLayoutAndPosition();
    RequestRender();
}

void DockWindow::SetFolderOpenState(bool libraryOpen, bool runningOpen) {
    if (libraryOpenState_ == libraryOpen && runningOpenState_ == runningOpen) return;
    libraryOpenState_ = libraryOpen;
    runningOpenState_ = runningOpen;
    StartAnimTimer();
}

void DockWindow::SetShowTaskbarWidgets(bool show) {
    if (showTaskbarWidgets_ == show) return;
    showTaskbarWidgets_ = show;
    if (showTaskbarWidgets_) {
        RefreshSystemWidgetsData();
        ScheduleNextMinuteClockTimer();
    } else if (hwnd_) {
        KillTimer(hwnd_, kClockTimerId);
    }
    RebuildLayoutAndPosition();
    RequestRender();
}

bool DockWindow::RecreateSurface() {
    if (!hwnd_ || !device_) return false;
    ClearDeviceCachedResources();
    wallpaperDirty_ = true;
    backdropDirty_ = true;
    paletteDirty_ = true;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    UINT w = std::max<UINT>(1, static_cast<UINT>(rc.right - rc.left));
    UINT h = std::max<UINT>(1, static_cast<UINT>(rc.bottom - rc.top));
    if (!surface_.Initialize(*device_, hwnd_, w, h, dpi_)) return false;
    RebuildLayoutAndPosition();
    RequestRender();
    return true;
}

void DockWindow::GetMonitorAndCapsuleScreenRect(RECT& outMonRect, RECT& outCapsuleScreenRect) const {
    outMonRect = monitorRectPx_;
    outCapsuleScreenRect = stableCapsuleScreenRectPx_;
}

void DockWindow::UpdatePeekBarState() {
    if (!peekHwnd_) return;
    bool dockVisible = (hwnd_ && IsWindowVisible(hwnd_));
    bool shouldShowPeek = !yieldToOverlay_ &&
                          (occlusionState_ == WindowOcclusionState::OverlapOrMaximized) &&
                          !peeking_ && !dockVisible;
    if (shouldShowPeek) {
        float scale = dpi_ / 96.0f;
        int wPx = std::max(320, static_cast<int>(std::lround((capsuleRect_.right - capsuleRect_.left) * scale)));
        int hPx = std::max(4, static_cast<int>(std::lround(5.0f * scale)));
        bool taskbarAutoHidden = (workRectPx_.bottom >= monitorRectPx_.bottom - 4);
        int bottomEdgeY = taskbarAutoHidden ? monitorRectPx_.bottom : workRectPx_.bottom;
        int cx = (monitorRectPx_.left + monitorRectPx_.right) / 2;
        int x = cx - wPx / 2;
        int y = bottomEdgeY - hPx;
        SetWindowPos(peekHwnd_, nullptr, x, y, wPx, hPx,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(peekHwnd_, SW_HIDE);
    }
}

void DockWindow::YieldBelowWindow(HWND overlayHwnd) {
    if (overlayHwnd != nullptr && IsWindow(overlayHwnd)) {
        yieldToOverlay_ = true;
        UpdatePeekBarState();
        if (hwnd_) {
            SetWindowPos(hwnd_, overlayHwnd, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return;
    }
    if (yieldToOverlay_) {
        yieldToOverlay_ = false;
        UpdatePeekBarState();
    }
}

void DockWindow::SetOcclusionState(WindowOcclusionState state) {
    if (occlusionState_ == state) return;
    occlusionState_ = state;

    if (state == WindowOcclusionState::None) {
        peeking_ = false;
        if (hwnd_) KillTimer(hwnd_, kPeekHideTimerId);
        targetVisibilityAlpha_ = 1.0f;
        targetSlideProgress_ = 0.0f;
        if (hwnd_) {
            ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
            SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                         SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        UpdatePeekBarState();
    } else if (state == WindowOcclusionState::ExclusiveFullscreen) {
        peeking_ = false;
        if (hwnd_) KillTimer(hwnd_, kPeekHideTimerId);
        targetVisibilityAlpha_ = 0.0f;
        targetSlideProgress_ = 1.0f;
        UpdatePeekBarState();
    } else {
        if (!peeking_) {
            targetVisibilityAlpha_ = 0.0f;
            targetSlideProgress_ = 1.0f;
        }
        UpdatePeekBarState();
    }

    StartAnimTimer();
}

void DockWindow::RefreshSystemWidgetsData() {
    GetSystemAudioState(audioLevel_, audioMuted_);
    GetFormattedClock(timeTextW_, dateTextW_, clockTooltipW_);
}

void DockWindow::ScheduleNextMinuteClockTimer() {
    if (!hwnd_ || !showTaskbarWidgets_) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    UINT msToNext = ComputeMsToNextMinute(st.wSecond, st.wMilliseconds);
    SetTimer(hwnd_, kClockTimerId, msToNext, nullptr);
}

const AppEntry* DockWindow::FindAppCopyInConfig(const AppConfig& cfg,
                                                const std::vector<AppEntry>& extras,
                                                const std::string& id) const {
    for (const auto& a : cfg.apps) {
        if (a.id == id) return &a;
    }
    for (const auto& a : extras) {
        if (a.id == id) return &a;
    }
    return nullptr;
}

void DockWindow::UpdateItems(const AppConfig& config,
                             uint64_t configRevision,
                             const std::vector<std::string>& dynamicRightIds,
                             const std::unordered_set<std::string>& runningIds,
                             const std::string& activeAppId,
                             const std::vector<AppEntry>& runtimeExtraApps,
                             const std::vector<AppEntry>& runningAppsOrdered) {
    bool sameExtras = (runtimeExtraApps_.size() == runtimeExtraApps.size());
    if (sameExtras) {
        for (size_t i = 0; i < runtimeExtraApps_.size(); ++i) {
            if (runtimeExtraApps_[i].id != runtimeExtraApps[i].id ||
                runtimeExtraApps_[i].needsBackingPlate != runtimeExtraApps[i].needsBackingPlate) {
                sameExtras = false;
                break;
            }
        }
    }

    size_t newPreviewCnt = std::min<size_t>(4, runningAppsOrdered.size());
    bool sameRunPreview = (runningTotalCount_ == runningAppsOrdered.size() &&
                           runningPreview4_.size() == newPreviewCnt);
    if (sameRunPreview) {
        for (size_t i = 0; i < newPreviewCnt; ++i) {
            if (runningPreview4_[i].id != runningAppsOrdered[i].id ||
                runningPreview4_[i].needsBackingPlate != runningAppsOrdered[i].needsBackingPlate) {
                sameRunPreview = false;
                break;
            }
        }
    }

    bool sameData = (lastConfigRevision_ == configRevision &&
                     lastPinnedIds_ == config.pinnedIds &&
                     dynamicRightIds_ == dynamicRightIds &&
                     runningIds_ == runningIds &&
                     activeAppId_ == activeAppId &&
                     sameExtras &&
                     sameRunPreview &&
                     !slots_.empty());
    if (sameData) return;

    lastConfigRevision_ = configRevision;
    lastPinnedIds_ = config.pinnedIds;
    dynamicRightIds_ = dynamicRightIds;
    runningIds_ = runningIds;
    activeAppId_ = activeAppId;
    runtimeExtraApps_ = runtimeExtraApps;

    runningTotalCount_ = runningAppsOrdered.size();
    runningPreview4_.clear();
    for (size_t i = 0; i < newPreviewCnt; ++i) {
        runningPreview4_.push_back(runningAppsOrdered[i]);
    }

    dragAppPool_.clear();
    for (const auto& id : config.pinnedIds) {
        if (const AppEntry* found = FindAppCopyInConfig(config, runtimeExtraApps_, id)) {
            dragAppPool_.push_back(*found);
        }
    }
    for (const auto& id : dynamicRightIds_) {
        if (const AppEntry* found = FindAppCopyInConfig(config, runtimeExtraApps_, id)) {
            dragAppPool_.push_back(*found);
        }
    }

    std::vector<AppEntry> sorted;
    sorted.reserve(config.apps.size());
    for (const auto& a : config.apps) {
        if (!a.hidden) sorted.push_back(a);
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.launchCount != b.launchCount) return a.launchCount > b.launchCount;
        return a.lastLaunchTime > b.lastLaunchTime;
    });
    suggestPreview4_.clear();
    for (const auto& a : sorted) {
        if (suggestPreview4_.size() >= 4) break;
        suggestPreview4_.push_back(a);
    }

    RebuildLayoutAndPosition();
    RequestRender();
}

void DockWindow::RebuildLayoutAndPosition() {
    if (!hwnd_) return;

    struct PrevSlotAnim {
        std::string id;
        SlotItem::Kind kind;
        AppEntry appData;
        bool hasApp = false;
        float relCx = 0.0f;
        float hoverAnim = 0.0f;
        float hoverVel = 0.0f;
        float bouncePhase = 0.0f;
        float pressAnim = 0.0f;
        float clickPulse = 0.0f;
        float appearAnim = 1.0f;
        float dotAnim = 0.0f;
        float activeAnim = 0.0f;
    };
    float oldCapCx = (capsuleRect_.left + capsuleRect_.right) * 0.5f;
    std::vector<PrevSlotAnim> prevAnims;
    prevAnims.reserve(slots_.size());
    bool hadAppBefore = false;
    for (const auto& s : slots_) {
        if (s.hasApp) hadAppBefore = true;
        if (!s.id.empty()) {
            PrevSlotAnim p;
            p.id = s.id;
            p.kind = s.kind;
            p.appData = s.appData;
            p.hasApp = s.hasApp;
            p.relCx = (s.baseRect.left + s.baseRect.right) * 0.5f - oldCapCx;
            p.hoverAnim = s.hoverAnim;
            p.hoverVel = s.hoverVel;
            p.bouncePhase = s.bouncePhase;
            p.pressAnim = s.pressAnim;
            p.clickPulse = s.clickPulse;
            p.appearAnim = s.appearAnim;
            p.dotAnim = s.dotAnim;
            p.activeAnim = s.activeAnim;
            prevAnims.push_back(std::move(p));
        }
    }

    auto findInPool = [&](const std::string& id) -> const AppEntry* {
        for (const auto& a : dragAppPool_) {
            if (a.id == id) return &a;
        }
        return nullptr;
    };

    slots_.clear();
    const std::vector<std::string>& leftIds = (dragging_ && !dragDynamic_) ? dragOrderIds_ : lastPinnedIds_;
    for (const auto& id : leftIds) {
        if (const AppEntry* app = findInPool(id)) {
            SlotItem item;
            item.kind = SlotItem::Kind::PinnedApp;
            item.appData = *app;
            item.hasApp = true;
            item.id = app->id;
            item.label = app->name;
            item.isRunning = runningIds_.count(app->id) > 0;
            item.isActive = (!activeAppId_.empty() && app->id == activeAppId_);
            slots_.push_back(std::move(item));
        }
    }

    std::vector<SlotItem> dynItems;
    if (!foldRunningIntoStack_) {
        for (const auto& id : dynamicRightIds_) {
            if (const AppEntry* app = findInPool(id)) {
                SlotItem item;
                item.kind = SlotItem::Kind::DynamicApp;
                item.appData = *app;
                item.hasApp = true;
                item.id = app->id;
                item.label = app->name;
                item.isRunning = runningIds_.count(app->id) > 0;
                item.isActive = (!activeAppId_.empty() && app->id == activeAppId_);
                dynItems.push_back(std::move(item));
            }
        }
    }

    bool hasLeft = !slots_.empty();
    bool hasDynamic = !dynItems.empty();
    if (hasLeft && hasDynamic) {
        SlotItem sep;
        sep.kind = SlotItem::Kind::Separator;
        sep.id = "__sep1__";
        slots_.push_back(std::move(sep));
    }

    for (auto& di : dynItems) {
        slots_.push_back(std::move(di));
    }

    if (hasLeft || hasDynamic) {
        SlotItem sep2;
        sep2.kind = SlotItem::Kind::Separator;
        sep2.id = "__sep2__";
        slots_.push_back(std::move(sep2));
    }

    SlotItem lib;
    lib.kind = SlotItem::Kind::LibraryEntry;
    lib.id = "__library__";
    lib.label = "App 资源库";
    slots_.push_back(std::move(lib));

    SlotItem runStack;
    runStack.kind = SlotItem::Kind::RunningStack;
    runStack.id = "__running_stack__";
    runStack.label = "正在运行";
    runStack.isRunning = (runningTotalCount_ > 0);
    runStack.isActive = (runningTotalCount_ > 0 && !activeAppId_.empty());
    slots_.push_back(std::move(runStack));

    if (showTaskbarWidgets_) {
        SlotItem vol;
        vol.kind = SlotItem::Kind::SystemVolume;
        vol.id = "__sys_volume__";
        slots_.push_back(std::move(vol));

        SlotItem clk;
        clk.kind = SlotItem::Kind::SystemClock;
        clk.id = "__sys_clock__";
        slots_.push_back(std::move(clk));

        SlotItem desk;
        desk.kind = SlotItem::Kind::ShowDesktop;
        desk.id = "__sys_desktop__";
        desk.label = "显示桌面";
        slots_.push_back(std::move(desk));
    }

    // 先读取主屏工作区尺寸与 DPI，计算是否需要像 macOS 一样等比收缩以防超宽溢出
    POINT ptOrigin{0, 0};
    HMONITOR mon = MonitorFromPoint(ptOrigin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    bool monitorChanged = !EqualRect(&monitorRectPx_, &mi.rcMonitor);
    monitorRectPx_ = mi.rcMonitor;
    workRectPx_ = mi.rcWork;

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    float scale = dpi_ / 96.0f;
    float workWidthDip = std::max(640.0f, static_cast<float>(mi.rcWork.right - mi.rcWork.left) / scale);

    auto naturalSlotWidthOf = [](const SlotItem& s) -> float {
        switch (s.kind) {
            case SlotItem::Kind::Separator: return kBaseSeparatorSlotW;
            case SlotItem::Kind::SystemVolume: return kBaseVolumeSlotW;
            case SlotItem::Kind::SystemClock: return kBaseClockSlotW;
            case SlotItem::Kind::ShowDesktop: return kBaseDesktopSlotW;
            default: return kBaseIconSize;
        }
    };

    float naturalContentW = 0.0f;
    for (size_t i = 0; i < slots_.size(); ++i) {
        naturalContentW += naturalSlotWidthOf(slots_[i]);
        if (i + 1 < slots_.size()) {
            bool currSep = (slots_[i].kind == SlotItem::Kind::Separator);
            bool nextSep = (slots_[i + 1].kind == SlotItem::Kind::Separator);
            if (!currSep && !nextSep) {
                naturalContentW += (slots_[i].kind >= SlotItem::Kind::SystemVolume) ? 7.0f : kBaseIconGap;
            }
        }
    }
    float naturalCapsuleW = std::max(170.0f, naturalContentW + kBaseCapsulePadX * 2.0f);
    layoutScale_ = ComputeDockFitScale(naturalCapsuleW, workWidthDip);

    iconSizeDip_ = kBaseIconSize * layoutScale_;
    iconGapDip_ = kBaseIconGap * layoutScale_;
    iconRadiusDip_ = kBaseIconRadius * layoutScale_;
    capsulePadXDip_ = kBaseCapsulePadX * layoutScale_;
    capsuleHeightDip_ = kBaseCapsuleHeight * layoutScale_;
    capsuleRadiusDip_ = capsuleHeightDip_ * 0.5f;
    magnifyRadiusDip_ = kBaseMagnifyRadiusDip * layoutScale_;
    sepSlotWDip_ = kBaseSeparatorSlotW * layoutScale_;
    float widgetScale = std::max(0.78f, layoutScale_);
    volSlotWDip_ = kBaseVolumeSlotW * widgetScale;
    clockSlotWDip_ = kBaseClockSlotW * widgetScale;
    deskSlotWDip_ = kBaseDesktopSlotW * widgetScale;
    float widgetGapDip = 7.0f * widgetScale;

    auto slotWidthOf = [&](const SlotItem& s) -> float {
        switch (s.kind) {
            case SlotItem::Kind::Separator: return sepSlotWDip_;
            case SlotItem::Kind::SystemVolume: return volSlotWDip_;
            case SlotItem::Kind::SystemClock: return clockSlotWDip_;
            case SlotItem::Kind::ShowDesktop: return deskSlotWDip_;
            default: return iconSizeDip_;
        }
    };

    float contentWidth = 0.0f;
    for (size_t i = 0; i < slots_.size(); ++i) {
        contentWidth += slotWidthOf(slots_[i]);
        if (i + 1 < slots_.size()) {
            bool currSep = (slots_[i].kind == SlotItem::Kind::Separator);
            bool nextSep = (slots_[i + 1].kind == SlotItem::Kind::Separator);
            if (!currSep && !nextSep) {
                contentWidth += (slots_[i].kind >= SlotItem::Kind::SystemVolume) ? widgetGapDip : iconGapDip_;
            }
        }
    }

    float capsuleWidth = std::max(150.0f, contentWidth + capsulePadXDip_ * 2.0f);
    sidePadDip_ = std::clamp((workWidthDip - capsuleWidth) * 0.48f, 16.0f, kBaseSidePadDip);
    float newWinW = capsuleWidth + sidePadDip_ * 2.0f;
    float newWinH = kWinHeightDip;

    float capLeft = sidePadDip_;
    float capBottom = newWinH - kBottomMargin;
    float capTop = capBottom - capsuleHeightDip_;
    capsuleRect_ = D2D1::RectF(capLeft, capTop, capLeft + capsuleWidth, capBottom);

    float x = capLeft + capsulePadXDip_;
    float iconTop = capTop + (capsuleHeightDip_ - iconSizeDip_) * 0.5f - 2.0f * layoutScale_;
    bool needsAnim = false;
    bool hasAppsNow = false;
    for (size_t i = 0; i < slots_.size(); ++i) {
        auto& s = slots_[i];
        if (s.hasApp) hasAppsNow = true;
        float w = slotWidthOf(s);
        if (s.kind == SlotItem::Kind::Separator) {
            float sepPadY = 20.0f * layoutScale_;
            s.baseRect = D2D1::RectF(x, capTop + sepPadY, x + w, capBottom - sepPadY);
        } else if (s.kind >= SlotItem::Kind::SystemVolume) {
            float widPadY = 14.0f * layoutScale_;
            s.baseRect = D2D1::RectF(x, capTop + widPadY, x + w, capBottom - widPadY);
        } else {
            s.baseRect = D2D1::RectF(x, iconTop, x + w, iconTop + iconSizeDip_);
        }
        x += w;
        if (i + 1 < slots_.size()) {
            bool currSep = (s.kind == SlotItem::Kind::Separator);
            bool nextSep = (slots_[i + 1].kind == SlotItem::Kind::Separator);
            if (!currSep && !nextSep) {
                x += (s.kind >= SlotItem::Kind::SystemVolume) ? widgetGapDip : iconGapDip_;
            }
        }

        const PrevSlotAnim* foundPrev = nullptr;
        for (const auto& pa : prevAnims) {
            if (pa.id == s.id) {
                foundPrev = &pa;
                break;
            }
        }
        if (foundPrev) {
            s.hoverAnim = foundPrev->hoverAnim;
            s.hoverVel = foundPrev->hoverVel;
            s.bouncePhase = foundPrev->bouncePhase;
            s.pressAnim = foundPrev->pressAnim;
            s.clickPulse = foundPrev->clickPulse;
            s.appearAnim = foundPrev->appearAnim;
            s.dotAnim = foundPrev->dotAnim;
            s.activeAnim = foundPrev->activeAnim;
        } else if (hasBuiltOnce_ && hadAppBefore && s.hasApp) {
            // 新加入的应用槽位从小到大弹入，运行指示点也平滑显现
            s.appearAnim = 0.15f;
            s.dotAnim = 0.0f;
            s.activeAnim = 0.0f;
        } else {
            s.appearAnim = 1.0f;
            s.dotAnim = s.isRunning ? 1.0f : 0.0f;
            s.activeAnim = (s.isRunning && s.isActive) ? 1.0f : 0.0f;
        }

        float targetDot = s.isRunning ? 1.0f : 0.0f;
        float targetActive = (s.isRunning && s.isActive) ? 1.0f : 0.0f;
        if (s.appearAnim < 0.995f ||
            std::abs(targetDot - s.dotAnim) > 0.01f ||
            std::abs(targetActive - s.activeAnim) > 0.01f) {
            needsAnim = true;
        }
    }

    if (hasBuiltOnce_ && hadAppBefore && !dragging_) {
        for (const auto& pa : prevAnims) {
            if (pa.kind != SlotItem::Kind::DynamicApp || !pa.hasApp) continue;
            bool stillPresent = false;
            for (const auto& s : slots_) {
                if (s.hasApp && s.id == pa.id) {
                    stillPresent = true;
                    break;
                }
            }
            if (!stillPresent && departingGhosts_.size() < 4) {
                departingGhosts_.push_back(DepartingGhost{pa.appData, pa.relCx, 0.005f});
                needsAnim = true;
            }
        }
    }
    if (hasAppsNow) {
        hasBuiltOnce_ = true;
    }
    if (needsAnim) {
        StartAnimTimer();
    }

    int widthPx = std::max(1, static_cast<int>(std::lround(newWinW * scale)));
    int heightPx = std::max(1, static_cast<int>(std::lround(newWinH * scale)));

    bool taskbarAutoHidden = (mi.rcWork.bottom >= mi.rcMonitor.bottom - 4);
    int anchorBottomPx = taskbarAutoHidden ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    int extraGapPx = taskbarAutoHidden ? 0 : static_cast<int>(std::lround(4.0f * scale));

    int workCenterX = (mi.rcWork.left + mi.rcWork.right) / 2;
    int posX = workCenterX - widthPx / 2;
    int posY = anchorBottomPx - heightPx + extraGapPx;

    stableCapsuleScreenRectPx_.left = posX + static_cast<LONG>(std::lround(capsuleRect_.left * scale));
    stableCapsuleScreenRectPx_.top = posY + static_cast<LONG>(std::lround(capsuleRect_.top * scale));
    stableCapsuleScreenRectPx_.right = posX + static_cast<LONG>(std::lround(capsuleRect_.right * scale));
    stableCapsuleScreenRectPx_.bottom = posY + static_cast<LONG>(std::lround(capsuleRect_.bottom * scale));

    bool sizeChanged = (std::abs(newWinW - winWidthDip_) > 0.5f || std::abs(newWinH - winHeightDip_) > 0.5f);
    winWidthDip_ = newWinW;
    winHeightDip_ = newWinH;

    if (monitorChanged) {
        wallpaperDirty_ = true;
        backdropDirty_ = true;
    } else if (sizeChanged) {
        backdropDirty_ = true;
    }

    bool shouldBeVisible = (occlusionState_ == WindowOcclusionState::None || peeking_);
    SetWindowPos(hwnd_, nullptr, posX, posY, widthPx, heightPx,
                 SWP_NOZORDER | SWP_NOACTIVATE | (shouldBeVisible ? SWP_SHOWWINDOW : 0));
    if (!surface_.Resize(static_cast<UINT>(widthPx), static_cast<UINT>(heightPx), dpi_)) {
        if (callbacks_.onDeviceLost) callbacks_.onDeviceLost();
        return;
    }
    UpdatePeekBarState();
}

void DockWindow::EnsureBackdropCache(ID2D1DeviceContext* ctx) {
    if (!backdropDirty_ && blurredBackdrop_) return;
    backdropDirty_ = false;
    blurredBackdrop_.Reset();
    if (!ctx || !device_ || !device_->WicFactory()) return;

    UINT monW = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.right - monitorRectPx_.left));
    UINT monH = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.bottom - monitorRectPx_.top));

    if (wallpaperDirty_ || !wallpaperFullCache_) {
        wallpaperDirty_ = false;
        UINT dsMonW = std::max<UINT>(128, monW / 2);
        UINT dsMonH = std::max<UINT>(128, monH / 2);
        wallpaperFullCache_ = LoadWallpaperBitmap(ctx, device_->WicFactory(), dsMonW, dsMonH);
    }
    if (!wallpaperFullCache_) return;

    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    int capLeftPx = std::max<int>(0, static_cast<int>(wr.left - monitorRectPx_.left));
    int capTopPx = std::max<int>(0, static_cast<int>(wr.top - monitorRectPx_.top));
    UINT wPx = surface_.WidthPx();
    UINT hPx = surface_.HeightPx();

    UINT dsW = std::max<UINT>(32, wPx / 2);
    UINT dsH = std::max<UINT>(32, hPx / 2);

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ComPtr<ID2D1Bitmap1> regionBmp;
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(dsW, dsH), nullptr, 0, &props, regionBmp.GetAddressOf())) || !regionBmp) {
        return;
    }

    ComPtr<ID2D1Image> prevTarget;
    ctx->GetTarget(prevTarget.GetAddressOf());
    float oldDpiX = 96.0f, oldDpiY = 96.0f;
    ctx->GetDpi(&oldDpiX, &oldDpiY);

    ctx->SetTarget(regionBmp.Get());
    ctx->SetDpi(96.0f, 96.0f);
    ctx->BeginDraw();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    ctx->Clear(D2D1::ColorF(0.18f, 0.20f, 0.25f, 1.0f));

    D2D1_RECT_F srcRect = D2D1::RectF(
        static_cast<float>(capLeftPx) / 2.0f,
        static_cast<float>(capTopPx) / 2.0f,
        static_cast<float>(capLeftPx + static_cast<int>(wPx)) / 2.0f,
        static_cast<float>(capTopPx + static_cast<int>(hPx)) / 2.0f);
    D2D1_RECT_F dstRect = D2D1::RectF(0.0f, 0.0f, static_cast<float>(dsW), static_cast<float>(dsH));
    ctx->DrawBitmap(wallpaperFullCache_.Get(), dstRect, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &srcRect);
    if (SUCCEEDED(ctx->EndDraw())) {
        blurredBackdrop_ = CreateBlurredBitmap(ctx, regionBmp.Get(), 13.5f, 1.65f);
    }

    ctx->SetTarget(prevTarget.Get());
    ctx->SetDpi(oldDpiX, oldDpiY);
}

void DockWindow::EnsureCachedResources(ID2D1DeviceContext* ctx) {
    if (!noiseBrush_ && ctx) {
        noiseBrush_ = CreateNoiseBrush(ctx, 0.018f);
    }
    if (paletteDirty_) {
        cachedDockPalette_ = GetGlassPalette(0);
        cachedTipPalette_ = GetGlassPalette(2);
        paletteDirty_ = false;
    }
    if (!fmtTip_ && device_ && device_->DWriteFactory()) {
        fmtTip_ = CreateTextFormat(device_->DWriteFactory(), 13.0f, DWRITE_FONT_WEIGHT_MEDIUM);
    }
    if (!fmtClockTime_ && device_ && device_->DWriteFactory()) {
        fmtClockTime_ = CreateTextFormat(device_->DWriteFactory(), 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    if (!fmtClockDate_ && device_ && device_->DWriteFactory()) {
        fmtClockDate_ = CreateTextFormat(device_->DWriteFactory(), 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
    }
    if (!fmtBadge_ && device_ && device_->DWriteFactory()) {
        fmtBadge_ = CreateTextFormat(device_->DWriteFactory(), 10.5f, DWRITE_FONT_WEIGHT_BOLD);
    }
}

void DockWindow::ComputeDynamicSlotOffsets(std::vector<float>& outOffsetX, float& outTotalExtraW) const {
    outOffsetX.assign(slots_.size(), 0.0f);
    outTotalExtraW = 0.0f;
    if (slots_.empty()) return;

    std::vector<float> extra(slots_.size(), 0.0f);
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].kind == SlotItem::Kind::Separator ||
            slots_[i].kind >= SlotItem::Kind::SystemVolume) {
            continue;
        }
        float scale = 1.0f + (kHoverScaleMax - 1.0f) * slots_[i].hoverAnim;
        extra[i] = iconSizeDip_ * (scale - 1.0f) * 0.92f;
        outTotalExtraW += extra[i];
    }

    float accum = 0.0f;
    for (size_t i = 0; i < slots_.size(); ++i) {
        outOffsetX[i] = (accum + extra[i] * 0.5f) - outTotalExtraW * 0.5f;
        accum += extra[i];
    }
}

D2D1_RECT_F DockWindow::ComputeDynamicCapsuleRect() const {
    std::vector<float> offsetX;
    float totalExtraW = 0.0f;
    ComputeDynamicSlotOffsets(offsetX, totalExtraW);
    float slideY = slideProgress_ * kSlideDistanceDip;
    D2D1_RECT_F r = capsuleRect_;
    r.left -= totalExtraW * 0.48f;
    r.right += totalExtraW * 0.48f;
    r.top += slideY;
    r.bottom += slideY;
    return r;
}

void DockWindow::DrawVolumeIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect,
                                float alpha, bool lightTheme) const {
    float cy = (rect.top + rect.bottom) * 0.5f;

    D2D1_COLOR_F fg = lightTheme
        ? D2D1::ColorF(0.10f, 0.13f, 0.18f, 0.90f * alpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f * alpha);

    ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(fg, brush.GetAddressOf());
    if (!brush) return;

    // 左侧精致 Wi-Fi 波纹图标（代表控制中心网络/快捷开关入口）
    float wCx = rect.left + (rect.right - rect.left) * 0.30f;
    float wBaseY = cy + 4.8f;
    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(wCx, wBaseY), 1.4f, 1.4f), brush.Get());
    for (int a = 0; a < 2; ++a) {
        float rad = 4.2f + static_cast<float>(a) * 3.4f;
        ComPtr<ID2D1PathGeometry> arc;
        if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(arc.GetAddressOf())) && arc) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arc->Open(sink.GetAddressOf())) && sink) {
                float aRad = 0.76f;
                float sx = wCx + std::sin(-aRad) * rad;
                float sy = wBaseY - std::cos(-aRad) * rad;
                float ex = wCx + std::sin(aRad) * rad;
                float ey = wBaseY - std::cos(aRad) * rad;
                sink->BeginFigure(D2D1::Point2F(sx, sy), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(
                    D2D1::Point2F(ex, ey), D2D1::SizeF(rad, rad),
                    0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                ctx->DrawGeometry(arc.Get(), brush.Get(), 1.4f);
            }
        }
    }

    // 右侧音量喇叭与声波/静音标记
    float cx = rect.left + (rect.right - rect.left) * 0.70f - 1.5f;

    D2D1_ROUNDED_RECT body = D2D1::RoundedRect(
        D2D1::RectF(cx - 7.5f, cy - 2.8f, cx - 3.6f, cy + 2.8f), 1.0f, 1.0f);
    ctx->FillRoundedRectangle(body, brush.Get());

    ComPtr<ID2D1PathGeometry> cone;
    if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(cone.GetAddressOf())) && cone) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(cone->Open(sink.GetAddressOf())) && sink) {
            sink->BeginFigure(D2D1::Point2F(cx - 4.4f, cy - 2.8f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + 0.5f, cy - 6.0f));
            sink->AddLine(D2D1::Point2F(cx + 0.5f, cy + 6.0f));
            sink->AddLine(D2D1::Point2F(cx - 4.4f, cy + 2.8f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(cone.Get(), brush.Get());
        }
    }

    if (audioMuted_ || audioLevel_ <= 0.01f) {
        ComPtr<ID2D1SolidColorBrush> muteBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.92f, 0.30f, 0.30f, 0.95f * alpha), muteBrush.GetAddressOf());
        if (muteBrush) {
            ctx->DrawLine(D2D1::Point2F(cx + 2.8f, cy - 3.2f),
                          D2D1::Point2F(cx + 8.0f, cy + 3.2f), muteBrush.Get(), 1.6f);
            ctx->DrawLine(D2D1::Point2F(cx + 8.0f, cy - 3.2f),
                          D2D1::Point2F(cx + 2.8f, cy + 3.2f), muteBrush.Get(), 1.6f);
        }
    } else {
        int waves = (audioLevel_ > 0.65f) ? 2 : 1;
        for (int w = 1; w <= waves; ++w) {
            float rad = 2.6f + static_cast<float>(w) * 2.5f;
            ComPtr<ID2D1PathGeometry> arc;
            if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(arc.GetAddressOf())) && arc) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(arc->Open(sink.GetAddressOf())) && sink) {
                    float aRad = 0.72f;
                    float sx = cx + 1.4f + std::cos(-aRad) * rad;
                    float sy = cy + std::sin(-aRad) * rad;
                    float ex = cx + 1.4f + std::cos(aRad) * rad;
                    float ey = cy + std::sin(aRad) * rad;
                    sink->BeginFigure(D2D1::Point2F(sx, sy), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(ex, ey),
                        D2D1::SizeF(rad, rad),
                        0.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    ctx->DrawGeometry(arc.Get(), brush.Get(), 1.4f);
                }
            }
        }
    }
}

bool DockWindow::Render() {
    if (!hwnd_ || !device_ || !device_->IsValid()) return false;
    if (visibilityAlpha_ <= 0.005f && targetVisibilityAlpha_ <= 0.0f) return true;

    if (backdropDirty_ && surface_.D2DContext()) {
        EnsureBackdropCache(surface_.D2DContext());
    }

    ID2D1DeviceContext* ctx = surface_.BeginDraw();
    if (!ctx) {
        if (callbacks_.onDeviceLost) callbacks_.onDeviceLost();
        return false;
    }

    EnsureCachedResources(ctx);

    std::vector<float> offsetX;
    float totalExtraW = 0.0f;
    ComputeDynamicSlotOffsets(offsetX, totalExtraW);

    float slideY = slideProgress_ * kSlideDistanceDip;
    float st = startupActive_ ? std::clamp(startupAnim_, 0.0f, 1.0f) : 1.0f;
    float startupSlideY = 0.0f;
    float startupAlpha = 1.0f;
    float capExpand = 1.0f;
    float specX = glassSpecularStrength_ > 0.01f ? glassSpecularX_ : -1.0f;
    float specStrength = glassSpecularStrength_;
    if (startupActive_) {
        float capEase = EaseOutBackDock(std::clamp(st / 0.70f, 0.0f, 1.0f));
        startupSlideY = (1.0f - capEase) * 76.0f;
        startupAlpha = std::clamp(st * 2.4f, 0.0f, 1.0f);
        capExpand = 0.91f + 0.09f * std::min(1.0f, capEase);
    }

    float alpha = std::clamp(visibilityAlpha_ * startupAlpha * (1.0f - slideProgress_ * 0.65f), 0.0f, 1.0f);

    D2D1_RECT_F dynCapRect = capsuleRect_;
    dynCapRect.left -= totalExtraW * 0.48f;
    dynCapRect.right += totalExtraW * 0.48f;
    if (capExpand < 0.999f) {
        float capMidX = (dynCapRect.left + dynCapRect.right) * 0.5f;
        float capHalfW = (dynCapRect.right - dynCapRect.left) * 0.5f * capExpand;
        dynCapRect.left = capMidX - capHalfW;
        dynCapRect.right = capMidX + capHalfW;
    }
    dynCapRect.top += slideY + startupSlideY;
    dynCapRect.bottom += slideY + startupSlideY;

    if (startupActive_ && st >= 0.22f && st <= 0.96f) {
        float u = (st - 0.22f) / 0.74f;
        float sweepStr = std::sin(u * kPi) * 0.78f;
        if (sweepStr > specStrength) {
            specStrength = sweepStr;
            specX = dynCapRect.left + (dynCapRect.right - dynCapRect.left) * u;
        }
    }

    ID2D1Factory1* d2dFactory = device_->D2DFactory();
    const GlassPalette& dockPalette = cachedDockPalette_;

    D2D1_RECT_F srcSub{};
    const D2D1_RECT_F* srcPtr = nullptr;
    if (blurredBackdrop_) {
        D2D1_SIZE_F bmpSz = blurredBackdrop_->GetSize();
        srcSub = D2D1::RectF(
            std::clamp((dynCapRect.left / winWidthDip_) * bmpSz.width, 0.0f, bmpSz.width),
            std::clamp((capsuleRect_.top / winHeightDip_) * bmpSz.height, 0.0f, bmpSz.height),
            std::clamp((dynCapRect.right / winWidthDip_) * bmpSz.width, 0.0f, bmpSz.width),
            std::clamp((capsuleRect_.bottom / winHeightDip_) * bmpSz.height, 0.0f, bmpSz.height));
        srcPtr = &srcSub;
    }
    DrawLiquidGlassPanel(
        d2dFactory, ctx, dynCapRect, capsuleRadiusDip_, dockPalette, alpha,
        blurredBackdrop_.Get(), srcPtr, noiseBrush_.Get(), 4,
        specStrength > 0.01f ? specX : -1.0f, specStrength);

    // 绘制正在从 Dock 动态区关闭离场的缩隐残影（macOS 关闭后收缩淡出效果）
    if (!departingGhosts_.empty()) {
        float capCx = (dynCapRect.left + dynCapRect.right) * 0.5f;
        float ghostBaseCy = (capsuleRect_.top + capsuleRect_.bottom) * 0.5f - 2.0f * layoutScale_ + slideY;
        for (const auto& g : departingGhosts_) {
            float p = std::clamp(g.progress, 0.0f, 1.0f);
            float gScale = std::max(0.18f, 1.0f - 0.82f * p * p);
            float gAlpha = alpha * (1.0f - p) * (1.0f - p);
            if (gAlpha <= 0.01f) continue;
            float gCx = std::clamp(capCx + g.relCx, dynCapRect.left + 24.0f, dynCapRect.right - 24.0f);
            float gHalf = iconSizeDip_ * gScale * 0.5f;
            D2D1_RECT_F gr = D2D1::RectF(gCx - gHalf, ghostBaseCy - gHalf, gCx + gHalf, ghostBaseCy + gHalf);
            ID2D1Bitmap1* gBmp = icons_->GetBitmap(g.appData, ctx, device_->WicFactory());
            DrawSquircleIcon(d2dFactory, ctx, gBmp, gr, iconRadiusDip_ * gScale, g.appData.needsBackingPlate, gAlpha, 0.0f);
        }
    }

    std::vector<size_t> drawOrder;
    drawOrder.reserve(slots_.size());
    int topIdx = dragging_ ? (dragDynamic_ ? dragDynamicIdx_ : dragPinnedIdx_) : hoveredIdx_;
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (static_cast<int>(i) != topIdx) drawOrder.push_back(i);
    }
    if (topIdx >= 0 && topIdx < static_cast<int>(slots_.size())) {
        drawOrder.push_back(static_cast<size_t>(topIdx));
    }

    for (size_t idx : drawOrder) {
        const auto& s = slots_[idx];
        float ox = offsetX[idx];

        float waveLift = 0.0f;
        float waveScale = 1.0f;
        float waveAlpha = 1.0f;
        if (startupActive_) {
            float delay = std::min(0.28f, static_cast<float>(idx) * 0.016f);
            float slotT = std::clamp((st - delay) / 0.54f, 0.0f, 1.0f);
            float waveEase = EaseOutBackDock(slotT);
            waveScale = 0.68f + 0.32f * waveEase;
            waveLift = -(1.0f - waveEase) * 14.0f;
            waveAlpha = std::clamp(slotT * 1.9f, 0.0f, 1.0f);
        }

        if (s.kind == SlotItem::Kind::Separator) {
            float midX = (s.baseRect.left + s.baseRect.right) * 0.5f + ox;
            float lineAlpha = (dockPalette.lightTheme ? 0.46f : 0.32f) * alpha * waveAlpha;
            D2D1_GRADIENT_STOP sepStops[3] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
                {0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, lineAlpha)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> sepCol;
            ComPtr<ID2D1LinearGradientBrush> sepBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(sepStops, 3, sepCol.GetAddressOf())) && sepCol) {
                ctx->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(midX, s.baseRect.top + slideY + startupSlideY),
                                                        D2D1::Point2F(midX, s.baseRect.bottom + slideY + startupSlideY)),
                    sepCol.Get(), sepBrush.GetAddressOf());
            }
            if (sepBrush) {
                ctx->DrawLine(D2D1::Point2F(midX, s.baseRect.top + slideY + startupSlideY),
                              D2D1::Point2F(midX, s.baseRect.bottom + slideY + startupSlideY),
                              sepBrush.Get(), 1.0f);
            }
            continue;
        }

        if (s.kind >= SlotItem::Kind::SystemVolume) {
            float pressShrink = 2.0f * s.pressAnim;
            float wAlpha = alpha * waveAlpha;
            D2D1_RECT_F sr = D2D1::RectF(
                s.baseRect.left + ox + pressShrink,
                s.baseRect.top + slideY + startupSlideY - waveLift + pressShrink,
                s.baseRect.right + ox - pressShrink,
                s.baseRect.bottom + slideY + startupSlideY - waveLift - pressShrink);
            if (s.hoverAnim > 0.02f || s.pressAnim > 0.01f) {
                D2D1_RECT_F srBg = D2D1::RectF(sr.left + 0.5f * s.pressAnim, sr.top + 0.5f * s.pressAnim,
                                               sr.right - 0.5f * s.pressAnim, sr.bottom - 0.5f * s.pressAnim);
                ComPtr<ID2D1SolidColorBrush> hovBg;
                float bgAlpha = std::min(0.55f, 0.26f * s.hoverAnim + 0.22f * s.pressAnim) * wAlpha;
                ctx->CreateSolidColorBrush(
                    D2D1::ColorF(1.0f, 1.0f, 1.0f, bgAlpha),
                    hovBg.GetAddressOf());
                if (hovBg) {
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(srBg, 12.0f, 12.0f), hovBg.Get());
                }
            }
            if (s.clickPulse > 0.0f) {
                float p = std::clamp(s.clickPulse, 0.0f, 1.0f);
                float expd = p * 12.0f;
                D2D1_RECT_F rRect = D2D1::RectF(sr.left - expd, sr.top - expd,
                                                sr.right + expd, sr.bottom + expd);
                float rAlpha = 0.62f * (1.0f - p) * (1.0f - p) * alpha;
                ComPtr<ID2D1SolidColorBrush> ringBrush;
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, rAlpha), ringBrush.GetAddressOf());
                if (ringBrush) {
                    ctx->DrawRoundedRectangle(D2D1::RoundedRect(rRect, 12.0f + p * 6.0f, 12.0f + p * 6.0f),
                                              ringBrush.Get(), std::max(0.8f, 2.0f * (1.0f - p)));
                }
                if (p > 0.10f) {
                    float p2 = (p - 0.10f) / 0.90f;
                    float expd2 = p2 * 16.0f;
                    D2D1_RECT_F rRect2 = D2D1::RectF(sr.left - expd2, sr.top - expd2,
                                                     sr.right + expd2, sr.bottom + expd2);
                    float rAlpha2 = 0.34f * (1.0f - p2) * (1.0f - p2) * alpha;
                    ComPtr<ID2D1SolidColorBrush> ring2;
                    ctx->CreateSolidColorBrush(D2D1::ColorF(0.88f, 0.95f, 1.0f, rAlpha2), ring2.GetAddressOf());
                    if (ring2) {
                        ctx->DrawRoundedRectangle(D2D1::RoundedRect(rRect2, 12.0f + p2 * 8.0f, 12.0f + p2 * 8.0f),
                                                  ring2.Get(), std::max(0.7f, 1.4f * (1.0f - p2)));
                    }
                }
            }

            if (s.kind == SlotItem::Kind::SystemVolume) {
                DrawVolumeIcon(ctx, sr, wAlpha, dockPalette.lightTheme);
            } else if (s.kind == SlotItem::Kind::SystemClock) {
                D2D1_COLOR_F mainCol = dockPalette.lightTheme
                    ? D2D1::ColorF(0.08f, 0.11f, 0.17f, 0.94f * wAlpha)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * wAlpha);
                D2D1_COLOR_F subCol = dockPalette.lightTheme
                    ? D2D1::ColorF(0.14f, 0.18f, 0.25f, 0.80f * wAlpha)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * wAlpha);
                float shadowA = dockPalette.lightTheme ? 0.0f : 0.35f;

                if (fmtClockTime_) {
                    float midY = (sr.top + sr.bottom) * 0.5f;
                    DrawTextWithShadow(ctx, timeTextW_, fmtClockTime_.Get(),
                                       D2D1::RectF(sr.left, sr.top + 3.0f, sr.right, midY + 1.0f),
                                       mainCol, shadowA);
                }
                if (fmtClockDate_) {
                    float midY = (sr.top + sr.bottom) * 0.5f;
                    DrawTextWithShadow(ctx, dateTextW_, fmtClockDate_.Get(),
                                       D2D1::RectF(sr.left, midY - 1.0f, sr.right, sr.bottom - 3.0f),
                                       subCol, shadowA);
                }
            } else if (s.kind == SlotItem::Kind::ShowDesktop) {
                float midX = (sr.left + sr.right) * 0.5f;
                float barTop = sr.top + 6.0f;
                float barBottom = sr.bottom - 6.0f;
                ComPtr<ID2D1SolidColorBrush> barBrush;
                D2D1_COLOR_F bc = dockPalette.lightTheme
                    ? D2D1::ColorF(0.15f, 0.20f, 0.28f, (0.32f + 0.36f * s.hoverAnim) * wAlpha)
                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.34f + 0.40f * s.hoverAnim) * wAlpha);
                ctx->CreateSolidColorBrush(bc, barBrush.GetAddressOf());
                if (barBrush) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(midX - 2.0f, barTop, midX + 2.0f, barBottom), 2.0f, 2.0f),
                        barBrush.Get());
                }
            }
            continue;
        }

        // macOS origin-bottom 锚定 + 体积守恒挤压拉伸 + 三段重力启动跳 / 18 DIP 激活轻跳
        float baseHoverScale = 1.0f + (kHoverScaleMax - 1.0f) * s.hoverAnim;
        float scaleX = baseHoverScale;
        float scaleY = baseHoverScale;
        bool isDragged = dragging_ &&
            ((!dragDynamic_ && static_cast<int>(idx) == dragPinnedIdx_) ||
             (dragDynamic_ && static_cast<int>(idx) == dragDynamicIdx_));

        // 1) 按压阻尼压缩（横略宽、纵收缩、下沉）
        scaleX *= (1.0f + 0.06f * s.pressAnim);
        scaleY *= (1.0f - 0.16f * s.pressAnim);
        float pressSink = 4.5f * s.pressAnim;

        // 2) 冷启动 3 段重力弹跳 + 起落微挤压拉伸
        float bounceLift = ComputeMacBounceOffsetDip(s.bouncePhase);
        if (s.bouncePhase > 0.0f) {
            float imp1 = std::max(0.0f, 1.0f - std::abs(s.bouncePhase - 0.44f) / 0.045f);
            float imp2 = std::max(0.0f, 1.0f - std::abs(s.bouncePhase - 0.76f) / 0.045f);
            float imp = std::max(imp1, imp2);
            if (imp > 0.01f) {
                scaleX *= (1.0f + 0.10f * imp);
                scaleY *= (1.0f - 0.12f * imp);
            } else if (bounceLift > 8.0f) {
                float airT = std::clamp(bounceLift / 38.0f, 0.0f, 1.0f);
                scaleX *= (1.0f - 0.05f * airT);
                scaleY *= (1.0f + 0.07f * airT);
            }
        }

        // 3) 已运行应用 / 资源库入口点击激活轻跳（蓄力下压 -> 18 DIP 跃起 -> 柔和落稳）
        float hopLift = 0.0f;
        if (s.clickPulse > 0.0f && s.bouncePhase <= 0.0f) {
            float p = std::clamp(s.clickPulse, 0.0f, 1.0f);
            if (p < 0.15f) {
                float u = p / 0.15f;
                float w = std::sin(u * kPi);
                hopLift = -2.5f * w;
                scaleX *= (1.0f + 0.07f * w);
                scaleY *= (1.0f - 0.11f * w);
            } else if (p < 0.75f) {
                float u = (p - 0.15f) / 0.60f;
                float w = std::sin(u * kPi);
                hopLift = 18.0f * w;
                scaleX *= (1.0f - 0.04f * w);
                scaleY *= (1.0f + 0.06f * w);
            } else {
                float u = (p - 0.75f) / 0.25f;
                float w = std::sin(u * kPi);
                hopLift = 3.2f * w;
            }
        }

        if (isDragged) {
            scaleX *= 1.06f;
            scaleY *= 1.06f;
        }
        // 新加入应用槽位的 easeOutBack 柔和弹入曲线 + 开启动画波浪弹入
        float appearScale = waveScale;
        float itemAlpha = alpha * waveAlpha;
        if (s.appearAnim < 0.999f) {
            float t = std::clamp(s.appearAnim, 0.0f, 1.0f);
            float u = t - 1.0f;
            constexpr float c1 = 1.70158f;
            constexpr float c3 = c1 + 1.0f;
            appearScale *= std::clamp(1.0f + c3 * u * u * u + c1 * u * u, 0.15f, 1.12f);
            itemAlpha *= std::clamp(t * 1.45f, 0.0f, 1.0f);
        }
        bool isDetaching = (isDragged && !dragDynamic_ && dragDetaching_);
        bool isPinning = (isDragged && dragDynamic_ && dragPinning_);
        if (isDetaching) {
            scaleX *= 0.88f;
            scaleY *= 0.88f;
            itemAlpha *= 0.58f;
        }
        float sizeW = iconSizeDip_ * scaleX * appearScale;
        float sizeH = iconSizeDip_ * scaleY * appearScale;
        float cx = (s.baseRect.left + s.baseRect.right) * 0.5f + ox;
        if (isDragged) {
            float minCx = capsuleRect_.left + capsulePadXDip_ + iconSizeDip_ * 0.5f;
            float maxCx = capsuleRect_.right - capsulePadXDip_ - iconSizeDip_ * 0.5f;
            cx = isDetaching ? std::clamp(dragCurrentX_, 42.0f, winWidthDip_ - 42.0f)
                             : std::clamp(dragCurrentX_, minCx, maxCx);
        }
        float totalLift = bounceLift + hopLift + waveLift - pressSink + (isDragged ? 8.0f : 0.0f);
        float bottomY = s.baseRect.bottom + slideY + startupSlideY - totalLift;
        if (isDetaching) {
            bottomY = std::clamp(dragCurrentY_ + sizeH * 0.45f, sizeH + 36.0f, s.baseRect.bottom + slideY - 12.0f);
        }
        float topY = bottomY - sizeH;
        float halfW = sizeW * 0.5f;
        float halfH = sizeH * 0.5f;
        float half = std::max(halfW, halfH);
        float scale = std::min(scaleX, scaleY) * appearScale;
        D2D1_RECT_F r = D2D1::RectF(cx - halfW, topY, cx + halfW, bottomY);
        float cy = (topY + bottomY) * 0.5f;
        float radius = iconRadiusDip_ * scale;
        float iconElev = std::max(s.hoverAnim, std::clamp(totalLift / 26.0f, 0.0f, 1.5f));

        if (static_cast<int>(idx) == hoveredIdx_ && s.hoverAnim > 0.05f && !dragging_) {
            D2D1_GRADIENT_STOP glowStops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f * s.hoverAnim * alpha)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> gCol;
            ComPtr<ID2D1RadialGradientBrush> gBrush;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(glowStops, 2, gCol.GetAddressOf())) && gCol) {
                float glowR = half * 1.48f;
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), glowR, glowR),
                    gCol.Get(), gBrush.GetAddressOf());
                if (gBrush) {
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), glowR, glowR), gBrush.Get());
                }
            }
        }

        if (s.kind == SlotItem::Kind::LibraryEntry || s.kind == SlotItem::Kind::RunningStack) {
            bool isRunningStack = (s.kind == SlotItem::Kind::RunningStack);
            const std::vector<AppEntry>& preview4 = isRunningStack ? runningPreview4_ : suggestPreview4_;
            float openBlend = isRunningStack ? runningOpenBlend_ : libraryOpenBlend_;
            float pressFactor = s.pressAnim;

            // 二级窗口从本图标位置生长打开后，底层 Dock 图标顺滑让位柔隐（消除重复感并形成无缝交接）
            float handoffAlpha = itemAlpha * (1.0f - 0.72f * openBlend);
            if (openBlend > 0.01f) {
                float shrinkOut = 0.08f * openBlend;
                float hx = (r.left + r.right) * 0.5f;
                float hy = (r.top + r.bottom) * 0.5f;
                float hw = (r.right - r.left) * 0.5f * (1.0f - shrinkOut);
                float hh = (r.bottom - r.top) * 0.5f * (1.0f - shrinkOut);
                r = D2D1::RectF(hx - hw, hy - hh, hx + hw, hy + hh);
                radius *= (1.0f - shrinkOut);
            }

            // 1. 极简对称顶部磨砂折边（彻底告别左侧横向重影卡片）
            float tabLift = (2.4f + 2.2f * s.hoverAnim + 1.8f * openBlend - 1.2f * pressFactor) * scale;
            float tabInset = 6.2f * scale;
            D2D1_RECT_F tabR = D2D1::RectF(
                r.left + tabInset,
                r.top - tabLift,
                r.right - tabInset,
                r.top + radius * 0.85f);
            if (tabR.right > tabR.left + 8.0f) {
                float tabRad = std::max(4.0f, radius * 0.48f);
                ComPtr<ID2D1SolidColorBrush> tabFill, tabRim;
                D2D1_COLOR_F tfCol = isRunningStack
                    ? D2D1::ColorF(0.62f, 0.80f, 1.00f, (dockPalette.lightTheme ? 0.34f : 0.28f) * handoffAlpha)
                    : D2D1::ColorF(1.00f, 1.00f, 1.00f, (dockPalette.lightTheme ? 0.40f : 0.24f) * handoffAlpha);
                ctx->CreateSolidColorBrush(tfCol, tabFill.GetAddressOf());
                if (tabFill) ctx->FillRoundedRectangle(D2D1::RoundedRect(tabR, tabRad, tabRad), tabFill.Get());
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.52f * handoffAlpha), tabRim.GetAddressOf());
                if (tabRim) ctx->DrawRoundedRectangle(D2D1::RoundedRect(tabR, tabRad, tabRad), tabRim.Get(), 0.75f);
            }

            // 2. 高级光学水晶玻璃主体（同步抽取桌面模糊背景做局部折射）
            GlassPalette folderPal = dockPalette;
            if (isRunningStack) {
                folderPal.glassTop = dockPalette.lightTheme
                    ? D2D1::ColorF(0.84f, 0.92f, 1.00f, 0.42f)
                    : D2D1::ColorF(0.24f, 0.42f, 0.68f, 0.48f);
                folderPal.glassBottom = dockPalette.lightTheme
                    ? D2D1::ColorF(0.66f, 0.80f, 0.98f, 0.34f)
                    : D2D1::ColorF(0.12f, 0.24f, 0.44f, 0.58f);
                folderPal.rimTop = D2D1::ColorF(0.88f, 0.95f, 1.00f, 0.88f);
            } else {
                folderPal.glassTop = dockPalette.lightTheme
                    ? D2D1::ColorF(0.98f, 0.99f, 1.00f, 0.36f)
                    : D2D1::ColorF(0.28f, 0.32f, 0.42f, 0.46f);
                folderPal.glassBottom = dockPalette.lightTheme
                    ? D2D1::ColorF(0.86f, 0.90f, 0.97f, 0.28f)
                    : D2D1::ColorF(0.14f, 0.17f, 0.25f, 0.56f);
            }
            D2D1_RECT_F folderSrc{};
            const D2D1_RECT_F* folderSrcPtr = nullptr;
            if (blurredBackdrop_) {
                D2D1_SIZE_F bmpSz = blurredBackdrop_->GetSize();
                folderSrc = D2D1::RectF(
                    std::clamp((r.left / winWidthDip_) * bmpSz.width, 0.0f, bmpSz.width),
                    std::clamp((r.top / winHeightDip_) * bmpSz.height, 0.0f, bmpSz.height),
                    std::clamp((r.right / winWidthDip_) * bmpSz.width, 0.0f, bmpSz.width),
                    std::clamp((r.bottom / winHeightDip_) * bmpSz.height, 0.0f, bmpSz.height));
                folderSrcPtr = &folderSrc;
            }
            DrawLiquidGlassPanel(d2dFactory, ctx, r, radius, folderPal, handoffAlpha,
                                 blurredBackdrop_.Get(), folderSrcPtr, noiseBrush_.Get(), 2);

            // 内部微凹玻璃井衬底，托起 2x2 精致应用小图标
            float innerPad = 3.2f * scale;
            D2D1_RECT_F wellR = D2D1::RectF(r.left + innerPad, r.top + innerPad, r.right - innerPad, r.bottom - innerPad);
            if (wellR.right > wellR.left + 8.0f) {
                ComPtr<ID2D1SolidColorBrush> wellBr;
                ctx->CreateSolidColorBrush(
                    dockPalette.lightTheme
                        ? D2D1::ColorF(0.06f, 0.10f, 0.20f, 0.07f * handoffAlpha)
                        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.20f * handoffAlpha),
                    wellBr.GetAddressOf());
                if (wellBr) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(wellR, std::max(3.0f, radius - innerPad), std::max(3.0f, radius - innerPad)),
                        wellBr.Get());
                }
            }

            float pad = std::max(3.8f * scale, (6.2f - s.hoverAnim * 0.6f - openBlend * 0.8f + pressFactor * 1.8f) * scale);
            float gap = std::max(2.2f * scale, (3.8f + s.hoverAnim * 0.7f + openBlend * 1.6f - pressFactor * 1.2f) * scale);
            float subSize = ((r.right - r.left) - pad * 2.0f - gap) * 0.5f;
            float subRadius = std::max(3.0f, subSize * 0.25f);
            for (size_t k = 0; k < 4; ++k) {
                int row = static_cast<int>(k / 2);
                int col = static_cast<int>(k % 2);
                float sx = r.left + pad + col * (subSize + gap);
                float sy = r.top + pad + row * (subSize + gap);
                D2D1_RECT_F subRect = D2D1::RectF(sx, sy, sx + subSize, sy + subSize);

                if (k < preview4.size()) {
                    const AppEntry& subApp = preview4[k];
                    ID2D1Bitmap1* bmp = icons_->GetBitmap(subApp, ctx, device_->WicFactory());
                    DrawSquircleIcon(d2dFactory, ctx, bmp, subRect, subRadius, subApp.needsBackingPlate,
                                     handoffAlpha, s.hoverAnim * 0.35f);
                } else {
                    ComPtr<ID2D1SolidColorBrush> emptySub;
                    ctx->CreateSolidColorBrush(
                        D2D1::ColorF(1.0f, 1.0f, 1.0f, (isRunningStack ? 0.14f : 0.18f) * handoffAlpha),
                        emptySub.GetAddressOf());
                    if (emptySub) ctx->FillRoundedRectangle(D2D1::RoundedRect(subRect, subRadius, subRadius), emptySub.Get());
                }
            }
            if (s.pressAnim > 0.01f) {
                ComPtr<ID2D1SolidColorBrush> pressMask;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f * s.pressAnim * handoffAlpha), pressMask.GetAddressOf());
                if (pressMask) ctx->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), pressMask.Get());
            }

            if (isRunningStack && runningTotalCount_ > 0) {
                // 精致液态蓝晶微胶囊数字角标 + 底部运行指示点
                wchar_t cntW[16];
                if (runningTotalCount_ > 99) std::swprintf(cntW, 16, L"99+");
                else std::swprintf(cntW, 16, L"%zu", runningTotalCount_);
                float bW = std::max(16.0f * scale, (runningTotalCount_ >= 10 ? 20.5f : 16.0f) * scale);
                float bH = 15.5f * scale;
                D2D1_RECT_F badgeR = D2D1::RectF(
                    r.right - bW + 3.0f * scale,
                    r.top - 3.0f * scale,
                    r.right + 3.0f * scale,
                    r.top + bH - 3.0f * scale);
                ComPtr<ID2D1SolidColorBrush> bSh, bRim;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.26f * handoffAlpha), bSh.GetAddressOf());
                if (bSh) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(badgeR.left, badgeR.top + 1.0f, badgeR.right, badgeR.bottom + 1.0f),
                                          bH * 0.5f, bH * 0.5f),
                        bSh.Get());
                }
                D2D1_GRADIENT_STOP bgStops[2] = {
                    {0.0f, D2D1::ColorF(0.28f, 0.64f, 1.00f, 0.94f * handoffAlpha)},
                    {1.0f, D2D1::ColorF(0.14f, 0.46f, 0.92f, 0.96f * handoffAlpha)}
                };
                ComPtr<ID2D1GradientStopCollection> bgCol;
                ComPtr<ID2D1LinearGradientBrush> bBg;
                if (SUCCEEDED(ctx->CreateGradientStopCollection(bgStops, 2, bgCol.GetAddressOf())) && bgCol) {
                    ctx->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(badgeR.left, badgeR.top),
                                                            D2D1::Point2F(badgeR.left, badgeR.bottom)),
                        bgCol.Get(), bBg.GetAddressOf());
                }
                if (bBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(badgeR, bH * 0.5f, bH * 0.5f), bBg.Get());
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f * handoffAlpha), bRim.GetAddressOf());
                if (bRim) ctx->DrawRoundedRectangle(D2D1::RoundedRect(badgeR, bH * 0.5f, bH * 0.5f), bRim.Get(), 0.75f);
                if (fmtBadge_) {
                    DrawTextWithShadow(ctx, cntW, fmtBadge_.Get(), badgeR,
                                       D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * handoffAlpha), 0.25f);
                }

                if (s.dotAnim > 0.01f) {
                    float dotY = dynCapRect.bottom - 6.5f;
                    float dA = std::clamp(s.dotAnim, 0.0f, 1.0f);
                    ComPtr<ID2D1SolidColorBrush> dotBrush;
                    ctx->CreateSolidColorBrush(D2D1::ColorF(0.32f, 0.68f, 1.0f, 0.95f * dA * alpha), dotBrush.GetAddressOf());
                    if (dotBrush) {
                        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, dotY), 2.2f * dA, 2.2f * dA), dotBrush.Get());
                    }
                }
            }
        } else if (s.hasApp) {
            ID2D1Bitmap1* bmp = icons_->GetBitmap(s.appData, ctx, device_->WicFactory());
            DrawSquircleIcon(d2dFactory, ctx, bmp, r, radius, s.appData.needsBackingPlate, itemAlpha, iconElev);
            if (s.pressAnim > 0.01f) {
                ComPtr<ID2D1SolidColorBrush> pressMask;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f * s.pressAnim * itemAlpha), pressMask.GetAddressOf());
                if (pressMask) ctx->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), pressMask.Get());
            }

            if (s.dotAnim > 0.01f && !isDetaching) {
                float dotY = dynCapRect.bottom - 6.5f;
                float dA = std::clamp(s.dotAnim, 0.0f, 1.0f);
                float act = std::clamp(s.activeAnim, 0.0f, 1.0f);
                float halfW = (2.2f + 4.8f * act) * dA;
                float halfH = (2.2f - 0.55f * act) * dA;
                float dotR = halfH;

                D2D1_ROUNDED_RECT dotShadow = D2D1::RoundedRect(
                    D2D1::RectF(cx - halfW, dotY - halfH + 0.6f, cx + halfW, dotY + halfH + 0.6f), dotR, dotR);
                ComPtr<ID2D1SolidColorBrush> shBrush;
                ctx->CreateSolidColorBrush(
                    D2D1::ColorF(0.0f, 0.0f, 0.0f, (dockPalette.lightTheme ? 0.38f : 0.32f) * dA * alpha),
                    shBrush.GetAddressOf());
                if (shBrush) ctx->FillRoundedRectangle(dotShadow, shBrush.Get());

                float colR = 1.0f + (0.26f - 1.0f) * act;
                float colG = 1.0f + (0.62f - 1.0f) * act;
                float colB = 1.0f;
                D2D1_ROUNDED_RECT dotPill = D2D1::RoundedRect(
                    D2D1::RectF(cx - halfW, dotY - halfH, cx + halfW, dotY + halfH), dotR, dotR);
                ComPtr<ID2D1SolidColorBrush> dotBrush;
                ctx->CreateSolidColorBrush(D2D1::ColorF(colR, colG, colB, 0.96f * dA * alpha), dotBrush.GetAddressOf());
                if (dotBrush) ctx->FillRoundedRectangle(dotPill, dotBrush.Get());

                if (act > 0.15f) {
                    ComPtr<ID2D1SolidColorBrush> specBrush;
                    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.50f * act * dA * alpha), specBrush.GetAddressOf());
                    if (specBrush) {
                        ctx->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(cx - halfW * 0.72f, dotY - halfH * 0.80f,
                                                          cx + halfW * 0.72f, dotY - halfH * 0.25f),
                                              0.4f, 0.4f),
                            specBrush.Get());
                    }
                }
            }
        }

        if ((isDetaching || isPinning) && fmtTip_) {
            std::wstring dragTip = isDetaching ? L"松手移出 Dock" : L"松手固定到 Dock";
            ComPtr<IDWriteTextLayout> dLayout;
            if (SUCCEEDED(device_->DWriteFactory()->CreateTextLayout(
                    dragTip.c_str(), static_cast<UINT32>(dragTip.size()),
                    fmtTip_.Get(), 170.0f, 28.0f, dLayout.GetAddressOf())) && dLayout) {
                DWRITE_TEXT_METRICS tm{};
                dLayout->GetMetrics(&tm);
                float tw = std::clamp(tm.width + 22.0f, 84.0f, 170.0f);
                float tBot = std::max(34.0f, r.top - 8.0f);
                float tLeft = std::clamp(cx - tw * 0.5f, 8.0f, winWidthDip_ - tw - 8.0f);
                D2D1_RECT_F tipRect = D2D1::RectF(tLeft, tBot - 28.0f, tLeft + tw, tBot);
                DrawLiquidGlassPanel(d2dFactory, ctx, tipRect, 14.0f, cachedTipPalette_, alpha, nullptr, nullptr, nullptr, 3);
                DrawTextWithShadow(ctx, dragTip, fmtTip_.Get(), tipRect,
                                   D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha), 0.35f);
            }
        }

        // 双层液态玻璃折射点击涟漪光环 + 中心柔和冷白闪光晕
        if (s.clickPulse > 0.0f) {
            float p = std::clamp(s.clickPulse, 0.0f, 1.0f);
            float flashA = 0.28f * std::pow(1.0f - p, 2.8f) * alpha;
            if (flashA > 0.005f) {
                D2D1_GRADIENT_STOP fStops[2] = {
                    {0.0f, D2D1::ColorF(0.95f, 0.98f, 1.0f, flashA)},
                    {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
                };
                ComPtr<ID2D1GradientStopCollection> fCol;
                ComPtr<ID2D1RadialGradientBrush> fBrush;
                float flashR = half * 1.35f;
                if (SUCCEEDED(ctx->CreateGradientStopCollection(fStops, 2, fCol.GetAddressOf())) && fCol) {
                    ctx->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), flashR, flashR),
                        fCol.Get(), fBrush.GetAddressOf());
                    if (fBrush) {
                        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), flashR, flashR), fBrush.Get());
                    }
                }
            }

            float rippleHalf = half * (0.80f + 0.82f * p);
            float rippleRad = (radius / std::max(1.0f, half)) * rippleHalf;
            float ringA = 0.72f * (1.0f - p) * (1.0f - p) * alpha;
            ComPtr<ID2D1SolidColorBrush> ringBrush;
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, ringA), ringBrush.GetAddressOf());
            if (ringBrush) {
                ctx->DrawRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(cx - rippleHalf, cy - rippleHalf, cx + rippleHalf, cy + rippleHalf),
                        rippleRad, rippleRad),
                    ringBrush.Get(),
                    std::max(0.9f, 2.2f * (1.0f - p)));
            }

            if (p > 0.10f) {
                float p2 = (p - 0.10f) / 0.90f;
                float rippleHalf2 = half * (0.90f + 0.95f * p2);
                float rippleRad2 = (radius / std::max(1.0f, half)) * rippleHalf2;
                float ringA2 = 0.38f * (1.0f - p2) * (1.0f - p2) * alpha;
                ComPtr<ID2D1SolidColorBrush> ringBrush2;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.86f, 0.94f, 1.0f, ringA2), ringBrush2.GetAddressOf());
                if (ringBrush2) {
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(cx - rippleHalf2, cy - rippleHalf2, cx + rippleHalf2, cy + rippleHalf2),
                            rippleRad2, rippleRad2),
                        ringBrush2.Get(),
                        std::max(0.7f, 1.6f * (1.0f - p2)));
                }
            }
        }
    }

    if (poofPhase_ > 0.0f) {
        float p = std::clamp(poofPhase_, 0.0f, 1.0f);
        float ease = 1.0f - (1.0f - p) * (1.0f - p);
        float pAlpha = 0.62f * (1.0f - p) * (1.0f - p) * alpha;
        if (pAlpha > 0.005f) {
            for (int k = 0; k < 6; ++k) {
                float ang = static_cast<float>(k) * (2.0f * kPi / 6.0f) + 0.35f;
                float dist = 8.0f + 26.0f * ease;
                float px = poofX_ + std::cos(ang) * dist;
                float py = poofY_ + std::sin(ang) * dist * 0.78f;
                float pr = (16.0f - 5.0f * p) * (0.75f + 0.25f * std::sin(ang * 2.0f));
                D2D1_GRADIENT_STOP pStops[2] = {
                    {0.0f, D2D1::ColorF(0.96f, 0.98f, 1.0f, pAlpha)},
                    {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
                };
                ComPtr<ID2D1GradientStopCollection> pCol;
                ComPtr<ID2D1RadialGradientBrush> pBrush;
                if (SUCCEEDED(ctx->CreateGradientStopCollection(pStops, 2, pCol.GetAddressOf())) && pCol) {
                    ctx->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(D2D1::Point2F(px, py), D2D1::Point2F(0, 0), pr, pr),
                        pCol.Get(), pBrush.GetAddressOf());
                    if (pBrush) {
                        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), pr, pr), pBrush.Get());
                    }
                }
            }
        }
    }

    if (hoveredIdx_ >= 0 && hoveredIdx_ < static_cast<int>(slots_.size()) && !dragging_ && slideProgress_ < 0.35f) {
        size_t hIdx = static_cast<size_t>(hoveredIdx_);
        const auto& hs = slots_[hIdx];
        std::wstring tipW;
        if (hs.kind == SlotItem::Kind::SystemVolume) {
            wchar_t vbuf[64];
            if (audioMuted_) {
                std::swprintf(vbuf, 64, L"控制中心 · 已静音 · 滚轮调节");
            } else {
                int pct = static_cast<int>(std::lround(audioLevel_ * 100.0f));
                std::swprintf(vbuf, 64, L"控制中心 · 音量 %d%% · 滚轮调节", pct);
            }
            tipW = vbuf;
        } else if (hs.kind == SlotItem::Kind::SystemClock) {
            tipW = clockTooltipW_;
        } else if (hs.kind == SlotItem::Kind::RunningStack) {
            wchar_t rbuf[64];
            if (runningTotalCount_ > 0) {
                std::swprintf(rbuf, 64, L"正在运行 · %zu 个应用", runningTotalCount_);
            } else {
                std::swprintf(rbuf, 64, L"正在运行 · 暂无活跃应用");
            }
            tipW = rbuf;
        } else if (hs.kind != SlotItem::Kind::Separator && !hs.label.empty()) {
            tipW = Utf8ToWide(hs.label);
        }

        if (!tipW.empty() && hs.hoverAnim > 0.08f && fmtTip_) {
            float tAlpha = std::min(1.0f, hs.hoverAnim * 1.25f) * alpha;
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(device_->DWriteFactory()->CreateTextLayout(
                    tipW.c_str(), static_cast<UINT32>(tipW.size()), fmtTip_.Get(), 300.0f, 30.0f, layout.GetAddressOf())) &&
                layout) {
                DWRITE_TEXT_METRICS tm{};
                layout->GetMetrics(&tm);
                float tipW_dip = std::clamp(tm.width + 26.0f, 56.0f, 300.0f);
                float tipH = 30.0f;
                float cx = (hs.baseRect.left + hs.baseRect.right) * 0.5f + offsetX[hIdx];
                float iconTopOffset = (hs.kind >= SlotItem::Kind::SystemVolume)
                    ? dynCapRect.top
                    : (hs.baseRect.bottom + slideY - iconSizeDip_ * (1.0f + (kHoverScaleMax - 1.0f) * hs.hoverAnim));
                float tipBottom = std::min(dynCapRect.top, iconTopOffset) - 11.0f + (1.0f - std::min(1.0f, hs.hoverAnim)) * 5.0f;
                float tipLeft = std::clamp(cx - tipW_dip * 0.5f, 8.0f, winWidthDip_ - tipW_dip - 8.0f);
                D2D1_RECT_F tipRect = D2D1::RectF(tipLeft, tipBottom - tipH, tipLeft + tipW_dip, tipBottom);

                DrawLiquidGlassPanel(d2dFactory, ctx, tipRect, 15.0f, cachedTipPalette_, tAlpha, nullptr, nullptr, nullptr, 3);

                // macOS 风格底部倒三角指向箭头
                float arrowX = std::clamp(cx, tipLeft + 14.0f, tipRect.right - 14.0f);
                float tipY = tipRect.bottom;
                ComPtr<ID2D1PathGeometry> triGeom;
                if (SUCCEEDED(d2dFactory->CreatePathGeometry(triGeom.GetAddressOf())) && triGeom) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(triGeom->Open(sink.GetAddressOf())) && sink) {
                        sink->BeginFigure(D2D1::Point2F(arrowX - 5.0f, tipY - 0.5f), D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine(D2D1::Point2F(arrowX, tipY + 4.5f));
                        sink->AddLine(D2D1::Point2F(arrowX + 5.0f, tipY - 0.5f));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        D2D1_COLOR_F triCol = cachedTipPalette_.glassBottom;
                        triCol.a *= tAlpha;
                        ComPtr<ID2D1SolidColorBrush> triBrush;
                        ctx->CreateSolidColorBrush(triCol, triBrush.GetAddressOf());
                        if (triBrush) ctx->FillGeometry(triGeom.Get(), triBrush.Get());

                        D2D1_COLOR_F triRimCol = cachedTipPalette_.rimBottom;
                        triRimCol.a *= 0.85f * tAlpha;
                        ComPtr<ID2D1SolidColorBrush> triRimBrush;
                        ctx->CreateSolidColorBrush(triRimCol, triRimBrush.GetAddressOf());
                        if (triRimBrush) {
                            ctx->DrawLine(D2D1::Point2F(arrowX - 5.0f, tipY),
                                          D2D1::Point2F(arrowX, tipY + 4.5f), triRimBrush.Get(), 0.9f);
                            ctx->DrawLine(D2D1::Point2F(arrowX, tipY + 4.5f),
                                          D2D1::Point2F(arrowX + 5.0f, tipY), triRimBrush.Get(), 0.9f);
                        }
                    }
                }

                DrawTextWithShadow(ctx, tipW, fmtTip_.Get(), tipRect,
                                   D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * tAlpha), 0.35f);
            }
        }
    }

    if (toastAnim_ > 0.01f && !toastTextW_.empty() && fmtTip_ && hoveredIdx_ < 0 && slideProgress_ < 0.4f) {
        float tVis = std::clamp(toastAnim_, 0.0f, 1.0f);
        float tAlpha = alpha * tVis;
        float tOffY = (1.0f - tVis) * 8.0f;
        ComPtr<IDWriteTextLayout> tLayout;
        if (SUCCEEDED(device_->DWriteFactory()->CreateTextLayout(
                toastTextW_.c_str(), static_cast<UINT32>(toastTextW_.size()),
                fmtTip_.Get(), 460.0f, 32.0f, tLayout.GetAddressOf())) && tLayout) {
            DWRITE_TEXT_METRICS tm{};
            tLayout->GetMetrics(&tm);
            float tw = std::clamp(tm.width + 28.0f, 120.0f, std::max(160.0f, winWidthDip_ - 20.0f));
            float th = 32.0f;
            float cxCap = (dynCapRect.left + dynCapRect.right) * 0.5f;
            float tLeft = std::clamp(cxCap - tw * 0.5f, 8.0f, winWidthDip_ - tw - 8.0f);
            float tBot = dynCapRect.top - 12.0f + tOffY;
            D2D1_RECT_F toastRect = D2D1::RectF(tLeft, tBot - th, tLeft + tw, tBot);
            DrawLiquidGlassPanel(d2dFactory, ctx, toastRect, 16.0f, cachedTipPalette_, tAlpha, nullptr, nullptr, nullptr, 3);
            DrawTextWithShadow(ctx, toastTextW_, fmtTip_.Get(), toastRect,
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * tAlpha), 0.35f);
        }
    }

    HRESULT hr = surface_.EndDrawAndPresent();
    if (IsDeviceLostError(hr)) {
        if (callbacks_.onDeviceLost) callbacks_.onDeviceLost();
        return false;
    }
    if (needsPostPaintTrim_ && !animTimerActive_) {
        needsPostPaintTrim_ = false;
        device_->TrimMemory();
    }
    return SUCCEEDED(hr);
}

void DockWindow::RequestRender() {
    if (!hwnd_) return;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DockWindow::StartAnimTimer() {
    if (!hwnd_ || animTimerActive_) return;
    lastTickMs_ = GetTickCount64();
    SetTimer(hwnd_, kDockAnimTimerId, 15, nullptr);
    animTimerActive_ = true;
}

void DockWindow::StopAnimTimer() {
    if (hwnd_ && animTimerActive_) {
        KillTimer(hwnd_, kDockAnimTimerId);
    }
    animTimerActive_ = false;
}

float DockWindow::TargetHoverWeight(size_t idx) const {
    if (dragging_) {
        return (static_cast<int>(idx) == hoveredIdx_) ? 0.65f : 0.0f;
    }
    if (slots_[idx].kind == SlotItem::Kind::Separator) return 0.0f;
    if (slots_[idx].kind >= SlotItem::Kind::SystemVolume) {
        return (static_cast<int>(idx) == hoveredIdx_) ? 1.0f : 0.0f;
    }
    if (!mouseInAppMagnifyZone_) return 0.0f;

    // 严格使用静止基准中心计算余弦钟形放大曲线，彻底消除位置耦合正反馈抖动
    float baseCx = (slots_[idx].baseRect.left + slots_[idx].baseRect.right) * 0.5f;
    return ComputeCosineMagnification(mouseDipX_ - baseCx, magnifyRadiusDip_);
}

void DockWindow::TriggerBounce(size_t idx) {
    if (idx < slots_.size()) {
        slots_[idx].bouncePhase = 0.005f;
        StartAnimTimer();
    }
}

void DockWindow::TriggerClickPulse(size_t idx) {
    if (idx < slots_.size()) {
        slots_[idx].clickPulse = 0.005f;
        StartAnimTimer();
    }
}

void DockWindow::StepAnimations() {
    ULONGLONG now = GetTickCount64();
    float dt = std::clamp(static_cast<float>(now - lastTickMs_) / 1000.0f, 0.001f, 0.05f);
    lastTickMs_ = now;

    // 临界/微过阻尼弹簧参数（kStiffness=340, kDamping=32 -> 迅速顺滑跟随且不震荡）
    constexpr float kStiffness = 340.0f;
    constexpr float kDamping = 32.0f;
    constexpr int kSubSteps = 2;
    float subDt = dt / static_cast<float>(kSubSteps);

    bool stillMoving = false;

    for (size_t i = 0; i < slots_.size(); ++i) {
        float target = TargetHoverWeight(i);
        auto& s = slots_[i];
        if (std::abs(target - s.hoverAnim) > 0.001f || std::abs(s.hoverVel) > 0.004f) {
            for (int step = 0; step < kSubSteps; ++step) {
                float accel = kStiffness * (target - s.hoverAnim) - kDamping * s.hoverVel;
                s.hoverVel += accel * subDt;
                s.hoverAnim += s.hoverVel * subDt;
            }
            s.hoverAnim = std::clamp(s.hoverAnim, 0.0f, 1.08f);
            if (std::abs(target - s.hoverAnim) <= 0.001f && std::abs(s.hoverVel) <= 0.004f) {
                s.hoverAnim = target;
                s.hoverVel = 0.0f;
            } else {
                stillMoving = true;
            }
        } else {
            s.hoverAnim = target;
            s.hoverVel = 0.0f;
        }

        if (s.bouncePhase > 0.0f) {
            s.bouncePhase += dt / 1.22f;
            if (s.bouncePhase >= 1.0f) {
                s.bouncePhase = 0.0f;
            } else {
                stillMoving = true;
            }
        }
    }

    float kSlide = 1.0f - std::exp(-16.0f * dt);
    float kPress = 1.0f - std::exp(-28.0f * dt);
    float kDot = 1.0f - std::exp(-14.0f * dt);
    float kActive = 1.0f - std::exp(-16.0f * dt);
    for (size_t i = 0; i < slots_.size(); ++i) {
        auto& s = slots_[i];
        float targetPress = (static_cast<int>(i) == pressedIdx_ && !dragging_) ? 1.0f : 0.0f;
        float pDiff = targetPress - s.pressAnim;
        if (std::abs(pDiff) > 0.003f) {
            s.pressAnim += pDiff * kPress;
            stillMoving = true;
        } else {
            s.pressAnim = targetPress;
        }

        if (s.clickPulse > 0.0f) {
            s.clickPulse += dt / 0.48f;
            if (s.clickPulse >= 1.0f) {
                s.clickPulse = 0.0f;
            } else {
                stillMoving = true;
            }
        }

        if (s.appearAnim < 1.0f) {
            s.appearAnim = std::min(1.0f, s.appearAnim + dt / 0.24f);
            if (s.appearAnim < 1.0f) stillMoving = true;
        }

        float targetDot = s.isRunning ? 1.0f : 0.0f;
        float dDiff = targetDot - s.dotAnim;
        if (std::abs(dDiff) > 0.004f) {
            s.dotAnim += dDiff * kDot;
            stillMoving = true;
        } else {
            s.dotAnim = targetDot;
        }

        float targetAct = (s.isRunning && s.isActive) ? 1.0f : 0.0f;
        float aDiff = targetAct - s.activeAnim;
        if (std::abs(aDiff) > 0.004f) {
            s.activeAnim += aDiff * kActive;
            stillMoving = true;
        } else {
            s.activeAnim = targetAct;
        }
    }

    if (!departingGhosts_.empty()) {
        for (size_t i = 0; i < departingGhosts_.size();) {
            departingGhosts_[i].progress += dt / 0.24f;
            if (departingGhosts_[i].progress >= 1.0f) {
                departingGhosts_.erase(departingGhosts_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                stillMoving = true;
                ++i;
            }
        }
    }

    if (poofPhase_ > 0.0f) {
        poofPhase_ += dt / 0.38f;
        if (poofPhase_ >= 1.0f) {
            poofPhase_ = 0.0f;
        } else {
            stillMoving = true;
        }
    }

    float sDiff = targetSlideProgress_ - slideProgress_;
    if (std::abs(sDiff) > 0.002f) {
        slideProgress_ += sDiff * kSlide;
        stillMoving = true;
    } else {
        slideProgress_ = targetSlideProgress_;
    }

    float vDiff = targetVisibilityAlpha_ - visibilityAlpha_;
    if (std::abs(vDiff) > 0.002f) {
        visibilityAlpha_ += vDiff * kSlide;
        stillMoving = true;
    } else {
        visibilityAlpha_ = targetVisibilityAlpha_;
        bool shouldHide = (occlusionState_ == WindowOcclusionState::ExclusiveFullscreen) ||
                          (occlusionState_ == WindowOcclusionState::OverlapOrMaximized && !peeking_);
        if (shouldHide && visibilityAlpha_ <= 0.001f && hwnd_) {
            ShowWindow(hwnd_, SW_HIDE);
            UpdatePeekBarState();
        }
    }

    // 光标跟随玻璃高光追踪插值（离开胶囊后渐隐归零并停表，保持空闲 0% CPU/GPU）
    float targetSpec = (mouseInAppMagnifyZone_ && !dragging_) ? 1.0f : 0.0f;
    if (targetSpec > 0.5f && glassSpecularStrength_ <= 0.02f) {
        glassSpecularX_ = mouseDipX_;
    }
    float kSpecStr = 1.0f - std::exp(-12.0f * dt);
    float specDiff = targetSpec - glassSpecularStrength_;
    if (std::abs(specDiff) > 0.005f) {
        glassSpecularStrength_ += specDiff * kSpecStr;
        stillMoving = true;
    } else {
        glassSpecularStrength_ = targetSpec;
    }
    if (glassSpecularStrength_ > 0.01f && targetSpec > 0.5f) {
        float kSpecX = 1.0f - std::exp(-18.0f * dt);
        float xDiff = mouseDipX_ - glassSpecularX_;
        if (std::abs(xDiff) > 0.5f) {
            glassSpecularX_ += xDiff * kSpecX;
            stillMoving = true;
        } else {
            glassSpecularX_ = mouseDipX_;
        }
    }

    if (startupActive_) {
        startupAnim_ = std::min(1.0f, startupAnim_ + dt / 0.68f);
        if (startupAnim_ >= 1.0f) {
            startupActive_ = false;
        } else {
            stillMoving = true;
        }
    }

    float targetToast = toastVisible_ ? 1.0f : 0.0f;
    float toastDiff = targetToast - toastAnim_;
    if (std::abs(toastDiff) > 0.005f) {
        toastAnim_ += toastDiff * kSlide;
        stillMoving = true;
    } else {
        toastAnim_ = targetToast;
        if (!toastVisible_) {
            toastTextW_.clear();
        }
    }

    float kFold = 1.0f - std::exp(-18.0f * dt);
    float targetLibOpen = libraryOpenState_ ? 1.0f : 0.0f;
    if (std::abs(targetLibOpen - libraryOpenBlend_) > 0.005f) {
        libraryOpenBlend_ += (targetLibOpen - libraryOpenBlend_) * kFold;
        stillMoving = true;
    } else {
        libraryOpenBlend_ = targetLibOpen;
    }

    float targetRunOpen = runningOpenState_ ? 1.0f : 0.0f;
    if (std::abs(targetRunOpen - runningOpenBlend_) > 0.005f) {
        runningOpenBlend_ += (targetRunOpen - runningOpenBlend_) * kFold;
        stillMoving = true;
    } else {
        runningOpenBlend_ = targetRunOpen;
    }

    if (!stillMoving) {
        StopAnimTimer();
    }

    Render();
}

bool DockWindow::IsPointInInteractiveArea(float xDip, float yDip) const {
    if (dragging_) return true;
    D2D1_RECT_F dyn = ComputeDynamicCapsuleRect();
    if (xDip >= dyn.left - 4.0f && xDip <= dyn.right + 4.0f &&
        yDip >= dyn.top - 4.0f && yDip <= dyn.bottom + 6.0f) {
        return true;
    }
    return HitTestSlot(xDip, yDip) >= 0;
}

int DockWindow::HitTestSlot(float xDip, float yDip) const {
    std::vector<float> offsetX;
    float totalExtraW = 0.0f;
    ComputeDynamicSlotOffsets(offsetX, totalExtraW);
    float slideY = slideProgress_ * kSlideDistanceDip;

    for (size_t i = 0; i < slots_.size(); ++i) {
        const auto& s = slots_[i];
        if (s.kind == SlotItem::Kind::Separator) continue;
        if (s.kind >= SlotItem::Kind::SystemVolume) {
            D2D1_RECT_F hit = D2D1::RectF(s.baseRect.left + offsetX[i] - 2.0f, s.baseRect.top + slideY - 4.0f,
                                          s.baseRect.right + offsetX[i] + 2.0f, s.baseRect.bottom + slideY + 4.0f);
            if (xDip >= hit.left && xDip <= hit.right && yDip >= hit.top && yDip <= hit.bottom) {
                return static_cast<int>(i);
            }
            continue;
        }
        float scale = 1.0f + (kHoverScaleMax - 1.0f) * s.hoverAnim;
        float size = iconSizeDip_ * scale;
        float cx = (s.baseRect.left + s.baseRect.right) * 0.5f + offsetX[i];
        float bottomY = s.baseRect.bottom + slideY;
        float topY = bottomY - size;
        float half = size * 0.5f + 5.0f * layoutScale_;
        D2D1_RECT_F hit = D2D1::RectF(cx - half, topY - 4.0f, cx + half, bottomY + 10.0f);
        if (xDip >= hit.left && xDip <= hit.right && yDip >= hit.top && yDip <= hit.bottom) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DockWindow::HandleLeftDown(float xDip, float yDip) {
    int idx = HitTestSlot(xDip, yDip);
    if (idx < 0) return;

    pressedIdx_ = idx;
    const auto& s = slots_[static_cast<size_t>(idx)];
    if (s.kind == SlotItem::Kind::PinnedApp) {
        dragCandidate_ = true;
        dragging_ = false;
        dragDetaching_ = false;
        dragDynamic_ = false;
        dragPinning_ = false;
        dragPinnedIdx_ = idx;
        dragDynamicIdx_ = -1;
        dragDynamicAppId_.clear();
        dragStartX_ = xDip;
        dragStartY_ = yDip;
        dragCurrentX_ = xDip;
        dragCurrentY_ = yDip;
        dragOrderIds_ = lastPinnedIds_;
        SetCapture(hwnd_);
    } else if (s.kind == SlotItem::Kind::DynamicApp && s.hasApp) {
        dragCandidate_ = true;
        dragging_ = false;
        dragDetaching_ = false;
        dragDynamic_ = true;
        dragPinning_ = false;
        dragPinnedIdx_ = -1;
        dragDynamicIdx_ = idx;
        dragDynamicAppId_ = s.appData.id;
        dragStartX_ = xDip;
        dragStartY_ = yDip;
        dragCurrentX_ = xDip;
        dragCurrentY_ = yDip;
        SetCapture(hwnd_);
    } else {
        SetCapture(hwnd_);
    }
    StartAnimTimer();
}

void DockWindow::HandleMouseMove(float xDip, float yDip) {
    if (hwnd_) KillTimer(hwnd_, kPeekHideTimerId);
    if (!trackingMouse_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        trackingMouse_ = true;
    }

    if (dragCandidate_) {
        dragCurrentX_ = xDip;
        dragCurrentY_ = yDip;
        if (!dragging_ && (std::abs(xDip - dragStartX_) > 7.0f || (dragStartY_ - yDip) > 26.0f)) {
            dragging_ = true;
        }
        if (dragging_) {
            if (dragDynamic_) {
                float pinZoneRight = slots_.empty() ? capsuleRect_.left : capsuleRect_.left + capsulePadXDip_;
                bool foundPinned = false;
                for (const auto& sl : slots_) {
                    if (sl.kind == SlotItem::Kind::PinnedApp) {
                        pinZoneRight = std::max(pinZoneRight, sl.baseRect.right + iconGapDip_ + 10.0f);
                        foundPinned = true;
                    }
                }
                if (!foundPinned && dragDynamicIdx_ >= 0 && dragDynamicIdx_ < static_cast<int>(slots_.size())) {
                    pinZoneRight = slots_[static_cast<size_t>(dragDynamicIdx_)].baseRect.left - 8.0f;
                }
                dragPinning_ = (xDip <= pinZoneRight && yDip >= capsuleRect_.top - 60.0f);
                RequestRender();
                return;
            }
            dragDetaching_ = (yDip < capsuleRect_.top - 48.0f);
            if (!dragDetaching_ && dragPinnedIdx_ >= 0 && dragPinnedIdx_ < static_cast<int>(dragOrderIds_.size())) {
                int targetIdx = dragPinnedIdx_;
                for (size_t i = 0; i < dragOrderIds_.size(); ++i) {
                    const auto& r = slots_[i].baseRect;
                    float mid = (r.left + r.right) * 0.5f;
                    if (xDip < mid && static_cast<int>(i) < dragPinnedIdx_) {
                        targetIdx = static_cast<int>(i);
                        break;
                    }
                    if (xDip > mid && static_cast<int>(i) > dragPinnedIdx_) {
                        targetIdx = static_cast<int>(i);
                    }
                }
                if (targetIdx != dragPinnedIdx_) {
                    std::swap(dragOrderIds_[static_cast<size_t>(dragPinnedIdx_)],
                              dragOrderIds_[static_cast<size_t>(targetIdx)]);
                    dragPinnedIdx_ = targetIdx;
                    hoveredIdx_ = targetIdx;
                    RebuildLayoutAndPosition();
                }
            }
            RequestRender();
            return;
        }
    }

    int newHover = HitTestSlot(xDip, yDip);
    bool inAppZone = false;
    if (newHover >= 0 && slots_[static_cast<size_t>(newHover)].kind < SlotItem::Kind::SystemVolume) {
        inAppZone = true;
    } else if (IsPointInInteractiveArea(xDip, yDip)) {
        // 允许鼠标在两个相邻应用图标间隙滑过时保持连续余弦波浪不骤降
        for (const auto& s : slots_) {
            if (s.kind < SlotItem::Kind::SystemVolume && s.kind != SlotItem::Kind::Separator) {
                if (xDip >= s.baseRect.left - 18.0f && xDip <= s.baseRect.right + 18.0f) {
                    inAppZone = true;
                    break;
                }
            }
        }
    }

    bool changed = false;
    if (newHover != hoveredIdx_) {
        hoveredIdx_ = newHover;
        if (newHover >= 0 && slots_[static_cast<size_t>(newHover)].kind == SlotItem::Kind::SystemVolume) {
            GetSystemAudioState(audioLevel_, audioMuted_);
        }
        changed = true;
    }
    if (inAppZone != mouseInAppMagnifyZone_) {
        mouseInAppMagnifyZone_ = inAppZone;
        changed = true;
    }

    // 把动态胶囊内的鼠标 X 近似反推回静止基准坐标，使连续波峰与鼠标中心精准对齐
    float mappedMouseX = xDip;
    if (inAppZone) {
        D2D1_RECT_F dyn = ComputeDynamicCapsuleRect();
        float dynW = std::max(1.0f, dyn.right - dyn.left);
        float baseW = std::max(1.0f, capsuleRect_.right - capsuleRect_.left);
        mappedMouseX = capsuleRect_.left + ((xDip - dyn.left) / dynW) * baseW;
    }
    if (inAppZone && std::abs(mappedMouseX - mouseDipX_) > 0.5f) {
        mouseDipX_ = mappedMouseX;
        changed = true;
    }

    if (changed) {
        StartAnimTimer();
    }
}

void DockWindow::ShowAppWindowsPickerMenu(int slotIdx) {
    if (slotIdx < 0 || slotIdx >= static_cast<int>(slots_.size())) return;
    if (!slots_[static_cast<size_t>(slotIdx)].hasApp || !callbacks_.onGetAppWindows) return;

    // 在弹出模态菜单前全部按值拷贝所需数据，彻底杜绝后台刷新修改 slots_ 导致的悬空引用
    std::string targetAppId = slots_[static_cast<size_t>(slotIdx)].appData.id;
    bool multiInst = SupportsMultipleInstances(slots_[static_cast<size_t>(slotIdx)].appData);
    D2D1_RECT_F slotBaseRect = slots_[static_cast<size_t>(slotIdx)].baseRect;

    std::vector<AppWindowInfo> windows = callbacks_.onGetAppWindows(targetAppId);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    for (size_t i = 0; i < windows.size() && i < 20; ++i) {
        std::wstring label = windows[i].title;
        if (label.size() > 44) {
            label.resize(41);
            label += L"...";
        }
        if (windows[i].isMinimized) {
            label += L"  [最小化]";
        }
        label = EscapeMenuAmpersands(label);
        UINT flags = MF_STRING | (windows[i].isForeground ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, kCmdWinSelectBase + static_cast<UINT>(i), label.c_str());
    }
    if (multiInst) {
        if (!windows.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdNewInstance, L"＋ 新建窗口");
    }

    std::vector<float> offsetX;
    float totalExtraW = 0.0f;
    ComputeDynamicSlotOffsets(offsetX, totalExtraW);
    float scale = dpi_ / 96.0f;
    float cxDip = (slotBaseRect.left + slotBaseRect.right) * 0.5f + offsetX[static_cast<size_t>(slotIdx)];
    float topDip = capsuleRect_.top + slideProgress_ * kSlideDistanceDip - 16.0f;
    POINT pt{static_cast<LONG>(std::lround(cxDip * scale)),
             static_cast<LONG>(std::lround(topDip * scale))};
    ClientToScreen(hwnd_, &pt);

    HWND prevFg = GetForegroundWindow();
    contextMenuOpen_ = true;
    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenuEx(
        menu,
        TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_RIGHTBUTTON | TPM_CENTERALIGN | TPM_BOTTOMALIGN | TPM_NONOTIFY,
        pt.x, pt.y, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    contextMenuOpen_ = false;
    DestroyMenu(menu);

    // 仅当菜单被取消且焦点仍滞留在本窗口时，才将前台交还给 prevFg，避免抢夺第三方新点选窗口焦点
    if (cmd == 0 && GetForegroundWindow() == hwnd_ && prevFg && IsWindow(prevFg) && prevFg != hwnd_) {
        DWORD pid = 0;
        GetWindowThreadProcessId(prevFg, &pid);
        if (pid != GetCurrentProcessId()) SetForegroundWindow(prevFg);
    }

    if (cmd == kCmdNewInstance) {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].hasApp && slots_[i].appData.id == targetAppId) {
                TriggerClickPulse(i);
                TriggerBounce(i);
                break;
            }
        }
        if (callbacks_.onLaunchNewInstance) callbacks_.onLaunchNewInstance(targetAppId);
    } else if (cmd >= kCmdWinSelectBase && cmd < kCmdWinSelectBase + windows.size()) {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].hasApp && slots_[i].appData.id == targetAppId) {
                TriggerClickPulse(i);
                break;
            }
        }
        HWND targetHwnd = windows[cmd - kCmdWinSelectBase].hwnd;
        if (callbacks_.onActivateWindow) callbacks_.onActivateWindow(targetHwnd);
    }

    POINT cur{};
    GetCursorPos(&cur);
    ScreenToClient(hwnd_, &cur);
    bool inArea = IsPointInInteractiveArea(static_cast<float>(cur.x) / scale,
                                           static_cast<float>(cur.y) / scale);
    if (inArea) {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
    } else if (peeking_ && occlusionState_ == WindowOcclusionState::OverlapOrMaximized) {
        hoveredIdx_ = -1;
        mouseInAppMagnifyZone_ = false;
        SetTimer(hwnd_, kPeekHideTimerId, 260, nullptr);
        StartAnimTimer();
    }
}

bool DockWindow::GetLibraryEntryCenterDipForTest(float& outX, float& outY) const {
    for (const auto& s : slots_) {
        if (s.kind == SlotItem::Kind::LibraryEntry) {
            outX = (s.baseRect.left + s.baseRect.right) * 0.5f;
            outY = (s.baseRect.top + s.baseRect.bottom) * 0.5f;
            return true;
        }
    }
    return false;
}

bool DockWindow::GetRunningStackCenterDipForTest(float& outX, float& outY) const {
    for (const auto& s : slots_) {
        if (s.kind == SlotItem::Kind::RunningStack) {
            outX = (s.baseRect.left + s.baseRect.right) * 0.5f;
            outY = (s.baseRect.top + s.baseRect.bottom) * 0.5f;
            return true;
        }
    }
    return false;
}

bool DockWindow::GetFirstPinnedCenterDipForTest(float& outX, float& outY) const {
    for (const auto& s : slots_) {
        if (s.kind == SlotItem::Kind::PinnedApp) {
            outX = (s.baseRect.left + s.baseRect.right) * 0.5f;
            outY = (s.baseRect.top + s.baseRect.bottom) * 0.5f;
            return true;
        }
    }
    return false;
}

RECT DockWindow::ComputeSlotScreenRectPx(size_t idx) const {
    if (!hwnd_ || idx >= slots_.size()) return RECT{};
    const auto& s = slots_[idx];
    std::vector<float> ox;
    float totalExtraW = 0.0f;
    ComputeDynamicSlotOffsets(ox, totalExtraW);
    float sc = dpi_ / 96.0f;
    float hoverScale = 1.0f + (kHoverScaleMax - 1.0f) * s.hoverAnim;
    float halfDip = iconSizeDip_ * hoverScale * 0.5f;
    float cxDip = (s.baseRect.left + s.baseRect.right) * 0.5f + ox[idx];
    float botDip = s.baseRect.bottom + slideProgress_ * kSlideDistanceDip;
    float topDip = botDip - iconSizeDip_ * hoverScale;
    POINT tl{static_cast<LONG>(std::lround((cxDip - halfDip) * sc)),
             static_cast<LONG>(std::lround(topDip * sc))};
    POINT br{static_cast<LONG>(std::lround((cxDip + halfDip) * sc)),
             static_cast<LONG>(std::lround(botDip * sc))};
    ClientToScreen(hwnd_, &tl);
    ClientToScreen(hwnd_, &br);
    return RECT{tl.x, tl.y, br.x, br.y};
}

void DockWindow::HandleLeftUp(float xDip, float yDip, bool shiftHeld) {
    // 必须先保存并清空按压/拖拽状态再调用 ReleaseCapture()，因为 ReleaseCapture() 会同步触发 WM_CAPTURECHANGED
    bool wasDragCandidate = dragCandidate_;
    bool wasDragging = dragging_;
    bool wasDetaching = dragDetaching_;
    bool wasDragDynamic = dragDynamic_;
    bool wasDragPinning = dragPinning_;
    int clickedDragIdx = dragPinnedIdx_;
    int clickedDynIdx = dragDynamicIdx_;
    std::string clickedDynId = dragDynamicAppId_;
    int pressedIdx = pressedIdx_;

    dragCandidate_ = false;
    dragging_ = false;
    dragDetaching_ = false;
    dragDynamic_ = false;
    dragPinning_ = false;
    dragPinnedIdx_ = -1;
    dragDynamicIdx_ = -1;
    dragDynamicAppId_.clear();
    pressedIdx_ = -1;

    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    if (pressedIdx >= 0) {
        StartAnimTimer();
    }

    auto dispatchAppClick = [&](size_t idx) {
        const auto& s = slots_[idx];
        if (!s.hasApp) return;
        bool multiInst = SupportsMultipleInstances(s.appData);
        if (shiftHeld && multiInst) {
            TriggerClickPulse(idx);
            TriggerBounce(idx);
            if (callbacks_.onLaunchNewInstance) callbacks_.onLaunchNewInstance(s.appData.id);
            return;
        }
        std::vector<AppWindowInfo> wins = (multiInst && callbacks_.onGetAppWindows)
            ? callbacks_.onGetAppWindows(s.appData.id)
            : std::vector<AppWindowInfo>{};
        if (multiInst && wins.size() >= 2) {
            TriggerClickPulse(idx);
            ShowAppWindowsPickerMenu(static_cast<int>(idx));
        } else {
            TriggerClickPulse(idx);
            bool anyRealWin = callbacks_.onGetAppWindows ? !callbacks_.onGetAppWindows(s.appData.id).empty() : false;
            if (!anyRealWin) TriggerBounce(idx);
            if (callbacks_.onLaunchOrToggleApp) callbacks_.onLaunchOrToggleApp(s.appData.id);
        }
    };

    if (wasDragCandidate) {
        if (wasDragDynamic) {
            if (wasDragging && wasDragPinning && !clickedDynId.empty()) {
                if (clickedDynIdx >= 0 && clickedDynIdx < static_cast<int>(slots_.size())) {
                    TriggerClickPulse(static_cast<size_t>(clickedDynIdx));
                }
                if (callbacks_.onTogglePin) {
                    callbacks_.onTogglePin(clickedDynId, true);
                }
                RequestRender();
            } else if (!wasDragging && clickedDynIdx >= 0 && clickedDynIdx < static_cast<int>(slots_.size()) &&
                       HitTestSlot(xDip, yDip) == clickedDynIdx) {
                dispatchAppClick(static_cast<size_t>(clickedDynIdx));
            } else {
                RebuildLayoutAndPosition();
                RequestRender();
            }
            return;
        }
        if (wasDragging && wasDetaching &&
            clickedDragIdx >= 0 && clickedDragIdx < static_cast<int>(dragOrderIds_.size())) {
            std::string removedId = dragOrderIds_[static_cast<size_t>(clickedDragIdx)];
            poofPhase_ = 0.005f;
            poofX_ = std::clamp(xDip, 42.0f, winWidthDip_ - 42.0f);
            poofY_ = std::clamp(yDip, 44.0f, capsuleRect_.top - 12.0f);
            StartAnimTimer();
            if (callbacks_.onTogglePin) {
                callbacks_.onTogglePin(removedId, false);
            }
            RequestRender();
        } else if (wasDragging) {
            if (callbacks_.onPinnedOrderChanged) {
                callbacks_.onPinnedOrderChanged(dragOrderIds_);
            }
            RebuildLayoutAndPosition();
            RequestRender();
        } else if (clickedDragIdx >= 0 && clickedDragIdx < static_cast<int>(slots_.size()) &&
                   HitTestSlot(xDip, yDip) == clickedDragIdx) {
            dispatchAppClick(static_cast<size_t>(clickedDragIdx));
        }
        return;
    }

    if (pressedIdx >= 0) {
        int upHit = HitTestSlot(xDip, yDip);
        if (upHit == pressedIdx && pressedIdx < static_cast<int>(slots_.size())) {
            const size_t idx = static_cast<size_t>(pressedIdx);
            const auto& s = slots_[idx];
            if (s.kind == SlotItem::Kind::DynamicApp && s.hasApp) {
                dispatchAppClick(idx);
            } else if (s.kind == SlotItem::Kind::LibraryEntry) {
                if (callbacks_.onOpenLibrary) {
                    callbacks_.onOpenLibrary(ComputeSlotScreenRectPx(idx));
                }
            } else if (s.kind == SlotItem::Kind::RunningStack) {
                if (callbacks_.onOpenRunningApps) {
                    callbacks_.onOpenRunningApps(ComputeSlotScreenRectPx(idx));
                }
            } else if (s.kind == SlotItem::Kind::SystemVolume) {
                TriggerClickPulse(idx);
                if (callbacks_.onOpenControlCenter) {
                    std::vector<float> ox;
                    float totalExtraW = 0.0f;
                    ComputeDynamicSlotOffsets(ox, totalExtraW);
                    float sc = dpi_ / 96.0f;
                    float slideY = slideProgress_ * kSlideDistanceDip;
                    POINT tl{static_cast<LONG>(std::lround((s.baseRect.left + ox[idx]) * sc)),
                             static_cast<LONG>(std::lround((capsuleRect_.top + slideY) * sc))};
                    POINT br{static_cast<LONG>(std::lround((s.baseRect.right + ox[idx]) * sc)),
                             static_cast<LONG>(std::lround((capsuleRect_.bottom + slideY) * sc))};
                    ClientToScreen(hwnd_, &tl);
                    ClientToScreen(hwnd_, &br);
                    RECT anchorPx{tl.x, tl.y, br.x, br.y};
                    callbacks_.onOpenControlCenter(anchorPx);
                } else {
                    TriggerWinHotkey('A');
                }
            } else if (s.kind == SlotItem::Kind::SystemClock) {
                TriggerClickPulse(idx);
                TriggerWinHotkey('N');
            } else if (s.kind == SlotItem::Kind::ShowDesktop) {
                TriggerClickPulse(idx);
                TriggerWinHotkey('D');
            }
        }
    }
}

void DockWindow::HandleMiddleUp(float xDip, float yDip) {
    int idx = HitTestSlot(xDip, yDip);
    if (idx < 0 || idx >= static_cast<int>(slots_.size())) return;
    const auto& s = slots_[static_cast<size_t>(idx)];
    if (s.kind == SlotItem::Kind::SystemVolume) {
        TriggerClickPulse(static_cast<size_t>(idx));
        ToggleSystemMute(audioLevel_, audioMuted_);
        RequestRender();
    } else if (s.hasApp) {
        TriggerClickPulse(static_cast<size_t>(idx));
        if (SupportsMultipleInstances(s.appData)) {
            // 中键点击支持多开的应用图标：新建一个窗口/新进程实例
            TriggerBounce(static_cast<size_t>(idx));
            if (callbacks_.onLaunchNewInstance) callbacks_.onLaunchNewInstance(s.appData.id);
        } else {
            // 单实例/托盘驻留应用：中键同样走激活/唤醒，杜绝误开冲突进程
            if (callbacks_.onLaunchOrToggleApp) callbacks_.onLaunchOrToggleApp(s.appData.id);
        }
    }
}

void DockWindow::HandleMouseWheel(int delta, float xDip, float yDip) {
    int idx = HitTestSlot(xDip, yDip);
    if (idx >= 0 && idx < static_cast<int>(slots_.size()) &&
        slots_[static_cast<size_t>(idx)].kind == SlotItem::Kind::SystemVolume) {
        float step = (delta > 0) ? 0.04f : -0.04f;
        AdjustSystemVolume(step, audioLevel_, audioMuted_);
        RequestRender();
    }
}

void DockWindow::ShowContextMenu(int screenX, int screenY, int slotIdx) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    bool hasApp = (slotIdx >= 0 && slotIdx < static_cast<int>(slots_.size()) &&
                   slots_[static_cast<size_t>(slotIdx)].hasApp);
    bool isVolumeSlot = (slotIdx >= 0 && slotIdx < static_cast<int>(slots_.size()) &&
                         slots_[static_cast<size_t>(slotIdx)].kind == SlotItem::Kind::SystemVolume);
    std::string targetAppId;
    bool isPinned = false;
    bool isRunning = false;
    bool multiInst = false;
    std::vector<AppWindowInfo> openWindows;

    if (hasApp) {
        const auto& s = slots_[static_cast<size_t>(slotIdx)];
        targetAppId = s.appData.id;
        isPinned = (s.kind == SlotItem::Kind::PinnedApp);
        isRunning = s.isRunning;
        multiInst = SupportsMultipleInstances(s.appData);

        if (callbacks_.onGetAppWindows) {
            openWindows = callbacks_.onGetAppWindows(targetAppId);
        }
        if (!openWindows.empty()) {
            for (size_t i = 0; i < openWindows.size() && i < 12; ++i) {
                std::wstring title = openWindows[i].title;
                if (title.size() > 40) {
                    title.resize(37);
                    title += L"...";
                }
                if (openWindows[i].isMinimized) title += L"  [最小化]";
                title = EscapeMenuAmpersands(title);
                UINT wFlags = MF_STRING | (openWindows[i].isForeground ? MF_CHECKED : 0);
                AppendMenuW(menu, wFlags, kCmdWinSelectBase + static_cast<UINT>(i), title.c_str());
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }

        if (multiInst) {
            AppendMenuW(menu, MF_STRING, kCmdNewInstance, L"＋ 新建窗口");
        } else {
            AppendMenuW(menu, MF_STRING, kCmdActivateApp,
                        (isRunning || !openWindows.empty()) ? L"显示 / 激活窗口" : L"打开应用");
        }
        if (isRunning || !openWindows.empty()) {
            AppendMenuW(menu, MF_STRING, kCmdMinimizeApp, L"最小化 / 还原窗口");
            AppendMenuW(menu, MF_STRING, kCmdCloseApp, L"退出应用");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdPinToggle,
                    isPinned ? L"从 Dock 中移除" : L"在 Dock 中保留");
        AppendMenuW(menu, MF_STRING, kCmdOpenLocation, L"打开文件所在位置");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    } else if (isVolumeSlot) {
        AppendMenuW(menu, MF_STRING | (audioMuted_ ? MF_CHECKED : 0), kCmdToggleMute, L"静音切换");
        AppendMenuW(menu, MF_STRING, kCmdSoundSettings, L"打开声音设置");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING | (immersiveEnabled_ ? MF_CHECKED : 0),
                kCmdToggleImmersive, L"沉浸桌面模式（自动隐藏任务栏与桌面图标）");
    AppendMenuW(menu, MF_STRING | (showTaskbarWidgets_ ? MF_CHECKED : 0),
                kCmdToggleTaskbarWidgets, L"显示任务栏时钟与音量微区");
    AppendMenuW(menu, MF_STRING | (desktopOnlyApps_ ? MF_CHECKED : 0),
                kCmdToggleDesktopOnly, L"资源库仅显示桌面应用");
    AppendMenuW(menu, MF_STRING | (foldRunningIntoStack_ ? MF_CHECKED : 0),
                kCmdToggleFoldRunning, L"将运行中应用收纳进「正在运行」叠层");
    AppendMenuW(menu, MF_STRING | (autoStartEnabled_ ? MF_CHECKED : 0),
                kCmdToggleAutoStart, L"开机自动启动");

    // 「常驻栏」：用户自定义 Dock 左侧固定应用（推荐项置顶，其余按分类收纳，勾选即常驻）
    std::vector<AppEntry> pinPool;
    if (callbacks_.onGetLibraryApps) pinPool = callbacks_.onGetLibraryApps();
    if (pinPool.size() > kCmdPinPickMax) pinPool.resize(kCmdPinPickMax);
    HMENU pinMenu = CreatePopupMenu();
    if (pinMenu) {
        auto isPinnedId = [this](const std::string& id) {
            return std::find(lastPinnedIds_.begin(), lastPinnedIds_.end(), id) != lastPinnedIds_.end();
        };
        auto menuLabel = [](const AppEntry& a) {
            return EscapeMenuAmpersands(Utf8ToWide(a.name));
        };
        bool hasRecommended = false;
        for (size_t i = 0; i < pinPool.size(); ++i) {
            if (!IsExplorerAppEntry(pinPool[i])) continue;
            std::wstring label = menuLabel(pinPool[i]) + L"（推荐常驻）";
            AppendMenuW(pinMenu, MF_STRING | (isPinnedId(pinPool[i].id) ? MF_CHECKED : 0),
                        kCmdPinPickBase + static_cast<UINT>(i), label.c_str());
            hasRecommended = true;
            break;
        }
        if (hasRecommended) AppendMenuW(pinMenu, MF_SEPARATOR, 0, nullptr);
        for (const auto& cat : GetMutableCategories()) {
            HMENU catMenu = nullptr;
            for (size_t i = 0; i < pinPool.size(); ++i) {
                if (pinPool[i].category != cat) continue;
                if (!catMenu) catMenu = CreatePopupMenu();
                if (!catMenu) break;
                AppendMenuW(catMenu, MF_STRING | (isPinnedId(pinPool[i].id) ? MF_CHECKED : 0),
                            kCmdPinPickBase + static_cast<UINT>(i), menuLabel(pinPool[i]).c_str());
            }
            if (catMenu) {
                std::wstring catW = Utf8ToWide(cat);
                AppendMenuW(pinMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(catMenu), catW.c_str());
            }
        }
        // 未归入内置分类的条目统一收纳到「其他」
        HMENU otherMenu = nullptr;
        const auto& cats = GetMutableCategories();
        for (size_t i = 0; i < pinPool.size(); ++i) {
            if (std::find(cats.begin(), cats.end(), pinPool[i].category) != cats.end()) continue;
            if (!otherMenu) otherMenu = CreatePopupMenu();
            if (!otherMenu) break;
            AppendMenuW(otherMenu, MF_STRING | (isPinnedId(pinPool[i].id) ? MF_CHECKED : 0),
                        kCmdPinPickBase + static_cast<UINT>(i), menuLabel(pinPool[i]).c_str());
        }
        if (otherMenu) AppendMenuW(pinMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(otherMenu), L"其他");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(pinMenu), L"常驻栏（自定义 Dock 固定应用）");
    }
    AppendMenuW(menu, MF_STRING, kCmdResetDefaultPins, L"恢复默认常用固定布局 (14 项)");
    AppendMenuW(menu, MF_STRING, kCmdTaskbarSettings, L"打开系统任务栏设置");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdRescan, L"重新扫描应用");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfigDir, L"打开配置目录");
    {
        std::wstring updLabel = L"检查更新\t当前 v";
        updLabel += GLAZEDOCK_VERSION;
        if (!updateMenuSuffixW_.empty()) {
            updLabel += L" · " + updateMenuSuffixW_;
        }
        AppendMenuW(menu, MF_STRING, kCmdCheckUpdates, updLabel.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出程序");

    HWND prevFg = GetForegroundWindow();
    contextMenuOpen_ = true;
    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                screenX, screenY, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    contextMenuOpen_ = false;
    DestroyMenu(menu);

    if (cmd == 0 && GetForegroundWindow() == hwnd_ && prevFg && IsWindow(prevFg) && prevFg != hwnd_) {
        DWORD pid = 0;
        GetWindowThreadProcessId(prevFg, &pid);
        if (pid != GetCurrentProcessId()) {
            SetForegroundWindow(prevFg);
        }
    }

    if (cmd >= kCmdWinSelectBase && cmd < kCmdWinSelectBase + openWindows.size()) {
        if (callbacks_.onActivateWindow) {
            callbacks_.onActivateWindow(openWindows[cmd - kCmdWinSelectBase].hwnd);
        }
    } else if (cmd >= kCmdPinPickBase && cmd < kCmdPinPickBase + pinPool.size()) {
        const AppEntry& picked = pinPool[cmd - kCmdPinPickBase];
        bool nowPinned = std::find(lastPinnedIds_.begin(), lastPinnedIds_.end(), picked.id) != lastPinnedIds_.end();
        if (callbacks_.onTogglePin) callbacks_.onTogglePin(picked.id, !nowPinned);
    } else {
        switch (cmd) {
            case kCmdNewInstance:
                if (hasApp && callbacks_.onLaunchNewInstance) {
                    for (size_t i = 0; i < slots_.size(); ++i) {
                        if (slots_[i].hasApp && slots_[i].appData.id == targetAppId) {
                            TriggerBounce(i);
                            break;
                        }
                    }
                    callbacks_.onLaunchNewInstance(targetAppId);
                }
                break;
            case kCmdActivateApp:
                if (hasApp && callbacks_.onLaunchOrToggleApp) {
                    callbacks_.onLaunchOrToggleApp(targetAppId);
                }
                break;
            case kCmdPinToggle:
                if (hasApp && callbacks_.onTogglePin) callbacks_.onTogglePin(targetAppId, !isPinned);
                break;
            case kCmdMinimizeApp:
                if (hasApp && callbacks_.onMinimizeOrRestoreApp) callbacks_.onMinimizeOrRestoreApp(targetAppId);
                break;
            case kCmdCloseApp:
                if (hasApp && callbacks_.onCloseApp) callbacks_.onCloseApp(targetAppId);
                break;
            case kCmdOpenLocation:
                if (hasApp && callbacks_.onOpenFileLocation) callbacks_.onOpenFileLocation(targetAppId);
                break;
            case kCmdToggleMute:
                ToggleSystemMute(audioLevel_, audioMuted_);
                RequestRender();
                break;
            case kCmdSoundSettings:
                OpenSystemSoundSettings();
                break;
            case kCmdToggleImmersive:
                if (callbacks_.onToggleImmersive) callbacks_.onToggleImmersive();
                break;
            case kCmdToggleTaskbarWidgets:
                if (callbacks_.onToggleTaskbarWidgets) callbacks_.onToggleTaskbarWidgets();
                break;
            case kCmdToggleDesktopOnly:
                if (callbacks_.onToggleDesktopOnlyApps) callbacks_.onToggleDesktopOnlyApps();
                break;
            case kCmdToggleFoldRunning:
                if (callbacks_.onToggleFoldRunningIntoStack) callbacks_.onToggleFoldRunningIntoStack();
                break;
            case kCmdToggleAutoStart:
                if (callbacks_.onToggleAutoStart) callbacks_.onToggleAutoStart();
                break;
            case kCmdResetDefaultPins:
                if (callbacks_.onResetDefaultPins) callbacks_.onResetDefaultPins();
                break;
            case kCmdTaskbarSettings:
                if (callbacks_.onOpenTaskbarSettings) callbacks_.onOpenTaskbarSettings();
                break;
            case kCmdRescan:
                if (callbacks_.onRescanApps) callbacks_.onRescanApps();
                break;
            case kCmdOpenConfigDir:
                if (callbacks_.onOpenConfigDir) callbacks_.onOpenConfigDir();
                break;
            case kCmdCheckUpdates:
                if (callbacks_.onCheckUpdates) callbacks_.onCheckUpdates();
                break;
            case kCmdExit:
                if (callbacks_.onExitApp) callbacks_.onExitApp();
                break;
            default:
                break;
        }
    }

    POINT cur{};
    GetCursorPos(&cur);
    ScreenToClient(hwnd_, &cur);
    float scale = dpi_ / 96.0f;
    bool inArea = IsPointInInteractiveArea(static_cast<float>(cur.x) / scale,
                                           static_cast<float>(cur.y) / scale);
    if (inArea) {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
    } else if (peeking_ && occlusionState_ == WindowOcclusionState::OverlapOrMaximized) {
        hoveredIdx_ = -1;
        mouseInAppMagnifyZone_ = false;
        SetTimer(hwnd_, kPeekHideTimerId, 260, nullptr);
        StartAnimTimer();
    }
}

LRESULT CALLBACK DockWindow::PeekWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self && msg == WM_MOUSEMOVE) {
        if (!self->yieldToOverlay_ &&
            self->occlusionState_ == WindowOcclusionState::OverlapOrMaximized && !self->peeking_) {
            self->peeking_ = true;
            ShowWindow(hwnd, SW_HIDE);
            self->targetVisibilityAlpha_ = 1.0f;
            self->targetSlideProgress_ = 0.0f;
            if (self->hwnd_) {
                ShowWindow(self->hwnd_, SW_SHOWNOACTIVATE);
                SetWindowPos(self->hwnd_, nullptr, 0, 0, 0, 0,
                             SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                SetTimer(self->hwnd_, kPeekHideTimerId, 1400, nullptr);
            }
            self->StartAnimTimer();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK DockWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DockWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    float scale = dpi_ / 96.0f;
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            Render();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            float x = static_cast<float>(pt.x) / scale;
            float y = static_cast<float>(pt.y) / scale;
            return IsPointInInteractiveArea(x, y) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_MOUSEMOVE: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            HandleMouseMove(x, y);
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (!dragCandidate_ && (hoveredIdx_ != -1 || mouseInAppMagnifyZone_)) {
                hoveredIdx_ = -1;
                mouseInAppMagnifyZone_ = false;
                StartAnimTimer();
            }
            if (peeking_ && occlusionState_ == WindowOcclusionState::OverlapOrMaximized && !contextMenuOpen_) {
                SetTimer(hwnd_, kPeekHideTimerId, 380, nullptr);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            HandleLeftDown(x, y);
            return 0;
        }
        case WM_LBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            bool shiftHeld = (wParam & MK_SHIFT) != 0 || ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            HandleLeftUp(x, y, shiftHeld);
            return 0;
        }
        case WM_CAPTURECHANGED: {
            if (reinterpret_cast<HWND>(lParam) != hwnd_ && (dragCandidate_ || dragging_ || pressedIdx_ != -1)) {
                bool wasDragging = dragging_;
                bool wasPressed = (pressedIdx_ != -1);
                dragCandidate_ = false;
                dragging_ = false;
                dragDetaching_ = false;
                dragDynamic_ = false;
                dragPinning_ = false;
                dragPinnedIdx_ = -1;
                dragDynamicIdx_ = -1;
                dragDynamicAppId_.clear();
                pressedIdx_ = -1;
                if (wasDragging) {
                    RebuildLayoutAndPosition();
                    RequestRender();
                } else if (wasPressed) {
                    StartAnimTimer();
                }
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            HandleMiddleUp(x, y);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            float x = static_cast<float>(pt.x) / scale;
            float y = static_cast<float>(pt.y) / scale;
            HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), x, y);
            return 0;
        }
        case WM_RBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd_, &pt);
            int idx = HitTestSlot(x, y);
            ShowContextMenu(pt.x, pt.y, idx);
            return 0;
        }
        case WM_TIMER:
            if (wParam == kDockAnimTimerId) {
                StepAnimations();
                return 0;
            }
            if (wParam == kClockTimerId) {
                RefreshSystemWidgetsData();
                ScheduleNextMinuteClockTimer();
                RequestRender();
                return 0;
            }
            if (wParam == kPeekHideTimerId) {
                KillTimer(hwnd_, kPeekHideTimerId);
                if (peeking_ && occlusionState_ == WindowOcclusionState::OverlapOrMaximized && !contextMenuOpen_) {
                    POINT cur{};
                    GetCursorPos(&cur);
                    ScreenToClient(hwnd_, &cur);
                    if (!IsPointInInteractiveArea(static_cast<float>(cur.x) / scale,
                                                  static_cast<float>(cur.y) / scale)) {
                        peeking_ = false;
                        targetVisibilityAlpha_ = 0.0f;
                        targetSlideProgress_ = 1.0f;
                        StartAnimTimer();
                    }
                }
                return 0;
            }
            if (wParam == kToastTimerId) {
                KillTimer(hwnd_, kToastTimerId);
                toastVisible_ = false;
                StartAnimTimer();
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            dpi_ = static_cast<float>(HIWORD(wParam));
            wallpaperDirty_ = true;
            backdropDirty_ = true;
            paletteDirty_ = true;
            RebuildLayoutAndPosition();
            RequestRender();
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace gd
