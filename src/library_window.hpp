#pragma once

#include "app_model.hpp"
#include "app_scanner.hpp"
#include "icon_cache.hpp"
#include "render_device.hpp"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace gd {

// 全屏「App 资源库」窗口：Vibrancy 毛玻璃背景、液态玻璃搜索框、3 大 4 小分类卡片、大文件夹浮层
class LibraryWindow {
public:
    struct Callbacks {
        std::function<void(const std::string& appId)> onLaunchApp;
        std::function<void(const std::string& appId)> onLaunchNewInstance;
        std::function<std::vector<AppWindowInfo>(const std::string& appId)> onGetAppWindows;
        std::function<void(HWND hwnd)> onActivateWindow;
        std::function<void(const std::string& appId)> onMinimizeOrRestoreApp;
        std::function<void(const std::string& appId)> onCloseApp;
        std::function<void(const std::string& appId, const std::string& newCategory)> onMoveCategory;
        std::function<void(const std::string& appId, bool hidden)> onSetHidden;
        std::function<void(const std::string& appId, bool pin)> onTogglePin;
        std::function<void(const std::string& appId)> onOpenFileLocation;
        std::function<void(bool libraryOpen, bool runningOpen)> onVisibilityChanged;
        std::function<void()> onDeviceLost;
    };

    LibraryWindow() = default;
    ~LibraryWindow();

    bool Create(HINSTANCE hInst, RenderDevice& device, IconCache& icons, Callbacks callbacks);
    void Destroy();

    void SetConfig(const AppConfig* config);
    void SetRunningApps(const std::vector<AppEntry>& runningApps, const std::string& activeAppId);
    void Show(const RECT* originScreenRectPx = nullptr, bool showWindow = true);
    void ShowRunningApps(const RECT& originScreenRectPx, bool showWindow = true);
    void Toggle(const RECT* originScreenRectPx = nullptr);
    void ToggleRunningApps(const RECT& originScreenRectPx);
    void Hide();
    void YieldBelowWindow(HWND overlayHwnd);
    bool IsVisible() const { return visible_; }
    bool IsRunningAppsMode() const { return visible_ && runningOnlyMode_; }

    bool RecreateSurface();
    void RequestRender();
    bool RenderFrameForTest();
    HWND Handle() const { return hwnd_; }

private:
    struct CategoryGroup {
        std::string name;
        std::vector<const AppEntry*> apps;
        D2D1_RECT_F cardRect{};
        D2D1_RECT_F labelRect{};
    };

    struct HitZone {
        enum class Kind { LargeApp, SubFolderGrid, FolderApp, SearchApp };
        Kind kind = Kind::LargeApp;
        D2D1_RECT_F rect{};
        const AppEntry* app = nullptr;
        int groupIndex = -1;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void RebuildGroups();
    void ComputeLayout();
    void EnsureCachedResources();
    void UpdateImePosition();
    void Render();

    void StartAnimTimer();
    void StopAnimTimer();
    void StepAnimations();

    void HandleLeftClick(float xDip, float yDip, bool shiftHeld);
    void HandleMiddleUp(float xDip, float yDip);
    void ShowAppWindowsPickerMenu(const AppEntry& app, const D2D1_RECT_F& iconRectDip);
    void HandleRightClick(int screenX, int screenY, float xDip, float yDip);
    void HandleMouseWheel(int delta);
    void HandleKeyDown(WPARAM vk);
    void HandleChar(wchar_t ch);
    void HandleImeComposition(LPARAM lParam);

    void DrawSearchBar(ID2D1DeviceContext* ctx, float alpha);
    void DrawCategoryGrid(ID2D1DeviceContext* ctx, float alpha);
    void DrawSearchResultsGrid(ID2D1DeviceContext* ctx, float alpha);
    void DrawExpandedFolderOverlay(ID2D1DeviceContext* ctx, float alpha);
    void DrawFolderModalOverlay(ID2D1DeviceContext* ctx,
                                float alpha,
                                const std::wstring& titleW,
                                const std::wstring& emptyHintW,
                                size_t totalCount,
                                bool drawRunningDots);
    void DrawSearchIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect, float alpha);
    void DrawScrollbar(ID2D1DeviceContext* ctx, float rightX, float topY, float viewH,
                       float scrollY, float maxScrollY, float alpha);

    HWND hwnd_ = nullptr;
    RenderDevice* device_ = nullptr;
    IconCache* icons_ = nullptr;
    Callbacks callbacks_;
    const AppConfig* config_ = nullptr;

    CompositionSurface surface_;
    ComPtr<ID2D1Bitmap1> blurredBg_;
    ComPtr<ID2D1BitmapBrush> noiseBrush_;
    ComPtr<IDWriteTextFormat> fmtSearch_;
    ComPtr<IDWriteTextFormat> fmtCount_;
    ComPtr<IDWriteTextFormat> fmtCardTitle_;
    ComPtr<IDWriteTextFormat> fmtAppName_;
    ComPtr<IDWriteTextFormat> fmtFolderHead_;
    ComPtr<IDWriteTextFormat> fmtBadge_;
    ComPtr<IDWriteTextFormat> fmtHint_;
    ComPtr<IDWriteTextFormat> fmtTip_;

    bool visible_ = false;
    bool hiding_ = false;
    float dpi_ = 96.0f;
    float winWidthDip_ = 1280.0f;
    float winHeightDip_ = 720.0f;
    RECT monitorRectPx_{};

    // 动画与滚动状态（真实阻尼弹簧物理积分）
    float fadeAlpha_ = 0.0f;
    float targetFadeAlpha_ = 0.0f;
    float openAnim_ = 0.0f;
    float openVel_ = 0.0f;
    float scrollY_ = 0.0f;
    float targetScrollY_ = 0.0f;
    float maxScrollY_ = 0.0f;
    D2D1_RECT_F libraryOriginRect_{};

    // 展开的分类文件夹浮层与「正在运行」叠层模式
    bool runningOnlyMode_ = false;
    std::vector<AppEntry> runningApps_;
    std::string activeAppId_;
    int expandedGroupIdx_ = -1;
    bool folderClosing_ = false;
    float folderAnim_ = 0.0f;
    float folderVel_ = 0.0f;
    float targetFolderAnim_ = 0.0f;
    float folderScrollY_ = 0.0f;
    float targetFolderScrollY_ = 0.0f;
    float folderMaxScrollY_ = 0.0f;
    D2D1_RECT_F folderOriginRect_{};
    float folderOriginCornerRad_ = 16.0f;
    D2D1_RECT_F folderPanelRect_{};
    D2D1_RECT_F folderCloseRect_{};

    // 搜索与 IME 输入状态
    std::wstring searchQueryW_;
    std::wstring imeCompW_;
    D2D1_RECT_F searchBoxRect_{};
    D2D1_RECT_F searchClearRect_{};
    bool searchFocused_ = true;

    // 渲染与点击命中区域
    std::vector<CategoryGroup> groups_;
    std::vector<const AppEntry*> searchResults_;
    std::vector<HitZone> hitZones_;
    int hoveredZoneIdx_ = -1;
    int pressedZoneIdx_ = -1;
    int selectedIdx_ = 0;
    int lastGridCols_ = 4;
    float hoverAnim_ = 0.0f;
    float pressAnim_ = 0.0f;
    D2D1_RECT_F clickRippleRect_{};
    float clickRipplePhase_ = 0.0f;

    // 点击应用启动的 macOS Launchpad 弹出收尾动效
    enum class PendingLaunchKind {
        ActivateOrToggle,
        NewInstance,
        ActivateHwnd
    };
    bool launchAnimating_ = false;
    bool launchDispatched_ = false;
    float launchAnimPhase_ = 0.0f;
    PendingLaunchKind pendingLaunchKind_ = PendingLaunchKind::ActivateOrToggle;
    std::string pendingLaunchAppId_;
    HWND pendingActivateHwnd_ = nullptr;
    D2D1_RECT_F launchAnimRect_{};

    bool animTimerActive_ = false;
    ULONGLONG lastTickMs_ = 0;
    ULONGLONG showTickMs_ = 0;
    bool lButtonDownInside_ = false;
    bool contextMenuOpen_ = false;
};

} // namespace gd
