#include "update_window.hpp"
#include "fullscreen_monitor.hpp"
#include "resource.h"
#include "update_version.hpp"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gd {

namespace {

constexpr wchar_t kUpdateClassName[] = L"GlazeDockUpdateWindowClass";
constexpr UINT_PTR kUpdAnimTimerId = 4101;
constexpr float kWinW = 432.0f;
constexpr float kWinH = 320.0f;
constexpr float kPi = 3.14159265f;

bool PointIn(const D2D1_RECT_F& r, float x, float y, float pad = 0.0f) {
    return x >= r.left - pad && x <= r.right + pad &&
           y >= r.top - pad && y <= r.bottom + pad;
}

bool StepSpringUpd(float& pos, float& vel, float target, float stiffness, float damping, float dt) {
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
    pos = std::clamp(pos, 0.0f, 1.07f);
    if (std::abs(target - pos) <= 0.002f && std::abs(vel) <= 0.008f) {
        pos = target;
        vel = 0.0f;
        return false;
    }
    return true;
}

} // namespace

UpdateWindow::~UpdateWindow() {
    Destroy();
}

bool UpdateWindow::Create(HINSTANCE hInst, RenderDevice& device, Callbacks callbacks) {
    device_ = &device;
    callbacks_ = std::move(callbacks);

    HICON hAppIconSm = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = UpdateWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIconSm = hAppIconSm;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kUpdateClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd_ = CreateWindowExW(
        exStyle,
        kUpdateClassName,
        L"GlazeDock 软件更新",
        WS_POPUP,
        0, 0, static_cast<int>(kWinW), static_cast<int>(kWinH),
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

void UpdateWindow::Destroy() {
    StopAnimTimer();
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtTitle_.Reset();
    fmtSubtitle_.Reset();
    fmtNotes_.Reset();
    fmtButton_.Reset();
    surface_.Shutdown();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void UpdateWindow::ComputeGeometry() {
    winWidthDip_ = kWinW;
    winHeightDip_ = kWinH;
    panelRect_ = D2D1::RectF(0.0f, 0.0f, kWinW, kWinH);
    headerDragRect_ = D2D1::RectF(0.0f, 0.0f, kWinW - 56.0f, 64.0f);
    closeBtnRect_ = D2D1::RectF(kWinW - 44.0f, 18.0f, kWinW - 18.0f, 44.0f);
    notesBoxRect_ = D2D1::RectF(22.0f, 84.0f, kWinW - 22.0f, kWinH - 72.0f);

    hasSecondaryBtn_ = false;
    hasPrimaryBtn_ = false;
    primaryBtnText_.clear();
    secondaryBtnText_.clear();

    if (stage_ == UpdateUiStage::Available) {
        hasPrimaryBtn_ = true;
        hasSecondaryBtn_ = true;
        primaryBtnText_ = L"立即下载更新";
        secondaryBtnText_ = L"稍后提醒";
    } else if (stage_ == UpdateUiStage::ReadyToInstall) {
        hasPrimaryBtn_ = true;
        hasSecondaryBtn_ = true;
        primaryBtnText_ = L"立即重启更新";
        secondaryBtnText_ = L"稍后安装";
    } else if (stage_ == UpdateUiStage::Error) {
        hasPrimaryBtn_ = true;
        hasSecondaryBtn_ = true;
        primaryBtnText_ = L"重新检查";
        secondaryBtnText_ = L"关闭";
    } else if (stage_ == UpdateUiStage::UpToDate) {
        hasPrimaryBtn_ = true;
        primaryBtnText_ = L"确定";
    } else if (stage_ == UpdateUiStage::Checking || stage_ == UpdateUiStage::Downloading) {
        hasSecondaryBtn_ = true;
        secondaryBtnText_ = L"后台隐藏";
    }

    float btnY0 = kWinH - 56.0f;
    float btnY1 = kWinH - 20.0f;
    if (hasPrimaryBtn_ && hasSecondaryBtn_) {
        secondaryBtnRect_ = D2D1::RectF(kWinW - 240.0f, btnY0, kWinW - 144.0f, btnY1);
        primaryBtnRect_ = D2D1::RectF(kWinW - 134.0f, btnY0, kWinW - 22.0f, btnY1);
    } else if (hasPrimaryBtn_) {
        primaryBtnRect_ = D2D1::RectF(kWinW - 126.0f, btnY0, kWinW - 22.0f, btnY1);
        secondaryBtnRect_ = D2D1_RECT_F{};
    } else if (hasSecondaryBtn_) {
        secondaryBtnRect_ = D2D1::RectF(kWinW - 126.0f, btnY0, kWinW - 22.0f, btnY1);
        primaryBtnRect_ = D2D1_RECT_F{};
    }
}

void UpdateWindow::EnsureResources(ID2D1DeviceContext* ctx) {
    if (!ctx || !device_ || !device_->DWriteFactory()) return;
    if (!noiseBrush_) {
        noiseBrush_ = CreateNoiseBrush(ctx, 0.015f);
    }
    IDWriteFactory* dw = device_->DWriteFactory();
    if (!fmtTitle_) {
        fmtTitle_ = CreateTextFormat(dw, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    if (!fmtSubtitle_) {
        fmtSubtitle_ = CreateTextFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    if (!fmtNotes_) {
        fmtNotes_ = CreateTextFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (fmtNotes_) {
            fmtNotes_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
    }
    if (!fmtButton_) {
        fmtButton_ = CreateTextFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void UpdateWindow::Show(bool activate) {
    if (!hwnd_ || !device_ || !device_->IsValid()) return;

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    monitorRectPx_ = mi.rcMonitor;

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    float scale = dpi_ / 96.0f;

    int winW = std::max(1, static_cast<int>(std::lround(kWinW * scale)));
    int winH = std::max(1, static_cast<int>(std::lround(kWinH * scale)));
    int posX = (mi.rcWork.left + mi.rcWork.right - winW) / 2;
    int posY = (mi.rcWork.top + mi.rcWork.bottom - winH) / 2 - static_cast<int>(std::lround(24.0f * scale));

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
            blurredBg_ = CreateBlurredBitmap(ctx, rawBg.Get(), 13.5f, 1.55f);
        }
    }

    ComputeGeometry();
    hoveredBtn_ = -1;
    pressedBtn_ = -1;
    trackingMouse_ = false;
    notesScrollY_ = 0.0f;
    targetNotesScrollY_ = 0.0f;
    visible_ = true;
    hiding_ = false;

    if (activate) {
        openAnim_ = 0.04f;
        openVel_ = 2.9f;
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        StartAnimTimer();
    } else {
        openAnim_ = 1.0f;
        openVel_ = 0.0f;
    }
}

void UpdateWindow::Hide() {
    if ((!visible_ && !hiding_) || hiding_) return;
    hiding_ = true;
    StartAnimTimer();
}

void UpdateWindow::YieldBelowWindow(HWND overlayHwnd) {
    if (!hwnd_ || !visible_) return;
    if (overlayHwnd != nullptr && IsWindow(overlayHwnd)) {
        SetWindowPos(hwnd_, overlayHwnd, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

bool UpdateWindow::RecreateSurface() {
    if (!hwnd_ || !device_) return false;
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtTitle_.Reset();
    fmtSubtitle_.Reset();
    fmtNotes_.Reset();
    fmtButton_.Reset();
    surface_.Shutdown();
    if (visible_) {
        Show(true);
    }
    return true;
}

bool UpdateWindow::RenderFrameForTest() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return false;
    Render();
    return true;
}

void UpdateWindow::SetCheckingState() {
    stage_ = UpdateUiStage::Checking;
    detailMsg_.clear();
    shimmerPhase_ = 0.0f;
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::SetUpToDateState(const std::wstring& latestVer) {
    stage_ = UpdateUiStage::UpToDate;
    latestVersion_ = latestVer;
    detailMsg_.clear();
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::SetAvailableState(const std::wstring& latestVer, const std::wstring& notes) {
    stage_ = UpdateUiStage::Available;
    latestVersion_ = latestVer;
    notesText_ = notes;
    detailMsg_.clear();
    notesScrollY_ = 0.0f;
    targetNotesScrollY_ = 0.0f;
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::SetDownloadingState(const std::wstring& latestVer, uint64_t downloadedBytes, uint64_t totalBytes) {
    stage_ = UpdateUiStage::Downloading;
    latestVersion_ = latestVer;
    dlBytes_ = downloadedBytes;
    dlTotal_ = totalBytes;
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::SetReadyToInstallState(const std::wstring& latestVer, bool shaVerified) {
    stage_ = UpdateUiStage::ReadyToInstall;
    latestVersion_ = latestVer;
    shaVerified_ = shaVerified;
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::SetErrorState(const std::wstring& detailMsg) {
    stage_ = UpdateUiStage::Error;
    detailMsg_ = detailMsg;
    ComputeGeometry();
    if (visible_) {
        StartAnimTimer();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UpdateWindow::StartAnimTimer() {
    if (!hwnd_ || animTimerActive_) return;
    lastTickMs_ = GetTickCount64();
    SetTimer(hwnd_, kUpdAnimTimerId, 15, nullptr);
    animTimerActive_ = true;
}

void UpdateWindow::StopAnimTimer() {
    if (hwnd_ && animTimerActive_) {
        KillTimer(hwnd_, kUpdAnimTimerId);
    }
    animTimerActive_ = false;
}

void UpdateWindow::StepAnimations() {
    ULONGLONG now = GetTickCount64();
    float dt = std::clamp(static_cast<float>(now - lastTickMs_) / 1000.0f, 0.001f, 0.05f);
    lastTickMs_ = now;

    bool moving = false;
    if (!hiding_) {
        if (StepSpringUpd(openAnim_, openVel_, 1.0f, 380.0f, 31.0f, dt)) {
            moving = true;
        }
    } else {
        if (StepSpringUpd(openAnim_, openVel_, 0.0f, 460.0f, 39.0f, dt)) {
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
    for (int i = 0; i < 3; ++i) {
        float t = (!hiding_ && hoveredBtn_ == i) ? 1.0f : 0.0f;
        if (std::abs(t - btnHoverAnim_[i]) > 0.003f) {
            btnHoverAnim_[i] += (t - btnHoverAnim_[i]) * kHover;
            moving = true;
        } else {
            btnHoverAnim_[i] = t;
        }
    }

    if (!hiding_ && stage_ == UpdateUiStage::Checking) {
        shimmerPhase_ = std::fmod(shimmerPhase_ + dt * 1.15f, 1.0f);
        moving = true;
    }

    float targetProg = 0.0f;
    if (stage_ == UpdateUiStage::Downloading) {
        targetProg = (dlTotal_ > 0)
            ? std::clamp(static_cast<float>(dlBytes_) / static_cast<float>(dlTotal_), 0.03f, 1.0f)
            : 0.25f;
    } else if (stage_ == UpdateUiStage::ReadyToInstall) {
        targetProg = 1.0f;
    }
    if (std::abs(targetProg - progressAnim_) > 0.003f) {
        progressAnim_ += (targetProg - progressAnim_) * (1.0f - std::exp(-14.0f * dt));
        moving = true;
    } else {
        progressAnim_ = targetProg;
    }

    if (std::abs(targetNotesScrollY_ - notesScrollY_) > 0.3f) {
        notesScrollY_ += (targetNotesScrollY_ - notesScrollY_) * (1.0f - std::exp(-18.0f * dt));
        moving = true;
    } else {
        notesScrollY_ = targetNotesScrollY_;
    }

    Render();

    if (!moving) {
        StopAnimTimer();
    }
}

void UpdateWindow::Render() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return;

    ID2D1DeviceContext* ctx = surface_.BeginDraw();
    if (!ctx) {
        if (callbacks_.onDeviceLost) callbacks_.onDeviceLost();
        return;
    }
    EnsureResources(ctx);

    float tLin = std::clamp(openAnim_, 0.0f, 1.06f);
    float alpha = std::clamp(tLin * 1.45f, 0.0f, 1.0f);
    if (std::abs(tLin - 1.0f) > 0.002f) {
        float sc = 0.90f + 0.10f * tLin;
        float offY = (1.0f - tLin) * 18.0f;
        ctx->SetTransform(
            D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(kWinW * 0.5f, kWinH * 0.5f)) *
            D2D1::Matrix3x2F::Translation(0.0f, offY));
    }

    GlassPalette pal = GetGlassPalette(2);
    DrawLiquidGlassPanel(
        device_->D2DFactory(), ctx, panelRect_, 26.0f, pal, alpha,
        blurredBg_.Get(), nullptr, noiseBrush_.Get(), 4);

    D2D1_COLOR_F textMain = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * alpha);
    D2D1_COLOR_F textSub = D2D1::ColorF(0.84f, 0.90f, 0.98f, 0.78f * alpha);

    // 标题与版本信息
    std::wstring titleW = L"GlazeDock 软件更新";
    std::wstring subW;
    if (stage_ == UpdateUiStage::Checking) {
        subW = std::wstring(L"当前版本 v") + GLAZEDOCK_VERSION + L"  ·  正在连接 GitHub 检查最新版本...";
    } else if (stage_ == UpdateUiStage::UpToDate) {
        subW = std::wstring(L"当前版本 v") + GLAZEDOCK_VERSION + L" 已是最新版本";
    } else if (stage_ == UpdateUiStage::Available) {
        subW = std::wstring(L"发现新版本 v") + latestVersion_ + L"（当前 v" + GLAZEDOCK_VERSION + L"）";
    } else if (stage_ == UpdateUiStage::Downloading) {
        subW = L"正在安全下载并校验 v" + latestVersion_ + L"...";
    } else if (stage_ == UpdateUiStage::ReadyToInstall) {
        subW = shaVerified_
            ? (L"v" + latestVersion_ + L" 已下载并通过 SHA-256 完整性校验")
            : (L"v" + latestVersion_ + L" 已下载完成，随时可重启替换");
    } else {
        subW = L"更新检查或下载未能完成";
    }

    if (fmtTitle_) {
        DrawTextWithShadow(ctx, titleW, fmtTitle_.Get(),
                           D2D1::RectF(24.0f, 18.0f, kWinW - 56.0f, 44.0f), textMain, 0.35f);
    }
    if (fmtSubtitle_) {
        DrawTextWithShadow(ctx, subW, fmtSubtitle_.Get(),
                           D2D1::RectF(24.0f, 46.0f, kWinW - 24.0f, 70.0f), textSub, 0.25f);
    }

    // 右上角关闭按钮
    {
        float cCx = (closeBtnRect_.left + closeBtnRect_.right) * 0.5f;
        float cCy = (closeBtnRect_.top + closeBtnRect_.bottom) * 0.5f;
        ComPtr<ID2D1SolidColorBrush> cBg, cX;
        ctx->CreateSolidColorBrush(
            D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.14f + 0.16f * btnHoverAnim_[0]) * alpha), cBg.GetAddressOf());
        if (cBg) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cCx, cCy), 12.0f, 12.0f), cBg.Get());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha), cX.GetAddressOf());
        if (cX) {
            ctx->DrawLine(D2D1::Point2F(cCx - 4.0f, cCy - 4.0f), D2D1::Point2F(cCx + 4.0f, cCy + 4.0f), cX.Get(), 1.4f);
            ctx->DrawLine(D2D1::Point2F(cCx + 4.0f, cCy - 4.0f), D2D1::Point2F(cCx - 4.0f, cCy + 4.0f), cX.Get(), 1.4f);
        }
    }

    // 中部内容卡槽
    {
        ComPtr<ID2D1SolidColorBrush> boxBg, boxRim;
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * alpha), boxBg.GetAddressOf());
        if (boxBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(notesBoxRect_, 14.0f, 14.0f), boxBg.Get());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * alpha), boxRim.GetAddressOf());
        if (boxRim) ctx->DrawRoundedRectangle(D2D1::RoundedRect(notesBoxRect_, 14.0f, 14.0f), boxRim.Get(), 0.8f);
    }

    if (stage_ == UpdateUiStage::Checking) {
        // 液态流光扫条指示正在检查
        float barW = (notesBoxRect_.right - notesBoxRect_.left) - 44.0f;
        float barX = notesBoxRect_.left + 22.0f;
        float barY = (notesBoxRect_.top + notesBoxRect_.bottom) * 0.5f - 3.0f;
        D2D1_RECT_F rail = D2D1::RectF(barX, barY, barX + barW, barY + 6.0f);
        ComPtr<ID2D1SolidColorBrush> railBr, pulseBr;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * alpha), railBr.GetAddressOf());
        if (railBr) ctx->FillRoundedRectangle(D2D1::RoundedRect(rail, 3.0f, 3.0f), railBr.Get());

        float segW = barW * 0.34f;
        float sx = barX + (barW - segW) * (0.5f - 0.5f * std::cos(shimmerPhase_ * 2.0f * kPi));
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.28f, 0.66f, 1.00f, 0.92f * alpha), pulseBr.GetAddressOf());
        if (pulseBr) {
            ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, rail.top, sx + segW, rail.bottom), 3.0f, 3.0f),
                                      pulseBr.Get());
        }
    } else if (stage_ == UpdateUiStage::Downloading || stage_ == UpdateUiStage::ReadyToInstall) {
        float barW = (notesBoxRect_.right - notesBoxRect_.left) - 44.0f;
        float barX = notesBoxRect_.left + 22.0f;
        float barY = (notesBoxRect_.top + notesBoxRect_.bottom) * 0.5f - 6.0f;
        D2D1_RECT_F rail = D2D1::RectF(barX, barY, barX + barW, barY + 8.0f);
        ComPtr<ID2D1SolidColorBrush> railBr, fillBr;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha), railBr.GetAddressOf());
        if (railBr) ctx->FillRoundedRectangle(D2D1::RoundedRect(rail, 4.0f, 4.0f), railBr.Get());

        float fillW = std::max(8.0f, barW * std::clamp(progressAnim_, 0.0f, 1.0f));
        ctx->CreateSolidColorBrush(D2D1::ColorF(0.20f, 0.60f, 1.00f, 0.95f * alpha), fillBr.GetAddressOf());
        if (fillBr) {
            ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + fillW, barY + 8.0f), 4.0f, 4.0f),
                                      fillBr.Get());
        }

        wchar_t statBuf[128];
        if (stage_ == UpdateUiStage::ReadyToInstall) {
            std::swprintf(statBuf, 128, L"下载完成 (100%%)  ·  点击「立即重启更新」应用新版");
        } else if (dlTotal_ > 0) {
            double mb = static_cast<double>(dlBytes_) / (1024.0 * 1024.0);
            double totMb = static_cast<double>(dlTotal_) / (1024.0 * 1024.0);
            int pct = static_cast<int>(std::lround(std::clamp(progressAnim_, 0.0f, 1.0f) * 100.0f));
            std::swprintf(statBuf, 128, L"正在下载 %.2f MB / %.2f MB (%d%%)", mb, totMb, pct);
        } else {
            double mb = static_cast<double>(dlBytes_) / (1024.0 * 1024.0);
            std::swprintf(statBuf, 128, L"已下载 %.2f MB...", mb);
        }
        if (fmtSubtitle_) {
            DrawTextWithShadow(ctx, statBuf, fmtSubtitle_.Get(),
                               D2D1::RectF(barX, barY + 18.0f, barX + barW, barY + 44.0f), textSub, 0.25f);
        }
    } else if (fmtNotes_) {
        std::wstring bodyText;
        if (stage_ == UpdateUiStage::Available) {
            bodyText = notesText_;
        } else if (stage_ == UpdateUiStage::UpToDate) {
            bodyText = L"您当前正在使用最新正式发布版本 v" + std::wstring(GLAZEDOCK_VERSION) +
                       L"。\r\nGlazeDock 每日自动静默检测一次更新，您也可随时通过右键菜单手动检查。";
        } else {
            bodyText = detailMsg_;
        }

        D2D1_RECT_F textArea = D2D1::RectF(
            notesBoxRect_.left + 14.0f, notesBoxRect_.top + 12.0f,
            notesBoxRect_.right - 14.0f, notesBoxRect_.bottom - 12.0f);
        float textW = textArea.right - textArea.left;
        float viewH = textArea.bottom - textArea.top;

        ComPtr<IDWriteTextLayout> nLayout;
        if (SUCCEEDED(device_->DWriteFactory()->CreateTextLayout(
                bodyText.c_str(), static_cast<UINT32>(bodyText.size()),
                fmtNotes_.Get(), textW, 2000.0f, nLayout.GetAddressOf())) &&
            nLayout) {
            DWRITE_TEXT_METRICS tm{};
            nLayout->GetMetrics(&tm);
            notesMaxScrollY_ = std::max(0.0f, tm.height - viewH);
            notesScrollY_ = std::clamp(notesScrollY_, 0.0f, notesMaxScrollY_);
            targetNotesScrollY_ = std::clamp(targetNotesScrollY_, 0.0f, notesMaxScrollY_);

            ctx->PushAxisAlignedClip(textArea, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            ComPtr<ID2D1SolidColorBrush> bodyBr;
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f * alpha), bodyBr.GetAddressOf());
            if (bodyBr) {
                ctx->DrawTextLayout(D2D1::Point2F(textArea.left, textArea.top - notesScrollY_),
                                    nLayout.Get(), bodyBr.Get());
            }
            ctx->PopAxisAlignedClip();
        }
    }

    // 底部操作按钮
    auto drawBtn = [&](int idx, const D2D1_RECT_F& r, const std::wstring& txt, bool primary) {
        D2D1_RECT_F br = r;
        if (pressedBtn_ == idx) {
            br.left += 1.2f; br.top += 1.2f; br.right -= 1.2f; br.bottom -= 1.2f;
        }
        float h = btnHoverAnim_[idx];
        ComPtr<ID2D1SolidColorBrush> bg, rim;
        D2D1_COLOR_F bgCol = primary
            ? D2D1::ColorF(0.14f + 0.06f * h, 0.50f + 0.06f * h, 0.96f, (0.90f + 0.08f * h) * alpha)
            : D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.14f + 0.12f * h) * alpha);
        ctx->CreateSolidColorBrush(bgCol, bg.GetAddressOf());
        if (bg) ctx->FillRoundedRectangle(D2D1::RoundedRect(br, 10.0f, 10.0f), bg.Get());
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (primary ? 0.36f : 0.24f) * alpha), rim.GetAddressOf());
        if (rim) ctx->DrawRoundedRectangle(D2D1::RoundedRect(br, 10.0f, 10.0f), rim.Get(), 0.85f);
        if (fmtButton_) {
            DrawTextWithShadow(ctx, txt, fmtButton_.Get(), br, textMain, 0.25f);
        }
    };

    if (hasSecondaryBtn_) drawBtn(2, secondaryBtnRect_, secondaryBtnText_, false);
    if (hasPrimaryBtn_) drawBtn(1, primaryBtnRect_, primaryBtnText_, true);

    ctx->SetTransform(D2D1::Matrix3x2F::Identity());

    HRESULT hr = surface_.EndDrawAndPresent();
    if (IsDeviceLostError(hr) && callbacks_.onDeviceLost) {
        callbacks_.onDeviceLost();
    }
}

void UpdateWindow::HandleLeftDown(float xDip, float yDip) {
    if (PointIn(closeBtnRect_, xDip, yDip, 4.0f)) {
        pressedBtn_ = 0;
        StartAnimTimer();
        return;
    }
    if (hasPrimaryBtn_ && PointIn(primaryBtnRect_, xDip, yDip)) {
        pressedBtn_ = 1;
        StartAnimTimer();
        return;
    }
    if (hasSecondaryBtn_ && PointIn(secondaryBtnRect_, xDip, yDip)) {
        pressedBtn_ = 2;
        StartAnimTimer();
        return;
    }
    if (PointIn(headerDragRect_, xDip, yDip)) {
        ReleaseCapture();
        SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }
}

void UpdateWindow::HandleMouseMove(float xDip, float yDip) {
    if (!trackingMouse_ && hwnd_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        trackingMouse_ = true;
    }
    int hit = -1;
    if (PointIn(closeBtnRect_, xDip, yDip, 4.0f)) hit = 0;
    else if (hasPrimaryBtn_ && PointIn(primaryBtnRect_, xDip, yDip)) hit = 1;
    else if (hasSecondaryBtn_ && PointIn(secondaryBtnRect_, xDip, yDip)) hit = 2;

    if (hit != hoveredBtn_) {
        hoveredBtn_ = hit;
        StartAnimTimer();
    }
}

void UpdateWindow::HandleLeftUp(float xDip, float yDip) {
    int p = pressedBtn_;
    pressedBtn_ = -1;
    StartAnimTimer();
    if (p < 0) return;

    int up = -1;
    if (PointIn(closeBtnRect_, xDip, yDip, 4.0f)) up = 0;
    else if (hasPrimaryBtn_ && PointIn(primaryBtnRect_, xDip, yDip)) up = 1;
    else if (hasSecondaryBtn_ && PointIn(secondaryBtnRect_, xDip, yDip)) up = 2;

    if (up != p) return;
    if (up == 0 || up == 2) {
        Hide();
        return;
    }
    if (up == 1) {
        if (stage_ == UpdateUiStage::UpToDate) {
            Hide();
        } else if (stage_ == UpdateUiStage::Available) {
            if (callbacks_.onStartDownload) callbacks_.onStartDownload();
        } else if (stage_ == UpdateUiStage::ReadyToInstall) {
            if (callbacks_.onRestartAndApply) callbacks_.onRestartAndApply();
        } else if (stage_ == UpdateUiStage::Error) {
            if (callbacks_.onCheckNow) callbacks_.onCheckNow();
        }
    }
}

void UpdateWindow::HandleMouseWheel(int delta) {
    float step = -static_cast<float>(delta) / 120.0f * 42.0f;
    targetNotesScrollY_ = std::clamp(targetNotesScrollY_ + step, 0.0f, notesMaxScrollY_);
    StartAnimTimer();
}

LRESULT CALLBACK UpdateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    UpdateWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<UpdateWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<UpdateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT UpdateWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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
            if (hoveredBtn_ != -1) {
                hoveredBtn_ = -1;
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
        case WM_MOUSEWHEEL:
            HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;
        case WM_TIMER:
            if (wParam == kUpdAnimTimerId) {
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
