#include "control_center_window.hpp"
#include "fullscreen_monitor.hpp"
#include "resource.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gd {

namespace {

constexpr wchar_t kCcClassName[] = L"GlazeDockControlCenterClass";
constexpr UINT_PTR kCcAnimTimerId = 3101;
constexpr float kPanelW = 368.0f;
constexpr float kPanelH = 376.0f;
constexpr float kPi = 3.14159265f;

float EaseOutBack(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = t - 1.0f;
    constexpr float c1 = 1.35f;
    constexpr float c3 = c1 + 1.0f;
    return std::clamp(1.0f + c3 * u * u * u + c1 * u * u, 0.0f, 1.05f);
}

bool StepSpringCc(float& pos, float& vel, float target, float stiffness, float damping, float dt) {
    if (std::abs(target - pos) <= 0.002f && std::abs(vel) <= 0.008f) {
        pos = target;
        vel = 0.0f;
        return false;
    }
    constexpr int kSub = 2;
    float sdt = dt / static_cast<float>(kSub);
    for (int s = 0; s < kSub; ++s) {
        float acc = stiffness * (target - pos) - damping * vel;
        vel += acc * sdt;
        pos += vel * sdt;
    }
    pos = std::clamp(pos, 0.0f, 1.08f);
    if (std::abs(target - pos) <= 0.002f && std::abs(vel) <= 0.008f) {
        pos = target;
        vel = 0.0f;
        return false;
    }
    return true;
}

bool PointIn(const D2D1_RECT_F& r, float x, float y, float pad = 0.0f) {
    return x >= r.left - pad && x <= r.right + pad &&
           y >= r.top - pad && y <= r.bottom + pad;
}

} // namespace

ControlCenterWindow::~ControlCenterWindow() {
    Destroy();
}

bool ControlCenterWindow::Create(HINSTANCE hInst, RenderDevice& device, Callbacks callbacks) {
    device_ = &device;
    callbacks_ = std::move(callbacks);

    HICON hAppIconSm = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ControlCenterWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIconSm = hAppIconSm;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kCcClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd_ = CreateWindowExW(
        exStyle,
        kCcClassName,
        L"GlazeDock 控制中心",
        WS_POPUP,
        0, 0, static_cast<int>(kPanelW), static_cast<int>(kPanelH),
        nullptr,
        nullptr,
        hInst,
        this);
    if (!hwnd_) return false;

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    ComputeGeometry();
    return true;
}

void ControlCenterWindow::Destroy() {
    StopAnimTimer();
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtLabel_.Reset();
    fmtValue_.Reset();
    fmtPct_.Reset();
    surface_.Shutdown();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void ControlCenterWindow::ComputeGeometry() {
    panelRect_ = D2D1::RectF(0.0f, 0.0f, kPanelW, kPanelH);
    winWidthDip_ = kPanelW;
    winHeightDip_ = kPanelH;

    // 2 行 x 3 列快捷开关玻璃磁贴
    constexpr float padX = 18.0f;
    constexpr float topY = 18.0f;
    constexpr float gapX = 10.0f;
    constexpr float tileW = (kPanelW - padX * 2.0f - gapX * 2.0f) / 3.0f;
    constexpr float tileH = 52.0f;
    constexpr float rowStep = 86.0f;
    for (int i = 0; i < 6; ++i) {
        int r = i / 3;
        int c = i % 3;
        float tx = padX + static_cast<float>(c) * (tileW + gapX);
        float ty = topY + static_cast<float>(r) * rowStep;
        tileRects_[i] = D2D1::RectF(tx, ty, tx + tileW, ty + tileH);
        tileLabelRects_[i] = D2D1::RectF(tx - 4.0f, ty + tileH + 4.0f, tx + tileW + 4.0f, ty + tileH + 26.0f);
    }

    // 中部双滑动条区域（亮度 + 音量）
    float brightY = 204.0f;
    brightTrackRect_ = D2D1::RectF(56.0f, brightY, kPanelW - 56.0f, brightY + 34.0f);
    brightValRect_ = D2D1::RectF(kPanelW - 50.0f, brightY, kPanelW - 14.0f, brightY + 34.0f);

    float volY = 252.0f;
    volMuteRect_ = D2D1::RectF(14.0f, volY, 50.0f, volY + 34.0f);
    volTrackRect_ = D2D1::RectF(56.0f, volY, kPanelW - 56.0f, volY + 34.0f);
    volMixerRect_ = D2D1::RectF(kPanelW - 50.0f, volY, kPanelW - 14.0f, volY + 34.0f);

    // 底部状态栏（电量百分比 + 设置）
    batteryRect_ = D2D1::RectF(16.0f, 316.0f, 134.0f, 358.0f);
    settingsRect_ = D2D1::RectF(kPanelW - 54.0f, 316.0f, kPanelW - 16.0f, 358.0f);
}

void ControlCenterWindow::EnsureResources(ID2D1DeviceContext* ctx) {
    if (!ctx || !device_ || !device_->DWriteFactory()) return;
    if (!noiseBrush_) {
        noiseBrush_ = CreateNoiseBrush(ctx, 0.022f);
    }
    IDWriteFactory* dw = device_->DWriteFactory();
    if (!fmtLabel_) {
        fmtLabel_ = CreateTextFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
    }
    if (!fmtValue_) {
        fmtValue_ = CreateTextFormat(dw, 12.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    if (!fmtPct_) {
        fmtPct_ = CreateTextFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

void ControlCenterWindow::ShowAtAnchor(const RECT& anchorScreenRectPx, bool showWindow) {
    if (!hwnd_ || !device_ || !device_->IsValid()) return;

    lastAnchorPx_ = anchorScreenRectPx;
    QueryControlCenterState(state_);

    POINT monPt{
        (anchorScreenRectPx.left + anchorScreenRectPx.right) / 2,
        (anchorScreenRectPx.top + anchorScreenRectPx.bottom) / 2
    };
    if (anchorScreenRectPx.right <= anchorScreenRectPx.left) {
        GetCursorPos(&monPt);
    }
    HMONITOR mon = MonitorFromPoint(monPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    monitorRectPx_ = mi.rcMonitor;

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    float scale = dpi_ / 96.0f;

    int winW = std::max(1, static_cast<int>(std::lround(kPanelW * scale)));
    int winH = std::max(1, static_cast<int>(std::lround(kPanelH * scale)));
    int gapPx = static_cast<int>(std::lround(14.0f * scale));
    int anchorCx = (anchorScreenRectPx.left + anchorScreenRectPx.right) / 2;
    if (anchorScreenRectPx.right <= anchorScreenRectPx.left) {
        anchorCx = mi.rcWork.right - winW / 2 - static_cast<int>(std::lround(24.0f * scale));
    }
    int anchorTop = (anchorScreenRectPx.bottom > anchorScreenRectPx.top)
        ? anchorScreenRectPx.top
        : mi.rcWork.bottom;

    int posX = std::clamp(anchorCx - winW / 2,
                          static_cast<int>(mi.rcWork.left + 12),
                          static_cast<int>(mi.rcWork.right - winW - 12));
    int posY = std::clamp(anchorTop - winH - gapPx,
                          static_cast<int>(mi.rcWork.top + 12),
                          static_cast<int>(mi.rcWork.bottom - winH - 12));

    SetWindowPos(hwnd_, nullptr, posX, posY, winW, winH,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    if (!surface_.D2DContext()) {
        if (!surface_.Initialize(*device_, hwnd_, static_cast<UINT>(winW), static_cast<UINT>(winH), dpi_)) {
            return;
        }
    } else {
        surface_.Resize(static_cast<UINT>(winW), static_cast<UINT>(winH), dpi_);
    }

    if (ID2D1DeviceContext* ctx = surface_.D2DContext()) {
        blurredBg_.Reset();
        RECT capRectPx{posX, posY, posX + winW, posY + winH};
        ComPtr<ID2D1Bitmap1> rawBg = CaptureScreenOrWallpaperBitmap(ctx, device_->WicFactory(), capRectPx);
        if (rawBg) {
            blurredBg_ = CreateBlurredBitmap(ctx, rawBg.Get(), 13.5f, 1.65f);
        }
    }

    ComputeGeometry();
    hoveredHit_ = -1;
    pressedHit_ = -1;
    draggingSlider_ = 0;
    trackingMouse_ = false;
    anchorBiasX_ = std::clamp(static_cast<float>(anchorCx - posX) / scale, 48.0f, kPanelW - 48.0f);
    for (int i = 0; i < 6; ++i) {
        tileHoverAnim_[i] = 0.0f;
        tilePressAnim_[i] = 0.0f;
        ctrlHoverAnim_[i] = 0.0f;
    }
    displayBright01_ = std::clamp(state_.brightness01, 0.0f, 1.0f);
    displayVol01_ = state_.muted ? 0.0f : std::clamp(state_.volume01, 0.0f, 1.0f);
    clickRipplePhase_ = 0.0f;
    visible_ = true;
    hiding_ = false;
    showTickMs_ = GetTickCount64();

    if (showWindow) {
        openAnim_ = 0.04f;
        openVel_ = 2.8f;
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        StartAnimTimer();
    } else {
        openAnim_ = 1.0f;
        openVel_ = 0.0f;
    }
}

void ControlCenterWindow::ToggleAtAnchor(const RECT& anchorScreenRectPx) {
    if (visible_ && !hiding_) {
        Hide();
    } else {
        ShowAtAnchor(anchorScreenRectPx, true);
    }
}

void ControlCenterWindow::Hide() {
    if ((!visible_ && !hiding_) || hiding_) return;
    hiding_ = true;
    draggingSlider_ = 0;
    StartAnimTimer();
}

void ControlCenterWindow::YieldBelowWindow(HWND overlayHwnd) {
    if (!hwnd_ || !visible_) return;
    if (overlayHwnd != nullptr && IsWindow(overlayHwnd)) {
        SetWindowPos(hwnd_, overlayHwnd, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

bool ControlCenterWindow::RecreateSurface() {
    if (!hwnd_ || !device_) return false;
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtLabel_.Reset();
    fmtValue_.Reset();
    fmtPct_.Reset();
    surface_.Shutdown();
    if (visible_) {
        ShowAtAnchor(lastAnchorPx_, true);
    }
    return true;
}

bool ControlCenterWindow::RenderFrameForTest() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return false;
    Render();
    return true;
}

void ControlCenterWindow::StartAnimTimer() {
    if (!hwnd_ || animTimerActive_) return;
    lastTickMs_ = GetTickCount64();
    SetTimer(hwnd_, kCcAnimTimerId, 15, nullptr);
    animTimerActive_ = true;
}

void ControlCenterWindow::StopAnimTimer() {
    if (hwnd_ && animTimerActive_) {
        KillTimer(hwnd_, kCcAnimTimerId);
    }
    animTimerActive_ = false;
}

void ControlCenterWindow::StepAnimations() {
    ULONGLONG now = GetTickCount64();
    float dt = std::clamp(static_cast<float>(now - lastTickMs_) / 1000.0f, 0.001f, 0.05f);
    lastTickMs_ = now;

    bool moving = false;
    if (!hiding_) {
        if (StepSpringCc(openAnim_, openVel_, 1.0f, 380.0f, 31.0f, dt)) {
            moving = true;
        }
    } else {
        if (StepSpringCc(openAnim_, openVel_, 0.0f, 460.0f, 39.0f, dt)) {
            moving = true;
        }
    }

    if (hiding_ && openAnim_ <= 0.005f) {
        StopAnimTimer();
        visible_ = false;
        hiding_ = false;
        ShowWindow(hwnd_, SW_HIDE);
        noiseBrush_.Reset();
        blurredBg_.Reset();
        surface_.Shutdown();
        if (device_) device_->TrimMemory();
        return;
    }

    float kHover = 1.0f - std::exp(-22.0f * dt);
    float kPress = 1.0f - std::exp(-28.0f * dt);
    float kSlider = 1.0f - std::exp(-20.0f * dt);

    for (int i = 0; i < 6; ++i) {
        float thTarget = (!hiding_ && hoveredHit_ == i) ? 1.0f : 0.0f;
        if (std::abs(thTarget - tileHoverAnim_[i]) > 0.003f) {
            tileHoverAnim_[i] += (thTarget - tileHoverAnim_[i]) * kHover;
            moving = true;
        } else {
            tileHoverAnim_[i] = thTarget;
        }

        float tpTarget = (!hiding_ && pressedHit_ == i) ? 1.0f : 0.0f;
        if (std::abs(tpTarget - tilePressAnim_[i]) > 0.003f) {
            tilePressAnim_[i] += (tpTarget - tilePressAnim_[i]) * kPress;
            moving = true;
        } else {
            tilePressAnim_[i] = tpTarget;
        }

        float chTarget = (!hiding_ && hoveredHit_ == (10 + i)) ? 1.0f : 0.0f;
        if (std::abs(chTarget - ctrlHoverAnim_[i]) > 0.003f) {
            ctrlHoverAnim_[i] += (chTarget - ctrlHoverAnim_[i]) * kHover;
            moving = true;
        } else {
            ctrlHoverAnim_[i] = chTarget;
        }
    }

    float targetBright = std::clamp(state_.brightness01, 0.0f, 1.0f);
    if (draggingSlider_ == 1) {
        displayBright01_ = targetBright;
    } else if (std::abs(targetBright - displayBright01_) > 0.002f) {
        displayBright01_ += (targetBright - displayBright01_) * kSlider;
        moving = true;
    } else {
        displayBright01_ = targetBright;
    }

    float targetVol = state_.muted ? 0.0f : std::clamp(state_.volume01, 0.0f, 1.0f);
    if (draggingSlider_ == 2) {
        displayVol01_ = targetVol;
    } else if (std::abs(targetVol - displayVol01_) > 0.002f) {
        displayVol01_ += (targetVol - displayVol01_) * kSlider;
        moving = true;
    } else {
        displayVol01_ = targetVol;
    }

    if (clickRipplePhase_ > 0.0f) {
        clickRipplePhase_ += dt / 0.34f;
        if (clickRipplePhase_ >= 1.0f) {
            clickRipplePhase_ = 0.0f;
        } else {
            moving = true;
        }
    }

    Render();

    if (!moving) {
        StopAnimTimer();
    }
}

void ControlCenterWindow::DrawTileIcon(ID2D1DeviceContext* ctx, int idx, const D2D1_RECT_F& iconR,
                                       const D2D1_COLOR_F& col) const {
    ComPtr<ID2D1SolidColorBrush> br;
    ctx->CreateSolidColorBrush(col, br.GetAddressOf());
    if (!br) return;

    float cx = (iconR.left + iconR.right) * 0.5f;
    float cy = (iconR.top + iconR.bottom) * 0.5f;

    if (idx == 0) {
        // Wi-Fi 扇形弧线与圆点
        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 5.5f), 1.8f, 1.8f), br.Get());
        for (int a = 0; a < 3; ++a) {
            float rad = 4.6f + static_cast<float>(a) * 3.6f;
            ComPtr<ID2D1PathGeometry> arc;
            if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(arc.GetAddressOf())) && arc) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(arc->Open(sink.GetAddressOf())) && sink) {
                    float aRad = 0.78f;
                    float sx = cx + std::sin(-aRad) * rad;
                    float sy = (cy + 5.5f) - std::cos(-aRad) * rad;
                    float ex = cx + std::sin(aRad) * rad;
                    float ey = (cy + 5.5f) - std::cos(aRad) * rad;
                    sink->BeginFigure(D2D1::Point2F(sx, sy), D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(ex, ey), D2D1::SizeF(rad, rad),
                        0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    ctx->DrawGeometry(arc.Get(), br.Get(), 1.6f);
                }
            }
        }
    } else if (idx == 1) {
        // 蓝牙矢量符文
        ctx->DrawLine(D2D1::Point2F(cx, cy - 8.0f), D2D1::Point2F(cx, cy + 8.0f), br.Get(), 1.6f);
        ctx->DrawLine(D2D1::Point2F(cx, cy - 8.0f), D2D1::Point2F(cx + 4.5f, cy - 3.8f), br.Get(), 1.6f);
        ctx->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 3.8f), D2D1::Point2F(cx - 4.5f, cy + 3.8f), br.Get(), 1.6f);
        ctx->DrawLine(D2D1::Point2F(cx, cy + 8.0f), D2D1::Point2F(cx + 4.5f, cy + 3.8f), br.Get(), 1.6f);
        ctx->DrawLine(D2D1::Point2F(cx + 4.5f, cy + 3.8f), D2D1::Point2F(cx - 4.5f, cy - 3.8f), br.Get(), 1.6f);
    } else if (idx == 2) {
        // 快捷控制滑块双杠符号
        for (int row = 0; row < 2; ++row) {
            float y = cy + (row == 0 ? -3.5f : 3.5f);
            float knobX = cx + (row == 0 ? 3.2f : -3.2f);
            ctx->DrawLine(D2D1::Point2F(cx - 7.5f, y), D2D1::Point2F(cx + 7.5f, y), br.Get(), 1.5f);
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, y), 2.3f, 2.3f), br.Get());
        }
    } else if (idx == 3) {
        // 飞行模式小飞机轮廓
        ctx->DrawLine(D2D1::Point2F(cx, cy - 7.5f), D2D1::Point2F(cx, cy + 7.5f), br.Get(), 2.0f);
        ctx->DrawLine(D2D1::Point2F(cx - 7.5f, cy + 0.5f), D2D1::Point2F(cx, cy - 2.8f), br.Get(), 1.8f);
        ctx->DrawLine(D2D1::Point2F(cx + 7.5f, cy + 0.5f), D2D1::Point2F(cx, cy - 2.8f), br.Get(), 1.8f);
        ctx->DrawLine(D2D1::Point2F(cx - 3.4f, cy + 6.2f), D2D1::Point2F(cx + 3.4f, cy + 6.2f), br.Get(), 1.5f);
    } else if (idx == 4) {
        // 夜间护眼：柔和暖月
        ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.5f, 6.5f), br.Get(), 1.6f);
        ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.2f, cy - 1.2f), 2.5f, 2.5f), br.Get());
    } else {
        // 节能模式：电池轮廓+小叶片斜线
        D2D1_ROUNDED_RECT bat = D2D1::RoundedRect(
            D2D1::RectF(cx - 7.5f, cy - 4.5f, cx + 6.5f, cy + 4.5f), 2.0f, 2.0f);
        ctx->DrawRoundedRectangle(bat, br.Get(), 1.5f);
        ctx->FillRectangle(D2D1::RectF(cx + 6.8f, cy - 2.0f, cx + 8.6f, cy + 2.0f), br.Get());
        ctx->DrawLine(D2D1::Point2F(cx - 3.5f, cy + 1.8f), D2D1::Point2F(cx + 2.5f, cy - 2.0f), br.Get(), 1.6f);
    }
}

void ControlCenterWindow::DrawSunIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, const D2D1_COLOR_F& col) const {
    ComPtr<ID2D1SolidColorBrush> br;
    ctx->CreateSolidColorBrush(col, br.GetAddressOf());
    if (!br) return;
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.0f, 4.0f), br.Get(), 1.6f);
    for (int i = 0; i < 8; ++i) {
        float ang = static_cast<float>(i) * (kPi * 0.25f);
        float c = std::cos(ang), s = std::sin(ang);
        ctx->DrawLine(D2D1::Point2F(cx + c * 6.2f, cy + s * 6.2f),
                      D2D1::Point2F(cx + c * 8.2f, cy + s * 8.2f), br.Get(), 1.4f);
    }
}

void ControlCenterWindow::DrawSpeakerIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r,
                                          bool muted, float level01, const D2D1_COLOR_F& col) const {
    ComPtr<ID2D1SolidColorBrush> br;
    ctx->CreateSolidColorBrush(col, br.GetAddressOf());
    if (!br) return;
    float cx = (r.left + r.right) * 0.5f - 2.0f;
    float cy = (r.top + r.bottom) * 0.5f;

    ctx->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(cx - 7.0f, cy - 2.8f, cx - 3.2f, cy + 2.8f), 1.0f, 1.0f), br.Get());
    ComPtr<ID2D1PathGeometry> cone;
    if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(cone.GetAddressOf())) && cone) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(cone->Open(sink.GetAddressOf())) && sink) {
            sink->BeginFigure(D2D1::Point2F(cx - 4.0f, cy - 2.8f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + 0.8f, cy - 6.0f));
            sink->AddLine(D2D1::Point2F(cx + 0.8f, cy + 6.0f));
            sink->AddLine(D2D1::Point2F(cx - 4.0f, cy + 2.8f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(cone.Get(), br.Get());
        }
    }

    if (muted || level01 <= 0.01f) {
        ComPtr<ID2D1SolidColorBrush> mBr;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.34f, 0.34f, col.a), mBr.GetAddressOf());
        if (mBr) {
            ctx->DrawLine(D2D1::Point2F(cx + 3.0f, cy - 3.2f), D2D1::Point2F(cx + 8.5f, cy + 3.2f), mBr.Get(), 1.6f);
            ctx->DrawLine(D2D1::Point2F(cx + 8.5f, cy - 3.2f), D2D1::Point2F(cx + 3.0f, cy + 3.2f), mBr.Get(), 1.6f);
        }
    } else {
        int waves = (level01 > 0.65f) ? 2 : 1;
        for (int w = 1; w <= waves; ++w) {
            float rad = 2.6f + static_cast<float>(w) * 2.8f;
            ComPtr<ID2D1PathGeometry> arc;
            if (SUCCEEDED(device_->D2DFactory()->CreatePathGeometry(arc.GetAddressOf())) && arc) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(arc->Open(sink.GetAddressOf())) && sink) {
                    float aRad = 0.72f;
                    sink->BeginFigure(D2D1::Point2F(cx + 1.5f + std::cos(-aRad) * rad, cy + std::sin(-aRad) * rad),
                                      D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(cx + 1.5f + std::cos(aRad) * rad, cy + std::sin(aRad) * rad),
                        D2D1::SizeF(rad, rad), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    ctx->DrawGeometry(arc.Get(), br.Get(), 1.4f);
                }
            }
        }
    }
}

void ControlCenterWindow::DrawBatteryIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r,
                                          int pct, bool charging, bool hasBattery,
                                          bool lightTheme, float alpha) const {
    float cx = r.left + 16.0f;
    float cy = (r.top + r.bottom) * 0.5f;
    D2D1_COLOR_F rimCol = lightTheme
        ? D2D1::ColorF(0.14f, 0.18f, 0.25f, 0.85f * alpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha);

    ComPtr<ID2D1SolidColorBrush> rimBr, fillBr;
    ctx->CreateSolidColorBrush(rimCol, rimBr.GetAddressOf());
    if (!rimBr) return;

    D2D1_RECT_F body{cx - 11.0f, cy - 6.0f, cx + 9.0f, cy + 6.0f};
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(body, 2.4f, 2.4f), rimBr.Get(), 1.4f);
    ctx->FillRectangle(D2D1::RectF(body.right + 0.5f, cy - 2.6f, body.right + 2.8f, cy + 2.6f), rimBr.Get());

    float ratio = hasBattery ? std::clamp(static_cast<float>(pct) / 100.0f, 0.05f, 1.0f) : 1.0f;
    D2D1_COLOR_F fillCol = (hasBattery && pct <= 20)
        ? D2D1::ColorF(0.95f, 0.34f, 0.30f, 0.94f * alpha)
        : D2D1::ColorF(0.24f, 0.78f, 0.42f, 0.94f * alpha);
    ctx->CreateSolidColorBrush(fillCol, fillBr.GetAddressOf());
    if (fillBr) {
        float maxW = (body.right - body.left) - 4.0f;
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(body.left + 2.0f, body.top + 2.0f,
                                          body.left + 2.0f + maxW * ratio, body.bottom - 2.0f),
                              1.2f, 1.2f),
            fillBr.Get());
    }
    if (charging) {
        ComPtr<ID2D1SolidColorBrush> boltBr;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha), boltBr.GetAddressOf());
        if (boltBr) {
            ctx->DrawLine(D2D1::Point2F(cx + 0.5f, cy - 4.0f), D2D1::Point2F(cx - 2.0f, cy + 0.2f), boltBr.Get(), 1.4f);
            ctx->DrawLine(D2D1::Point2F(cx - 2.0f, cy + 0.2f), D2D1::Point2F(cx + 1.5f, cy + 0.2f), boltBr.Get(), 1.4f);
            ctx->DrawLine(D2D1::Point2F(cx + 1.5f, cy + 0.2f), D2D1::Point2F(cx - 1.0f, cy + 4.0f), boltBr.Get(), 1.4f);
        }
    }
}

void ControlCenterWindow::DrawGearIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& r, const D2D1_COLOR_F& col) const {
    ComPtr<ID2D1SolidColorBrush> br;
    ctx->CreateSolidColorBrush(col, br.GetAddressOf());
    if (!br) return;
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.8f, 4.8f), br.Get(), 1.8f);
    ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.1f, 2.1f), br.Get(), 1.3f);
    for (int i = 0; i < 8; ++i) {
        float ang = static_cast<float>(i) * (kPi * 0.25f);
        float c = std::cos(ang), s = std::sin(ang);
        ctx->DrawLine(D2D1::Point2F(cx + c * 5.6f, cy + s * 5.6f),
                      D2D1::Point2F(cx + c * 7.8f, cy + s * 7.8f), br.Get(), 1.8f);
    }
}

void ControlCenterWindow::Render() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return;

    ID2D1DeviceContext* ctx = surface_.BeginDraw();
    if (!ctx) {
        if (callbacks_.onDeviceLost) callbacks_.onDeviceLost();
        return;
    }

    EnsureResources(ctx);

    float tLin = std::clamp(openAnim_, 0.0f, 1.06f);
    float ease = tLin;
    float alpha = std::clamp(tLin * 1.45f, 0.0f, 1.0f);

    if (std::abs(tLin - 1.0f) > 0.002f) {
        float sc = 0.90f + 0.10f * ease;
        float offY = (1.0f - ease) * 20.0f;
        ctx->SetTransform(
            D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(anchorBiasX_, kPanelH)) *
            D2D1::Matrix3x2F::Translation(0.0f, offY));
    }

    GlassPalette pal = GetGlassPalette(1);
    bool lightTheme = pal.lightTheme;
    float sweepX = -1.0f;
    float sweepStr = 0.0f;
    if (!hiding_ && tLin > 0.12f && tLin < 0.96f) {
        float u = (tLin - 0.12f) / 0.84f;
        sweepX = kPanelW * u;
        sweepStr = std::sin(u * kPi) * 0.65f;
    }
    DrawLiquidGlassPanel(
        device_->D2DFactory(), ctx, panelRect_, 26.0f, pal, alpha,
        blurredBg_.Get(), nullptr, noiseBrush_.Get(), 4, sweepX, sweepStr);

    D2D1_COLOR_F textMain = lightTheme
        ? D2D1::ColorF(0.08f, 0.11f, 0.16f, 0.94f * alpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * alpha);
    D2D1_COLOR_F textSub = lightTheme
        ? D2D1::ColorF(0.14f, 0.18f, 0.25f, 0.78f * alpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f * alpha);
    float shA = lightTheme ? 0.0f : 0.32f;

    // 1. 6 枚快捷开关磁贴
    for (int i = 0; i < 6; ++i) {
        bool active = false;
        bool hasSubChevron = (i <= 2);
        std::wstring labelW;
        if (i == 0) {
            active = state_.wifiConnected;
            labelW = state_.wifiConnected
                ? (!state_.wifiSsid.empty() ? state_.wifiSsid : L"Wi-Fi 已连接")
                : L"Wi-Fi";
        } else if (i == 1) {
            active = state_.bluetoothEnabled;
            if (state_.bluetoothConnected && !state_.bluetoothDevice.empty()) {
                labelW = state_.bluetoothDevice;
            } else {
                labelW = state_.bluetoothEnabled ? L"蓝牙已开启" : L"蓝牙";
            }
        } else if (i == 2) {
            labelW = L"快捷面板";
        } else if (i == 3) {
            labelW = L"飞行模式";
        } else if (i == 4) {
            labelW = L"夜间护眼";
        } else {
            active = state_.batterySaver;
            labelW = L"节能模式";
        }

        float tDelay = static_cast<float>(i) * 0.045f;
        float tProg = hiding_ ? 1.0f : std::clamp((tLin - tDelay) / std::max(0.25f, 1.0f - tDelay), 0.0f, 1.0f);
        float tEase = EaseOutBack(tProg);
        float tileAlpha = alpha * std::clamp(tProg * 1.8f, 0.0f, 1.0f);
        float tileOffY = (1.0f - tEase) * 9.0f;

        D2D1_RECT_F tr = tileRects_[i];
        float hovAmt = std::clamp(tileHoverAnim_[i], 0.0f, 1.0f);
        float prsAmt = std::clamp(tilePressAnim_[i], 0.0f, 1.0f);
        float shrink = 1.8f * prsAmt - 0.6f * hovAmt;
        tr.left += shrink;
        tr.top += shrink + tileOffY;
        tr.right -= shrink;
        tr.bottom -= shrink - tileOffY;

        D2D1_COLOR_F bgCol;
        if (active) {
            bgCol = D2D1::ColorF(0.10f + 0.07f * hovAmt, 0.45f + 0.08f * hovAmt, 0.94f + 0.04f * hovAmt,
                                 (0.86f + 0.07f * hovAmt) * tileAlpha);
        } else {
            bgCol = lightTheme
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.66f + 0.16f * hovAmt) * tileAlpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.14f + 0.10f * hovAmt) * tileAlpha);
        }

        ComPtr<ID2D1SolidColorBrush> tileBg, tileRim;
        ctx->CreateSolidColorBrush(bgCol, tileBg.GetAddressOf());
        if (tileBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(tr, 12.0f, 12.0f), tileBg.Get());

        ctx->CreateSolidColorBrush(
            D2D1::ColorF(1.0f, 1.0f, 1.0f, (active ? 0.34f : (lightTheme ? 0.52f : 0.22f + 0.14f * hovAmt)) * tileAlpha),
            tileRim.GetAddressOf());
        if (tileRim) ctx->DrawRoundedRectangle(D2D1::RoundedRect(tr, 12.0f, 12.0f), tileRim.Get(), 0.85f);

        D2D1_COLOR_F iconCol = active
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * tileAlpha)
            : D2D1::ColorF(textMain.r, textMain.g, textMain.b, textMain.a * (tileAlpha / std::max(0.01f, alpha)));

        if (hasSubChevron) {
            float midSplit = tr.left + (tr.right - tr.left) * 0.58f;
            ComPtr<ID2D1SolidColorBrush> splitBr;
            ctx->CreateSolidColorBrush(
                D2D1::ColorF(iconCol.r, iconCol.g, iconCol.b, 0.22f * tileAlpha), splitBr.GetAddressOf());
            if (splitBr) {
                ctx->DrawLine(D2D1::Point2F(midSplit, tr.top + 10.0f),
                              D2D1::Point2F(midSplit, tr.bottom - 10.0f), splitBr.Get(), 0.8f);
            }
            DrawTileIcon(ctx, i, D2D1::RectF(tr.left + 12.0f, tr.top + 10.0f, midSplit - 6.0f, tr.bottom - 10.0f), iconCol);
            // 右侧小箭头 '>'
            float acx = (midSplit + tr.right) * 0.5f;
            float acy = (tr.top + tr.bottom) * 0.5f;
            ComPtr<ID2D1SolidColorBrush> chevBr;
            ctx->CreateSolidColorBrush(D2D1::ColorF(iconCol.r, iconCol.g, iconCol.b, 0.86f * tileAlpha), chevBr.GetAddressOf());
            if (chevBr) {
                ctx->DrawLine(D2D1::Point2F(acx - 2.5f, acy - 4.2f), D2D1::Point2F(acx + 2.2f, acy), chevBr.Get(), 1.4f);
                ctx->DrawLine(D2D1::Point2F(acx + 2.2f, acy), D2D1::Point2F(acx - 2.5f, acy + 4.2f), chevBr.Get(), 1.4f);
            }
        } else {
            DrawTileIcon(ctx, i, tr, iconCol);
        }

        if (fmtLabel_) {
            D2D1_RECT_F lr = tileLabelRects_[i];
            lr.top += tileOffY;
            lr.bottom += tileOffY;
            D2D1_COLOR_F lblCol = lightTheme
                ? D2D1::ColorF(0.08f, 0.11f, 0.16f, 0.94f * tileAlpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f * tileAlpha);
            DrawTextWithShadow(ctx, labelW, fmtLabel_.Get(), lr, lblCol, shA);
        }
    }

    // 2. 亮度与音量双滑块
    auto drawSliderRow = [&](const D2D1_RECT_F& trackR, float val01, bool mutedFill, float hoverAmt, bool isDrag) {
        float cy = (trackR.top + trackR.bottom) * 0.5f;
        float barH = 5.0f;
        D2D1_RECT_F rail = D2D1::RectF(trackR.left + 8.0f, cy - barH * 0.5f, trackR.right - 8.0f, cy + barH * 0.5f);
        float railW = std::max(1.0f, rail.right - rail.left);
        float knobX = rail.left + railW * std::clamp(val01, 0.0f, 1.0f);

        ComPtr<ID2D1SolidColorBrush> railBg, fillBr, knobRim, knobFill;
        ctx->CreateSolidColorBrush(
            lightTheme ? D2D1::ColorF(0.10f, 0.14f, 0.20f, 0.22f * alpha)
                       : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f * alpha),
            railBg.GetAddressOf());
        if (railBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(rail, 2.5f, 2.5f), railBg.Get());

        D2D1_COLOR_F actCol = mutedFill
            ? D2D1::ColorF(0.55f, 0.60f, 0.68f, 0.65f * alpha)
            : D2D1::ColorF(0.16f, 0.54f, 0.98f, 0.94f * alpha);
        ctx->CreateSolidColorBrush(actCol, fillBr.GetAddressOf());
        if (fillBr && knobX > rail.left + 1.0f) {
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(rail.left, rail.top, knobX, rail.bottom), 2.5f, 2.5f),
                fillBr.Get());
        }

        float kr = 8.5f + 1.8f * std::max(hoverAmt, isDrag ? 1.0f : 0.0f);
        ComPtr<ID2D1SolidColorBrush> kSh;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.26f * alpha), kSh.GetAddressOf());
        if (kSh) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy + 1.0f), kr, kr), kSh.Get());

        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f * alpha), knobFill.GetAddressOf());
        if (knobFill) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), kr, kr), knobFill.Get());

        ctx->CreateSolidColorBrush(actCol, knobRim.GetAddressOf());
        if (knobRim) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), kr * 0.54f, kr * 0.54f), knobRim.Get());
    };

    // 亮度行
    DrawSunIcon(ctx, D2D1::RectF(16.0f, brightTrackRect_.top, 48.0f, brightTrackRect_.bottom), textMain);
    drawSliderRow(brightTrackRect_, displayBright01_, !state_.brightnessSupported,
                  ctrlHoverAnim_[0], draggingSlider_ == 1);
    if (fmtPct_) {
        wchar_t bBuf[16];
        if (state_.brightnessSupported) {
            std::swprintf(bBuf, 16, L"%d%%", static_cast<int>(std::lround(state_.brightness01 * 100.0f)));
        } else {
            std::swprintf(bBuf, 16, L"--");
        }
        DrawTextWithShadow(ctx, bBuf, fmtPct_.Get(), brightValRect_, textSub, shA);
    }

    // 音量行
    if (ctrlHoverAnim_[1] > 0.02f) {
        ComPtr<ID2D1SolidColorBrush> hb;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * ctrlHoverAnim_[1] * alpha), hb.GetAddressOf());
        if (hb) ctx->FillRoundedRectangle(D2D1::RoundedRect(volMuteRect_, 8.0f, 8.0f), hb.Get());
    }
    DrawSpeakerIcon(ctx, volMuteRect_, state_.muted, state_.volume01, textMain);
    drawSliderRow(volTrackRect_, displayVol01_, state_.muted,
                  ctrlHoverAnim_[2], draggingSlider_ == 2);

    if (ctrlHoverAnim_[3] > 0.02f) {
        ComPtr<ID2D1SolidColorBrush> hb;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * ctrlHoverAnim_[3] * alpha), hb.GetAddressOf());
        if (hb) ctx->FillRoundedRectangle(D2D1::RoundedRect(volMixerRect_, 8.0f, 8.0f), hb.Get());
    }
    // 右侧音频混合器 icon
    {
        float mcx = (volMixerRect_.left + volMixerRect_.right) * 0.5f;
        float mcy = (volMixerRect_.top + volMixerRect_.bottom) * 0.5f;
        ComPtr<ID2D1SolidColorBrush> mxBr;
        ctx->CreateSolidColorBrush(textMain, mxBr.GetAddressOf());
        if (mxBr) {
            ctx->DrawLine(D2D1::Point2F(mcx - 7.0f, mcy - 3.5f), D2D1::Point2F(mcx + 7.0f, mcy - 3.5f), mxBr.Get(), 1.4f);
            ctx->DrawLine(D2D1::Point2F(mcx - 7.0f, mcy + 3.5f), D2D1::Point2F(mcx + 7.0f, mcy + 3.5f), mxBr.Get(), 1.4f);
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx + 2.5f, mcy - 3.5f), 2.1f, 2.1f), mxBr.Get());
            ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mcx - 2.5f, mcy + 3.5f), 2.1f, 2.1f), mxBr.Get());
        }
    }

    // 3. 底部分隔线 + 电量 + 设置按钮
    {
        ComPtr<ID2D1SolidColorBrush> divBr;
        ctx->CreateSolidColorBrush(
            lightTheme ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f * alpha)
                       : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * alpha),
            divBr.GetAddressOf());
        if (divBr) {
            ctx->DrawLine(D2D1::Point2F(18.0f, 304.0f), D2D1::Point2F(kPanelW - 18.0f, 304.0f), divBr.Get(), 0.9f);
        }
    }

    if (ctrlHoverAnim_[4] > 0.02f) {
        ComPtr<ID2D1SolidColorBrush> hb;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * ctrlHoverAnim_[4] * alpha), hb.GetAddressOf());
        if (hb) ctx->FillRoundedRectangle(D2D1::RoundedRect(batteryRect_, 10.0f, 10.0f), hb.Get());
    }
    DrawBatteryIcon(ctx, batteryRect_, state_.batteryPercent, state_.batteryCharging, state_.hasBattery, lightTheme, alpha);
    if (fmtValue_) {
        wchar_t pBuf[32];
        if (state_.hasBattery) {
            std::swprintf(pBuf, 32, L"%d%%", state_.batteryPercent);
        } else {
            std::swprintf(pBuf, 32, L"交流电源");
        }
        DrawTextWithShadow(ctx, pBuf, fmtValue_.Get(),
                           D2D1::RectF(batteryRect_.left + 38.0f, batteryRect_.top, batteryRect_.right, batteryRect_.bottom),
                           textMain, shA);
    }

    if (ctrlHoverAnim_[5] > 0.02f) {
        ComPtr<ID2D1SolidColorBrush> hb;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * ctrlHoverAnim_[5] * alpha), hb.GetAddressOf());
        if (hb) ctx->FillRoundedRectangle(D2D1::RoundedRect(settingsRect_, 10.0f, 10.0f), hb.Get());
    }
    DrawGearIcon(ctx, settingsRect_, textMain);

    if (clickRipplePhase_ > 0.0f) {
        float p = std::clamp(clickRipplePhase_, 0.0f, 1.0f);
        float expd = p * 9.0f;
        D2D1_RECT_F rr = D2D1::RectF(clickRippleRect_.left - expd, clickRippleRect_.top - expd,
                                      clickRippleRect_.right + expd, clickRippleRect_.bottom + expd);
        float rA = 0.52f * (1.0f - p) * (1.0f - p) * alpha;
        ComPtr<ID2D1SolidColorBrush> rb;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, rA), rb.GetAddressOf());
        if (rb) {
            ctx->DrawRoundedRectangle(D2D1::RoundedRect(rr, 12.0f + p * 6.0f, 12.0f + p * 6.0f),
                                      rb.Get(), std::max(0.8f, 1.8f * (1.0f - p)));
        }
    }

    ctx->SetTransform(D2D1::Matrix3x2F::Identity());

    HRESULT hr = surface_.EndDrawAndPresent();
    if (IsDeviceLostError(hr) && callbacks_.onDeviceLost) {
        callbacks_.onDeviceLost();
    }
}

void ControlCenterWindow::UpdateSliderByX(int sliderType, float xDip, bool forceCommit) {
    const D2D1_RECT_F& tr = (sliderType == 1) ? brightTrackRect_ : volTrackRect_;
    float left = tr.left + 8.0f;
    float right = tr.right - 8.0f;
    float ratio = std::clamp((xDip - left) / std::max(1.0f, right - left), 0.0f, 1.0f);

    ULONGLONG now = GetTickCount64();
    if (sliderType == 1) {
        state_.brightness01 = ratio;
        if (forceCommit || (now - lastBrightApplyMs_ >= 35)) {
            lastBrightApplyMs_ = now;
            if (SetSystemBrightness(ratio)) {
                state_.brightnessSupported = true;
            }
        }
    } else if (sliderType == 2) {
        SetSystemVolume(ratio, state_.volume01, state_.muted);
        if (callbacks_.onVolumeChanged) callbacks_.onVolumeChanged();
    }
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ControlCenterWindow::HandleLeftDown(float xDip, float yDip) {
    if (PointIn(brightTrackRect_, xDip, yDip, 4.0f)) {
        draggingSlider_ = 1;
        pressedHit_ = 10;
        SetCapture(hwnd_);
        UpdateSliderByX(1, xDip, true);
        return;
    }
    if (PointIn(volTrackRect_, xDip, yDip, 4.0f)) {
        draggingSlider_ = 2;
        pressedHit_ = 12;
        SetCapture(hwnd_);
        UpdateSliderByX(2, xDip, true);
        return;
    }
    pressedHit_ = hoveredHit_;
    StartAnimTimer();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ControlCenterWindow::HandleMouseMove(float xDip, float yDip) {
    if (!trackingMouse_ && hwnd_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        trackingMouse_ = true;
    }
    if (draggingSlider_ != 0) {
        UpdateSliderByX(draggingSlider_, xDip, false);
        return;
    }
    int hit = -1;
    for (int i = 0; i < 6; ++i) {
        if (PointIn(tileRects_[i], xDip, yDip)) { hit = i; break; }
    }
    if (hit < 0 && PointIn(brightTrackRect_, xDip, yDip, 4.0f)) hit = 10;
    else if (hit < 0 && PointIn(volMuteRect_, xDip, yDip)) hit = 11;
    else if (hit < 0 && PointIn(volTrackRect_, xDip, yDip, 4.0f)) hit = 12;
    else if (hit < 0 && PointIn(volMixerRect_, xDip, yDip)) hit = 13;
    else if (hit < 0 && PointIn(batteryRect_, xDip, yDip)) hit = 14;
    else if (hit < 0 && PointIn(settingsRect_, xDip, yDip)) hit = 15;

    if (hit != hoveredHit_) {
        hoveredHit_ = hit;
        StartAnimTimer();
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void ControlCenterWindow::HandleLeftUp(float xDip, float yDip) {
    if (draggingSlider_ != 0) {
        int slider = draggingSlider_;
        draggingSlider_ = 0;
        pressedHit_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        UpdateSliderByX(slider, xDip, true);
        StartAnimTimer();
        return;
    }

    int upHit = hoveredHit_;
    int pHit = pressedHit_;
    pressedHit_ = -1;
    StartAnimTimer();
    if (pHit < 0 || pHit != upHit) {
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (upHit >= 0 && upHit < 6) {
        clickRippleRect_ = tileRects_[upHit];
        clickRipplePhase_ = 0.01f;
    } else if (upHit == 11) {
        clickRippleRect_ = volMuteRect_;
        clickRipplePhase_ = 0.01f;
    } else if (upHit == 13) {
        clickRippleRect_ = volMixerRect_;
        clickRipplePhase_ = 0.01f;
    } else if (upHit == 14) {
        clickRippleRect_ = batteryRect_;
        clickRipplePhase_ = 0.01f;
    } else if (upHit == 15) {
        clickRippleRect_ = settingsRect_;
        clickRipplePhase_ = 0.01f;
    }

    if (upHit == 0) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:network-wifi");
    } else if (upHit == 1) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:bluetooth");
    } else if (upHit == 2) {
        Hide();
        TriggerWinHotkey('A');
    } else if (upHit == 3) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:network-airplanemode");
    } else if (upHit == 4) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:nightlight");
    } else if (upHit == 5) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:batterysaver");
    } else if (upHit == 11) {
        ToggleSystemMute(state_.volume01, state_.muted);
        if (callbacks_.onVolumeChanged) callbacks_.onVolumeChanged();
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (upHit == 13) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:apps-volume");
    } else if (upHit == 14) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:powersleep");
    } else if (upHit == 15) {
        Hide();
        OpenWindowsSettingsUri(L"ms-settings:");
    }
}

void ControlCenterWindow::HandleMouseWheel(float xDip, float yDip, int delta) {
    float step = (delta > 0) ? 0.05f : -0.05f;
    if (PointIn(brightTrackRect_, xDip, yDip, 10.0f) || yDip < 244.0f) {
        if (yDip >= 198.0f && yDip < 246.0f) {
            state_.brightness01 = std::clamp(state_.brightness01 + step, 0.0f, 1.0f);
            if (SetSystemBrightness(state_.brightness01)) state_.brightnessSupported = true;
            StartAnimTimer();
            if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }
    if (yDip >= 246.0f && yDip <= 296.0f) {
        AdjustSystemVolume(step, state_.volume01, state_.muted);
        if (callbacks_.onVolumeChanged) callbacks_.onVolumeChanged();
        StartAnimTimer();
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

LRESULT CALLBACK ControlCenterWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ControlCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<ControlCenterWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<ControlCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ControlCenterWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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
        case WM_MOUSEMOVE:
            HandleMouseMove(static_cast<float>(GET_X_LPARAM(lParam)) / scale,
                            static_cast<float>(GET_Y_LPARAM(lParam)) / scale);
            return 0;
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hoveredHit_ != -1) {
                hoveredHit_ = -1;
                StartAnimTimer();
            }
            return 0;
        case WM_LBUTTONDOWN:
            HandleLeftDown(static_cast<float>(GET_X_LPARAM(lParam)) / scale,
                           static_cast<float>(GET_Y_LPARAM(lParam)) / scale);
            return 0;
        case WM_LBUTTONUP:
            HandleLeftUp(static_cast<float>(GET_X_LPARAM(lParam)) / scale,
                         static_cast<float>(GET_Y_LPARAM(lParam)) / scale);
            return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lParam) != hwnd_) {
                draggingSlider_ = 0;
                pressedHit_ = -1;
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            HandleMouseWheel(static_cast<float>(pt.x) / scale,
                             static_cast<float>(pt.y) / scale,
                             GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && visible_ && !hiding_) {
                if (HWND topOverlay = FindFullscreenTopmostOverlay(monitorRectPx_)) {
                    YieldBelowWindow(topOverlay);
                    return 0;
                }
                if (GetTickCount64() - showTickMs_ > 150) {
                    Hide();
                }
            }
            return 0;
        case WM_TIMER:
            if (wParam == kCcAnimTimerId) {
                StepAnimations();
                return 0;
            }
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace gd
