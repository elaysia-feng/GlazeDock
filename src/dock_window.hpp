#pragma once

#include "app_model.hpp"
#include "app_scanner.hpp"
#include "fullscreen_monitor.hpp"
#include "icon_cache.hpp"
#include "render_device.hpp"

#include <windows.h>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace gd {

// 计算距离下一分钟整点所需的毫秒数（纯逻辑函数，便于单测边界）
UINT ComputeMsToNextMinute(WORD second, WORD milliseconds);

// macOS Dock 连续余弦钟形放大曲线（distDip=0 -> 1.0, distDip>=radiusDip -> 0.0）
float ComputeCosineMagnification(float distDip, float radiusDip);

// macOS Dock 双段重力衰减弹跳偏移（phase in [0,1] -> 向上位移 DIP）
float ComputeMacBounceOffsetDip(float phase);

// 根据自然胶囊宽度与主屏工作区宽度计算自适应缩放系数（对标 macOS 超宽自动收缩，下限 0.56）
float ComputeDockFitScale(float naturalCapsuleW, float workWidthDip);

// 底部悬浮玻璃 Dock 窗口（macOS 连续弹簧物理动效、多窗口选择器、任务栏微区、智能全屏避让）
class DockWindow {
public:
    struct Callbacks {
        std::function<void(const std::string& appId)> onLaunchOrToggleApp;
        std::function<void(const std::string& appId)> onLaunchNewInstance;
        std::function<std::vector<AppWindowInfo>(const std::string& appId)> onGetAppWindows;
        std::function<void(HWND hwnd)> onActivateWindow;
        std::function<void(const std::string& appId)> onMinimizeOrRestoreApp;
        std::function<void(const std::string& appId)> onCloseApp;
        std::function<void(const RECT& originScreenRectPx)> onOpenLibrary;
        std::function<void(const RECT& anchorScreenRectPx)> onOpenRunningApps;
        std::function<void(const RECT& anchorScreenRectPx)> onOpenControlCenter;
        std::function<void(const std::vector<std::string>& newPinnedOrder)> onPinnedOrderChanged;
        std::function<void(const std::string& appId, bool pin)> onTogglePin;
        std::function<std::vector<AppEntry>()> onGetLibraryApps; // 「常驻栏」自定义菜单所需的全部可固定应用
        std::function<void(const std::string& appId)> onOpenFileLocation;
        std::function<void()> onToggleImmersive;
        std::function<void()> onToggleTaskbarWidgets;
        std::function<void()> onToggleDesktopOnlyApps;
        std::function<void()> onToggleFoldRunningIntoStack;
        std::function<void()> onOpenTaskbarSettings;
        std::function<void()> onRescanApps;
        std::function<void()> onOpenConfigDir;
        std::function<void()> onResetDefaultPins;
        std::function<void()> onToggleAutoStart;
        std::function<void()> onCheckUpdates;
        std::function<void()> onExitApp;
        std::function<void()> onDeviceLost;
    };

    DockWindow() = default;
    ~DockWindow();

    bool Create(HINSTANCE hInst, RenderDevice& device, IconCache& icons, Callbacks callbacks);
    void Destroy();

    // 更新展示数据（全部关键信息按值存储，杜绝 config_.apps 重分配导致的悬空指针）
    void UpdateItems(const AppConfig& config,
                     uint64_t configRevision,
                     const std::vector<std::string>& dynamicRightIds,
                     const std::unordered_set<std::string>& runningIds,
                     const std::string& activeAppId,
                     const std::vector<AppEntry>& runtimeExtraApps,
                     const std::vector<AppEntry>& runningAppsOrdered = {});

    // 同步右键菜单勾选状态与任务栏微区开关
    void SetImmersiveEnabled(bool enabled) { immersiveEnabled_ = enabled; }
    void SetDesktopOnlyAppsEnabled(bool enabled) { desktopOnlyApps_ = enabled; }
    void SetAutoStartEnabled(bool enabled) { autoStartEnabled_ = enabled; }
    void SetFolderOpenState(bool libraryOpen, bool runningOpen);
    void SetUpdateStatusLabel(const std::wstring& suffix) { updateMenuSuffixW_ = suffix; }
    void SetFoldRunningIntoStack(bool fold);
    void SetShowTaskbarWidgets(bool show);

    // 播放 Dock 开机/启动入场动效（平滑弹性升起 + 玻璃扫光 + 图标波浪弹入）
    void TriggerStartupEntrance();

    // 强制重新定位与主题/时间/音量刷新
    void Reposition() { RebuildLayoutAndPosition(); RequestRender(); }
    void RefreshClockAndSchedule();
    void RefreshAudioStatus();
    void ShowStatusToast(const std::wstring& text, UINT durationMs = 2800);

    // 壁纸、主题或显示器配置变更时刷新离屏模糊底纹缓存
    void InvalidateBackdrop(bool reloadWallpaper = true);

    // 设备丢失重建后重新绑定渲染表面
    bool RecreateSurface();

    // 更新全屏/重叠遮挡状态（None=常驻，OverlapOrMaximized=滑出收起并开启底边触发条，ExclusiveFullscreen=彻底隐藏）
    void SetOcclusionState(WindowOcclusionState state);
    void YieldBelowWindow(HWND overlayHwnd);
    WindowOcclusionState GetOcclusionState() const { return occlusionState_; }
    bool IsContextMenuOpen() const { return contextMenuOpen_; }

    // 获取 Dock 所在显示器矩形及胶囊静止参考屏幕矩形
    void GetMonitorAndCapsuleScreenRect(RECT& outMonRect, RECT& outCapsuleScreenRect) const;

    HWND Handle() const { return hwnd_; }
    void RequestRender();

    // 测试辅助接口
    bool RenderFrameForTest() { return Render(); }
    int HitTestForTest(float xDip, float yDip) const { return HitTestSlot(xDip, yDip); }
    bool GetLibraryEntryCenterDipForTest(float& outX, float& outY) const;
    bool GetRunningStackCenterDipForTest(float& outX, float& outY) const;
    bool GetFirstPinnedCenterDipForTest(float& outX, float& outY) const;

private:
    struct SlotItem {
        enum class Kind {
            PinnedApp,
            Separator,
            DynamicApp,
            LibraryEntry,
            RunningStack,
            SystemVolume,
            SystemClock,
            ShowDesktop
        };
        Kind kind = Kind::PinnedApp;
        AppEntry appData;
        bool hasApp = false;
        std::string id;
        std::string label;
        bool isRunning = false;
        bool isActive = false;
        D2D1_RECT_F baseRect{};
        float hoverAnim = 0.0f;   // 0..1（由阻尼弹簧积分驱动）
        float hoverVel = 0.0f;    // 弹簧速度
        float bouncePhase = 0.0f; // 0..1（macOS 三段重力弹跳相位）
        float pressAnim = 0.0f;   // 0..1（按压平滑阻尼压缩进度）
        float clickPulse = 0.0f;  // 0..1（点击松手后的回弹与液态玻璃涟漪相位）
        float appearAnim = 1.0f;  // 0..1（新加入应用槽位的弹入动画）
        float dotAnim = 0.0f;     // 0..1（底部运行指示点平滑显隐）
        float activeAnim = 0.0f;  // 0..1（前台焦点在圆点与蓝色胶囊条之间的平滑形变）
    };

    struct DepartingGhost {
        AppEntry appData;
        float relCx = 0.0f;
        float progress = 0.0f; // 0..1（应用关闭从 Dock 缩隐消散进度）
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PeekWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void RebuildLayoutAndPosition();
    void EnsureBackdropCache(ID2D1DeviceContext* ctx);
    void EnsureCachedResources(ID2D1DeviceContext* ctx);
    void ClearDeviceCachedResources();
    bool Render();
    void StartAnimTimer();
    void StopAnimTimer();
    void StepAnimations();
    void ScheduleNextMinuteClockTimer();
    void RefreshSystemWidgetsData();
    void UpdatePeekBarState();

    float TargetHoverWeight(size_t idx) const;
    void ComputeDynamicSlotOffsets(std::vector<float>& outOffsetX, float& outTotalExtraW) const;
    D2D1_RECT_F ComputeDynamicCapsuleRect() const;
    void TriggerBounce(size_t idx);
    void TriggerClickPulse(size_t idx);
    RECT ComputeSlotScreenRectPx(size_t idx) const;

    int HitTestSlot(float xDip, float yDip) const;
    bool IsPointInInteractiveArea(float xDip, float yDip) const;
    void HandleLeftDown(float xDip, float yDip);
    void HandleMouseMove(float xDip, float yDip);
    void HandleLeftUp(float xDip, float yDip, bool shiftHeld);
    void HandleMiddleUp(float xDip, float yDip);
    void HandleMouseWheel(int delta, float xDip, float yDip);
    void ShowAppWindowsPickerMenu(int slotIdx);
    void ShowContextMenu(int screenX, int screenY, int slotIdx);
    const AppEntry* FindAppCopyInConfig(const AppConfig& cfg,
                                        const std::vector<AppEntry>& extras,
                                        const std::string& id) const;

    void DrawVolumeIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect, float alpha, bool lightTheme) const;

    HWND hwnd_ = nullptr;
    HWND peekHwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    RenderDevice* device_ = nullptr;
    IconCache* icons_ = nullptr;
    Callbacks callbacks_;

    CompositionSurface surface_;
    ComPtr<ID2D1Bitmap1> wallpaperFullCache_;
    ComPtr<ID2D1Bitmap1> blurredBackdrop_;
    ComPtr<ID2D1BitmapBrush> noiseBrush_;
    ComPtr<IDWriteTextFormat> fmtTip_;
    ComPtr<IDWriteTextFormat> fmtClockTime_;
    ComPtr<IDWriteTextFormat> fmtClockDate_;
    ComPtr<IDWriteTextFormat> fmtBadge_;
    GlassPalette cachedDockPalette_{};
    GlassPalette cachedTipPalette_{};
    bool paletteDirty_ = true;
    bool wallpaperDirty_ = true;
    bool backdropDirty_ = true;

    uint64_t lastConfigRevision_ = 0;
    std::vector<std::string> lastPinnedIds_;
    std::vector<std::string> dynamicRightIds_;
    std::unordered_set<std::string> runningIds_;
    std::string activeAppId_;
    std::vector<AppEntry> runtimeExtraApps_;
    bool needsPostPaintTrim_ = true;
    bool immersiveEnabled_ = false;
    bool showTaskbarWidgets_ = true;
    bool desktopOnlyApps_ = true;
    bool foldRunningIntoStack_ = true;
    bool autoStartEnabled_ = false;
    std::vector<AppEntry> suggestPreview4_;
    std::vector<AppEntry> runningPreview4_;
    size_t runningTotalCount_ = 0;
    std::vector<SlotItem> slots_;

    // 系统状态缓存（音量、时钟、日期）
    float audioLevel_ = 0.5f;
    bool audioMuted_ = false;
    std::wstring timeTextW_;
    std::wstring dateTextW_;
    std::wstring clockTooltipW_;

    // 布局参数（DIP，支持 macOS 超宽自适应比例缩放）
    float dpi_ = 96.0f;
    float layoutScale_ = 1.0f;
    float iconSizeDip_ = 60.0f;
    float iconGapDip_ = 13.0f;
    float iconRadiusDip_ = 15.0f;
    float capsulePadXDip_ = 20.0f;
    float capsuleHeightDip_ = 86.0f;
    float capsuleRadiusDip_ = 43.0f;
    float sidePadDip_ = 128.0f;
    float magnifyRadiusDip_ = 172.0f;
    float sepSlotWDip_ = 18.0f;
    float volSlotWDip_ = 40.0f;
    float clockSlotWDip_ = 82.0f;
    float deskSlotWDip_ = 16.0f;
    float winWidthDip_ = 400.0f;
    float winHeightDip_ = 244.0f;
    D2D1_RECT_F capsuleRect_{};
    RECT monitorRectPx_{};
    RECT workRectPx_{};
    RECT stableCapsuleScreenRectPx_{};
    bool hasBuiltOnce_ = false;
    std::vector<DepartingGhost> departingGhosts_;

    // 交互与连续物理动效状态
    int hoveredIdx_ = -1;
    int pressedIdx_ = -1;
    bool mouseInAppMagnifyZone_ = false;
    float mouseDipX_ = 0.0f;
    bool trackingMouse_ = false;
    bool animTimerActive_ = false;
    ULONGLONG lastTickMs_ = 0;

    // 拖拽重排 / 拖出移出 / 动态应用拖入固定状态
    bool dragCandidate_ = false;
    bool dragging_ = false;
    bool dragDetaching_ = false;
    bool dragDynamic_ = false;
    bool dragPinning_ = false;
    int dragPinnedIdx_ = -1;
    int dragDynamicIdx_ = -1;
    std::string dragDynamicAppId_;
    float dragStartX_ = 0.0f;
    float dragStartY_ = 0.0f;
    float dragCurrentX_ = 0.0f;
    float dragCurrentY_ = 0.0f;
    std::vector<std::string> dragOrderIds_;
    std::vector<AppEntry> dragAppPool_;
    float poofPhase_ = 0.0f;
    float poofX_ = 0.0f;
    float poofY_ = 0.0f;

    // 遮挡、滑入滑出与底边呼出状态
    WindowOcclusionState occlusionState_ = WindowOcclusionState::None;
    bool peeking_ = false;
    bool yieldToOverlay_ = false;
    bool contextMenuOpen_ = false;
    float visibilityAlpha_ = 1.0f;
    float targetVisibilityAlpha_ = 1.0f;
    float slideProgress_ = 0.0f;       // 0.0=展开停靠，1.0=向下滑出底边
    float targetSlideProgress_ = 0.0f;
    float glassSpecularX_ = 0.0f;
    float glassSpecularStrength_ = 0.0f;
    bool startupActive_ = false;
    float startupAnim_ = 1.0f;
    bool libraryOpenState_ = false;
    bool runningOpenState_ = false;
    float libraryOpenBlend_ = 0.0f;
    float runningOpenBlend_ = 0.0f;
    std::wstring updateMenuSuffixW_;
    std::wstring toastTextW_;
    bool toastVisible_ = false;
    float toastAnim_ = 0.0f;
};

} // namespace gd
