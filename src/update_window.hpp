#pragma once

#include "com_ptr.hpp"
#include "render_device.hpp"

#include <windows.h>
#include <cstdint>
#include <functional>
#include <string>

namespace gd {

enum class UpdateUiStage {
    Checking,
    UpToDate,
    Available,
    Downloading,
    ReadyToInstall,
    Error
};

// 高级光学液态玻璃软件更新浮窗（支持检测中、新版更新说明滚动、SHA-256 校验下载进度条与一键重启安装）
class UpdateWindow {
public:
    struct Callbacks {
        std::function<void()> onCheckNow;
        std::function<void()> onStartDownload;
        std::function<void()> onRestartAndApply;
        std::function<void()> onDeviceLost;
    };

    UpdateWindow() = default;
    ~UpdateWindow();

    bool Create(HINSTANCE hInst, RenderDevice& device, Callbacks callbacks);
    void Destroy();

    void Show(bool activate = true);
    void Hide();
    void YieldBelowWindow(HWND overlayHwnd);
    bool IsVisible() const { return visible_; }
    bool RecreateSurface();
    bool RenderFrameForTest();
    HWND Handle() const { return hwnd_; }

    void SetCheckingState();
    void SetUpToDateState(const std::wstring& latestVer);
    void SetAvailableState(const std::wstring& latestVer, const std::wstring& notes);
    void SetDownloadingState(const std::wstring& latestVer, uint64_t downloadedBytes, uint64_t totalBytes);
    void SetReadyToInstallState(const std::wstring& latestVer, bool shaVerified);
    void SetErrorState(const std::wstring& detailMsg);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ComputeGeometry();
    void EnsureResources(ID2D1DeviceContext* ctx);
    void Render();
    void StartAnimTimer();
    void StopAnimTimer();
    void StepAnimations();

    void HandleLeftDown(float xDip, float yDip);
    void HandleMouseMove(float xDip, float yDip);
    void HandleLeftUp(float xDip, float yDip);
    void HandleMouseWheel(int delta);

    HWND hwnd_ = nullptr;
    RenderDevice* device_ = nullptr;
    Callbacks callbacks_;
    CompositionSurface surface_;

    ComPtr<ID2D1Bitmap1> blurredBg_;
    ComPtr<ID2D1BitmapBrush> noiseBrush_;
    ComPtr<IDWriteTextFormat> fmtTitle_;
    ComPtr<IDWriteTextFormat> fmtSubtitle_;
    ComPtr<IDWriteTextFormat> fmtNotes_;
    ComPtr<IDWriteTextFormat> fmtButton_;

    UpdateUiStage stage_ = UpdateUiStage::Checking;
    std::wstring latestVersion_;
    std::wstring notesText_;
    std::wstring detailMsg_;
    bool shaVerified_ = false;
    uint64_t dlBytes_ = 0;
    uint64_t dlTotal_ = 0;

    RECT monitorRectPx_{};
    float dpi_ = 96.0f;
    float winWidthDip_ = 432.0f;
    float winHeightDip_ = 320.0f;

    bool visible_ = false;
    bool hiding_ = false;
    float openAnim_ = 0.0f;
    float openVel_ = 0.0f;
    float shimmerPhase_ = 0.0f;
    float progressAnim_ = 0.0f;
    float notesScrollY_ = 0.0f;
    float targetNotesScrollY_ = 0.0f;
    float notesMaxScrollY_ = 0.0f;
    bool animTimerActive_ = false;
    ULONGLONG lastTickMs_ = 0;
    bool trackingMouse_ = false;

    D2D1_RECT_F panelRect_{};
    D2D1_RECT_F headerDragRect_{};
    D2D1_RECT_F closeBtnRect_{};
    D2D1_RECT_F notesBoxRect_{};
    D2D1_RECT_F primaryBtnRect_{};
    D2D1_RECT_F secondaryBtnRect_{};

    int hoveredBtn_ = -1;  // 0=close, 1=primary, 2=secondary
    int pressedBtn_ = -1;
    float btnHoverAnim_[3]{};
    bool hasPrimaryBtn_ = false;
    bool hasSecondaryBtn_ = false;
    std::wstring primaryBtnText_;
    std::wstring secondaryBtnText_;
};

} // namespace gd
