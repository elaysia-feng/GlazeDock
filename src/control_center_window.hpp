#pragma once

#include "com_ptr.hpp"
#include "render_device.hpp"
#include "system_status.hpp"

#include <windows.h>
#include <functional>

namespace gd {

// 底部 Dock 右侧弹出的原生液态玻璃控制中心（Wi-Fi / 蓝牙 / 快捷开关 / 亮度与音量实时滑块 / 电量与设置）
class ControlCenterWindow {
public:
    struct Callbacks {
        std::function<void()> onVolumeChanged;
        std::function<void()> onDeviceLost;
    };

    ControlCenterWindow() = default;
    ~ControlCenterWindow();

    bool Create(HINSTANCE hInst, RenderDevice& device, Callbacks callbacks);
    void Destroy();

    void ShowAtAnchor(const RECT& anchorScreenRectPx, bool showWindow = true);
    void ToggleAtAnchor(const RECT& anchorScreenRectPx);
    void Hide();
    void YieldBelowWindow(HWND overlayHwnd);
    bool IsVisible() const { return visible_; }
    bool RecreateSurface();
    bool RenderFrameForTest();
    HWND Handle() const { return hwnd_; }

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
    void HandleMouseWheel(float xDip, float yDip, int delta);
    void UpdateSliderByX(int sliderType, float xDip, bool forceCommit);

    void DrawTileIcon(ID2D1DeviceContext* ctx, int idx, const D2D1_RECT_F& iconR,
                      const D2D1_COLOR_F& col) const;
    void DrawSunIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, const D2D1_COLOR_F& col) const;
    void DrawSpeakerIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, bool muted, float level01,
                         const D2D1_COLOR_F& col) const;
    void DrawBatteryIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, int pct, bool charging,
                         bool hasBattery, bool lightTheme, float alpha) const;
    void DrawGearIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, const D2D1_COLOR_F& col) const;

    HWND hwnd_ = nullptr;
    RenderDevice* device_ = nullptr;
    Callbacks callbacks_;
    CompositionSurface surface_;

    ComPtr<ID2D1Bitmap1> blurredBg_;
    ComPtr<ID2D1BitmapBrush> noiseBrush_;
    ComPtr<IDWriteTextFormat> fmtLabel_;
    ComPtr<IDWriteTextFormat> fmtValue_;
    ComPtr<IDWriteTextFormat> fmtPct_;

    ControlCenterState state_{};
    RECT monitorRectPx_{};
    RECT lastAnchorPx_{};
    float dpi_ = 96.0f;
    float winWidthDip_ = 368.0f;
    float winHeightDip_ = 376.0f;

    bool visible_ = false;
    bool hiding_ = false;
    float openAnim_ = 0.0f;
    float openVel_ = 0.0f;
    float anchorBiasX_ = 287.0f;
    bool animTimerActive_ = false;
    ULONGLONG lastTickMs_ = 0;
    ULONGLONG showTickMs_ = 0;

    // 交互区域（DIP）
    D2D1_RECT_F panelRect_{};
    D2D1_RECT_F tileRects_[6]{};
    D2D1_RECT_F tileLabelRects_[6]{};
    D2D1_RECT_F brightTrackRect_{};
    D2D1_RECT_F brightValRect_{};
    D2D1_RECT_F volMuteRect_{};
    D2D1_RECT_F volTrackRect_{};
    D2D1_RECT_F volMixerRect_{};
    D2D1_RECT_F batteryRect_{};
    D2D1_RECT_F settingsRect_{};

    int hoveredHit_ = -1; // 0..5=tile, 10=brightTrack, 11=volMute, 12=volTrack, 13=volMixer, 14=battery, 15=settings
    int pressedHit_ = -1;
    int draggingSlider_ = 0; // 0=none, 1=brightness, 2=volume
    ULONGLONG lastBrightApplyMs_ = 0;

    bool trackingMouse_ = false;
    float tileHoverAnim_[6]{};
    float tilePressAnim_[6]{};
    float ctrlHoverAnim_[6]{}; // 对应 hit 10..15
    float displayBright01_ = 0.7f;
    float displayVol01_ = 0.5f;
    D2D1_RECT_F clickRippleRect_{};
    float clickRipplePhase_ = 0.0f;
};

} // namespace gd
