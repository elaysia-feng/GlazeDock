#pragma once

#include "app_model.hpp"
#include "control_center_window.hpp"
#include "dock_window.hpp"
#include "icon_cache.hpp"
#include "library_window.hpp"
#include "render_device.hpp"
#include "update_checker.hpp"
#include "update_window.hpp"

#include <windows.h>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gd {

// 全局应用控制器：管理单实例、热键、WinEventHook 全屏/运行监测、配置持久化与图形设备恢复
class AppController {
public:
    AppController() = default;
    ~AppController();

    int Run(HINSTANCE hInst);

private:
    static LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD idEventThread, DWORD dwmsEventTime);

    LRESULT HandleHostMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void ScheduleStateRefresh();
    void RefreshDynamicState();
    void RefreshDockData();
    void RescanAndSync();
    void RecoverGraphicsDevice();

    void OnLaunchApp(const std::string& appId);
    void OnLaunchOrToggleApp(const std::string& appId);
    void OnLaunchNewInstance(const std::string& appId);
    std::vector<AppWindowInfo> OnGetAppWindows(const std::string& appId) const;
    void OnActivateWindow(HWND hwnd);
    void OnMinimizeOrRestoreApp(const std::string& appId);
    void OnCloseApp(const std::string& appId);
    void OnTogglePin(const std::string& appId, bool pin);
    void OnPinnedOrderChanged(const std::vector<std::string>& newOrder);
    void OnMoveCategory(const std::string& appId, const std::string& newCat);
    void OnSetHidden(const std::string& appId, bool hidden);
    void OnOpenFileLocation(const std::string& appId);
    void OnOpenConfigDir();
    void OnToggleImmersive();
    void OnToggleTaskbarWidgets();
    void OnToggleDesktopOnlyApps();
    void OnToggleFoldRunningIntoStack();
    void OnToggleAutoStart();
    void OnCheckUpdates();
    void StartUpdateCheck(bool manual);
    void StartUpdateDownload();
    void OnRestartAndApplyUpdate();
    void SyncUpdateStatusText();
    void OnOpenTaskbarSettings();
    void OnResetDefaultPins();
    void ApplyImmersiveDesktop(bool enable);
    void RestoreImmersiveDesktop();
    void InitTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();

    AppEntry* FindAppMutable(const std::string& appId);
    const AppEntry* FindAppOrRuntime(const std::string& appId) const;

    static AppController* instance_;

    HINSTANCE hInst_ = nullptr;
    HANDLE singleInstanceMutex_ = nullptr;
    HWND hostHwnd_ = nullptr;
    HICON trayIcon_ = nullptr;
    bool trayAdded_ = false;
    UINT msgTaskbarCreated_ = 0;
    HWINEVENTHOOK fgEventHook_ = nullptr;
    HWINEVENTHOOK minStartHook_ = nullptr;
    HWINEVENTHOOK minEndHook_ = nullptr;
    HWINEVENTHOOK locChangeHook_ = nullptr;
    HWINEVENTHOOK destroyHook_ = nullptr;
    HWINEVENTHOOK showHook_ = nullptr;

    HWND lastTrackedFg_ = nullptr;
    RECT lastTrackedFgRect_{};
    bool lastTrackedFgZoomed_ = false;

    bool hasSavedDesktopState_ = false;
    bool immersiveApplied_ = false;
    UINT origTaskbarState_ = 0;
    bool origDesktopIconsVisible_ = true;

    AppConfig config_;
    uint64_t configRevision_ = 1;
    std::vector<AppEntry> runtimeExtraApps_;
    std::unordered_map<std::string, AppEntry> runtimeMetaCache_;
    RenderDevice renderDevice_;
    IconCache iconCache_;
    DockWindow dockWindow_;
    LibraryWindow libraryWindow_;
    ControlCenterWindow controlCenterWindow_;
    UpdateWindow updateWindow_;

    std::thread updateWorker_;
    std::mutex updateMutex_;
    bool updateChecking_ = false;
    bool updateDownloading_ = false;
    bool updateManualReq_ = false;
    std::optional<UpdateCheckResult> latestReleaseInfo_;
    std::optional<UpdateCheckResult> pendingCheckResult_;
    std::optional<UpdateDownloadResult> pendingDownloadResult_;
    uint64_t pendingDlBytes_ = 0;
    uint64_t pendingDlTotal_ = 0;
    std::filesystem::path downloadedUpdateExe_;

    bool recovering_ = false;
    bool refreshTimerPending_ = false;
};

// 向已运行的 GlazeDock 实例发送优雅退出请求，并在 waitMs 内等待旧实例退出完成
bool RequestExistingInstanceQuit(DWORD waitMs = 2000);

} // namespace gd
