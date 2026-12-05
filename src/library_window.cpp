#include "library_window.hpp"
#include "fullscreen_monitor.hpp"
#include "resource.h"
#include "utf_util.hpp"

#include <windowsx.h>
#include <imm.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace gd {

namespace {

constexpr wchar_t kLibClassName[] = L"GlazeDockLibraryWindowClass";
constexpr UINT_PTR kLibAnimTimerId = 2001;

// 右键菜单命令 ID
constexpr UINT kCmdLibLaunch = 3001;
constexpr UINT kCmdLibPinToggle = 3002;
constexpr UINT kCmdLibHide = 3003;
constexpr UINT kCmdLibOpenLocation = 3004;
constexpr UINT kCmdLibMinimizeApp = 3005;
constexpr UINT kCmdLibCloseApp = 3006;
constexpr UINT kCmdLibNewInstance = 3007;
constexpr UINT kCmdLibWinBase = 3050;
constexpr UINT kCmdLibMoveBase = 3100;
constexpr float kPi = 3.14159265f;

std::wstring EscapeMenuAmpersands(const std::wstring& src) {
    std::wstring out;
    out.reserve(src.size() + 4);
    for (wchar_t ch : src) {
        if (ch == L'&') out.push_back(L'&');
        out.push_back(ch);
    }
    return out;
}

float EaseOutCubic(float t) {
    float u = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - u * u * u;
}

float EaseInOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return (t < 0.5f) ? (4.0f * t * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f);
}

float EaseOutBack(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = t - 1.0f;
    constexpr float c1 = 1.35f;
    constexpr float c3 = c1 + 1.0f;
    return std::clamp(1.0f + c3 * u * u * u + c1 * u * u, 0.0f, 1.06f);
}

float LerpFloat(float a, float b, float t) {
    return a + (b - a) * t;
}

bool StepSpring(float& pos, float& vel, float target, float stiffness, float damping, float dt, float minClamp = -0.05f, float maxClamp = 1.12f) {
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
    pos = std::clamp(pos, minClamp, maxClamp);
    if (std::abs(target - pos) <= 0.002f && std::abs(vel) <= 0.008f) {
        pos = target;
        vel = 0.0f;
        return false;
    }
    return true;
}

void DrawSelectionTile(ID2D1DeviceContext* ctx, const D2D1_RECT_F& iconRect,
                       float alpha, bool selected, bool hovered) {
    if (!ctx || (!selected && !hovered) || alpha <= 0.01f) return;
    D2D1_RECT_F tile = D2D1::RectF(
        iconRect.left - 12.0f, iconRect.top - 8.0f,
        iconRect.right + 12.0f, iconRect.bottom + 34.0f);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(tile, 16.0f, 16.0f);

    float fillA = (selected ? 0.16f : 0.10f) * alpha;
    ComPtr<ID2D1SolidColorBrush> bgBrush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, fillA), bgBrush.GetAddressOf());
    if (bgBrush) ctx->FillRoundedRectangle(rr, bgBrush.Get());

    float rimA = (selected ? 0.38f : 0.22f) * alpha;
    ComPtr<ID2D1SolidColorBrush> rimBrush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, rimA), rimBrush.GetAddressOf());
    if (rimBrush) ctx->DrawRoundedRectangle(rr, rimBrush.Get(), selected ? 1.2f : 0.9f);
}

void DrawFloatingTip(ID2D1Factory1* d2dFactory, ID2D1DeviceContext* ctx,
                     IDWriteFactory* dwrite, IDWriteTextFormat* fmtTip,
                     const std::wstring& tipW, float cx, float baseTipBottom,
                     float winWidthDip, float animWeight, float alpha) {
    if (!d2dFactory || !ctx || !dwrite || !fmtTip || tipW.empty() || animWeight <= 0.02f) return;
    float tAlpha = std::min(1.0f, animWeight * 1.2f) * alpha;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(
            tipW.c_str(), static_cast<UINT32>(tipW.size()),
            fmtTip, 340.0f, 28.0f, layout.GetAddressOf())) || !layout) {
        return;
    }
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    float tipW_dip = std::clamp(tm.width + 24.0f, 64.0f, 340.0f);
    float tipH = 28.0f;
    float tipBottom = baseTipBottom - 8.0f + (1.0f - std::min(1.0f, animWeight)) * 5.0f;
    float tipLeft = std::clamp(cx - tipW_dip * 0.5f, 12.0f, winWidthDip - tipW_dip - 12.0f);
    D2D1_RECT_F tipRect = D2D1::RectF(tipLeft, tipBottom - tipH, tipLeft + tipW_dip, tipBottom);

    GlassPalette tipPal = GetGlassPalette(2);
    DrawLiquidGlassPanel(d2dFactory, ctx, tipRect, 14.0f, tipPal, tAlpha, nullptr, nullptr, nullptr, 3);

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
            D2D1_COLOR_F triCol = tipPal.glassBottom;
            triCol.a *= tAlpha;
            ComPtr<ID2D1SolidColorBrush> triBrush;
            ctx->CreateSolidColorBrush(triCol, triBrush.GetAddressOf());
            if (triBrush) ctx->FillGeometry(triGeom.Get(), triBrush.Get());
        }
    }

    DrawTextWithShadow(ctx, tipW, fmtTip, tipRect,
                       D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * tAlpha), 0.35f);
}

} // namespace

LibraryWindow::~LibraryWindow() {
    Destroy();
}

bool LibraryWindow::Create(HINSTANCE hInst, RenderDevice& device, IconCache& icons, Callbacks callbacks) {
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
    wc.lpfnWndProc = LibraryWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIcon = hAppIconBig;
    wc.hIconSm = hAppIconSm;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kLibClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd_ = CreateWindowExW(
        exStyle,
        kLibClassName,
        L"GlazeDock App 资源库",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr,
        nullptr,
        hInst,
        this);
    if (!hwnd_) return false;

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    return true;
}

void LibraryWindow::Destroy() {
    StopAnimTimer();
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtSearch_.Reset();
    fmtCount_.Reset();
    fmtCardTitle_.Reset();
    fmtAppName_.Reset();
    fmtFolderHead_.Reset();
    fmtBadge_.Reset();
    fmtHint_.Reset();
    fmtTip_.Reset();
    surface_.Shutdown();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void LibraryWindow::SetConfig(const AppConfig* config) {
    config_ = config;
    if (visible_ && !runningOnlyMode_) {
        RebuildGroups();
        ComputeLayout();
        RequestRender();
    }
}

void LibraryWindow::SetRunningApps(const std::vector<AppEntry>& runningApps, const std::string& activeAppId) {
    bool same = (activeAppId_ == activeAppId && runningApps_.size() == runningApps.size());
    if (same) {
        for (size_t i = 0; i < runningApps_.size(); ++i) {
            if (runningApps_[i].id != runningApps[i].id ||
                runningApps_[i].needsBackingPlate != runningApps[i].needsBackingPlate) {
                same = false;
                break;
            }
        }
    }
    if (same) return;

    runningApps_ = runningApps;
    activeAppId_ = activeAppId;
    if (visible_ && runningOnlyMode_) {
        ComputeLayout();
        RequestRender();
    }
}

bool LibraryWindow::RecreateSurface() {
    if (!hwnd_ || !device_) return false;
    noiseBrush_.Reset();
    blurredBg_.Reset();
    fmtSearch_.Reset();
    fmtCount_.Reset();
    fmtCardTitle_.Reset();
    fmtAppName_.Reset();
    fmtFolderHead_.Reset();
    fmtBadge_.Reset();
    fmtHint_.Reset();
    fmtTip_.Reset();
    UINT w = visible_ ? std::max<UINT>(1, static_cast<UINT>(monitorRectPx_.right - monitorRectPx_.left)) : 1u;
    UINT h = visible_ ? std::max<UINT>(1, static_cast<UINT>(monitorRectPx_.bottom - monitorRectPx_.top)) : 1u;
    if (!surface_.Initialize(*device_, hwnd_, w, h, dpi_)) return false;
    if (visible_) {
        Show();
    }
    return true;
}

void LibraryWindow::Show(const RECT* originScreenRectPx, bool showWindow) {
    if (!hwnd_ || !device_ || !device_->IsValid()) return;

    POINT monPt{};
    if (originScreenRectPx && originScreenRectPx->right > originScreenRectPx->left) {
        monPt.x = (originScreenRectPx->left + originScreenRectPx->right) / 2;
        monPt.y = (originScreenRectPx->top + originScreenRectPx->bottom) / 2;
    } else {
        GetCursorPos(&monPt);
    }
    HMONITOR mon = MonitorFromPoint(monPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    monitorRectPx_ = mi.rcMonitor;

    UINT widthPx = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.right - monitorRectPx_.left));
    UINT heightPx = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.bottom - monitorRectPx_.top));

    SetWindowPos(hwnd_, nullptr,
                 monitorRectPx_.left, monitorRectPx_.top,
                 static_cast<int>(widthPx), static_cast<int>(heightPx),
                 SWP_NOZORDER | SWP_NOACTIVATE);

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    float scale = dpi_ / 96.0f;
    winWidthDip_ = static_cast<float>(widthPx) / scale;
    winHeightDip_ = static_cast<float>(heightPx) / scale;

    if (originScreenRectPx &&
        originScreenRectPx->right > originScreenRectPx->left &&
        originScreenRectPx->bottom > originScreenRectPx->top) {
        libraryOriginRect_ = D2D1::RectF(
            static_cast<float>(originScreenRectPx->left - monitorRectPx_.left) / scale,
            static_cast<float>(originScreenRectPx->top - monitorRectPx_.top) / scale,
            static_cast<float>(originScreenRectPx->right - monitorRectPx_.left) / scale,
            static_cast<float>(originScreenRectPx->bottom - monitorRectPx_.top) / scale);
    } else {
        libraryOriginRect_ = D2D1::RectF(winWidthDip_ * 0.5f - 30.0f, winHeightDip_ - 96.0f,
                                         winWidthDip_ * 0.5f + 30.0f, winHeightDip_ - 36.0f);
    }

    if (!surface_.D2DContext()) {
        if (!surface_.Initialize(*device_, hwnd_, widthPx, heightPx, dpi_)) return;
    } else {
        surface_.Resize(widthPx, heightPx, dpi_);
    }

    if (ID2D1DeviceContext* ctx = surface_.D2DContext()) {
        blurredBg_.Reset();
        ComPtr<ID2D1Bitmap1> rawBg = CaptureScreenOrWallpaperBitmap(ctx, device_->WicFactory(), monitorRectPx_);
        if (rawBg) {
            blurredBg_ = CreateBlurredBitmap(ctx, rawBg.Get(), 14.5f, 1.48f);
        }
        if (!noiseBrush_) {
            noiseBrush_ = CreateNoiseBrush(ctx, 0.016f);
        }
    }

    searchQueryW_.clear();
    imeCompW_.clear();
    scrollY_ = 0.0f;
    targetScrollY_ = 0.0f;
    runningOnlyMode_ = false;
    expandedGroupIdx_ = -1;
    folderClosing_ = false;
    folderAnim_ = 0.0f;
    folderVel_ = 0.0f;
    targetFolderAnim_ = 0.0f;
    folderOriginRect_ = D2D1_RECT_F{};
    hoveredZoneIdx_ = -1;
    pressedZoneIdx_ = -1;
    selectedIdx_ = 0;
    hoverAnim_ = 0.0f;
    pressAnim_ = 0.0f;
    clickRipplePhase_ = 0.0f;
    launchAnimating_ = false;
    launchDispatched_ = false;
    launchAnimPhase_ = 0.0f;
    pendingLaunchAppId_.clear();
    searchFocused_ = true;

    RebuildGroups();
    ComputeLayout();

    visible_ = true;
    hiding_ = false;
    lButtonDownInside_ = false;
    showTickMs_ = GetTickCount64();
    fadeAlpha_ = showWindow ? 0.04f : 1.0f;
    targetFadeAlpha_ = 1.0f;
    openAnim_ = showWindow ? 0.02f : 1.0f;
    openVel_ = showWindow ? 2.4f : 0.0f;

    if (callbacks_.onVisibilityChanged) {
        callbacks_.onVisibilityChanged(true, false);
    }
    if (showWindow) {
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        UpdateImePosition();
        StartAnimTimer();
    }
}

void LibraryWindow::ShowRunningApps(const RECT& originScreenRectPx, bool showWindow) {
    if (!hwnd_ || !device_ || !device_->IsValid()) return;

    POINT monPt{
        (originScreenRectPx.left + originScreenRectPx.right) / 2,
        (originScreenRectPx.top + originScreenRectPx.bottom) / 2
    };
    if (originScreenRectPx.right <= originScreenRectPx.left) {
        GetCursorPos(&monPt);
    }
    HMONITOR mon = MonitorFromPoint(monPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    monitorRectPx_ = mi.rcMonitor;

    UINT widthPx = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.right - monitorRectPx_.left));
    UINT heightPx = static_cast<UINT>(std::max<LONG>(1, monitorRectPx_.bottom - monitorRectPx_.top));

    SetWindowPos(hwnd_, nullptr,
                 monitorRectPx_.left, monitorRectPx_.top,
                 static_cast<int>(widthPx), static_cast<int>(heightPx),
                 SWP_NOZORDER | SWP_NOACTIVATE);

    UINT dpiInt = GetDpiForWindow(hwnd_);
    dpi_ = dpiInt > 0 ? static_cast<float>(dpiInt) : 96.0f;
    float scale = dpi_ / 96.0f;
    winWidthDip_ = static_cast<float>(widthPx) / scale;
    winHeightDip_ = static_cast<float>(heightPx) / scale;

    if (!surface_.D2DContext()) {
        if (!surface_.Initialize(*device_, hwnd_, widthPx, heightPx, dpi_)) return;
    } else {
        surface_.Resize(widthPx, heightPx, dpi_);
    }

    if (ID2D1DeviceContext* ctx = surface_.D2DContext()) {
        blurredBg_.Reset();
        ComPtr<ID2D1Bitmap1> rawBg = CaptureScreenOrWallpaperBitmap(ctx, device_->WicFactory(), monitorRectPx_);
        if (rawBg) {
            blurredBg_ = CreateBlurredBitmap(ctx, rawBg.Get(), 13.5f, 1.48f);
        }
        if (!noiseBrush_) {
            noiseBrush_ = CreateNoiseBrush(ctx, 0.016f);
        }
    }

    searchQueryW_.clear();
    imeCompW_.clear();
    scrollY_ = 0.0f;
    targetScrollY_ = 0.0f;
    runningOnlyMode_ = true;
    expandedGroupIdx_ = -1;
    folderClosing_ = false;
    folderAnim_ = showWindow ? 0.02f : 1.0f;
    folderVel_ = showWindow ? 3.2f : 0.0f;
    targetFolderAnim_ = 1.0f;
    folderScrollY_ = 0.0f;
    targetFolderScrollY_ = 0.0f;

    if (originScreenRectPx.right > originScreenRectPx.left &&
        originScreenRectPx.bottom > originScreenRectPx.top) {
        folderOriginRect_ = D2D1::RectF(
            static_cast<float>(originScreenRectPx.left - monitorRectPx_.left) / scale,
            static_cast<float>(originScreenRectPx.top - monitorRectPx_.top) / scale,
            static_cast<float>(originScreenRectPx.right - monitorRectPx_.left) / scale,
            static_cast<float>(originScreenRectPx.bottom - monitorRectPx_.top) / scale);
        folderOriginCornerRad_ = 16.0f;
    } else {
        folderOriginRect_ = D2D1_RECT_F{};
        folderOriginCornerRad_ = 16.0f;
    }

    hoveredZoneIdx_ = -1;
    pressedZoneIdx_ = -1;
    selectedIdx_ = 0;
    hoverAnim_ = 0.0f;
    pressAnim_ = 0.0f;
    clickRipplePhase_ = 0.0f;
    launchAnimating_ = false;
    launchDispatched_ = false;
    launchAnimPhase_ = 0.0f;
    pendingLaunchAppId_.clear();
    searchFocused_ = false;

    ComputeLayout();

    visible_ = true;
    hiding_ = false;
    lButtonDownInside_ = false;
    showTickMs_ = GetTickCount64();
    fadeAlpha_ = showWindow ? 0.08f : 1.0f;
    targetFadeAlpha_ = 1.0f;
    openAnim_ = showWindow ? 0.04f : 1.0f;
    openVel_ = showWindow ? 2.6f : 0.0f;

    if (callbacks_.onVisibilityChanged) {
        callbacks_.onVisibilityChanged(false, true);
    }
    if (showWindow) {
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        StartAnimTimer();
    }
}

void LibraryWindow::YieldBelowWindow(HWND overlayHwnd) {
    if (!hwnd_ || !visible_) return;
    if (overlayHwnd != nullptr && IsWindow(overlayHwnd)) {
        SetWindowPos(hwnd_, overlayHwnd, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void LibraryWindow::Hide() {
    if ((!visible_ && !hiding_) || hiding_) return;
    hiding_ = true;
    launchAnimating_ = false;
    if (runningOnlyMode_) {
        folderClosing_ = true;
        targetFolderAnim_ = 0.0f;
    }
    targetFadeAlpha_ = 0.0f;
    if (callbacks_.onVisibilityChanged) {
        callbacks_.onVisibilityChanged(false, false);
    }
    StartAnimTimer();
}

bool LibraryWindow::RenderFrameForTest() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return false;
    Render();
    return true;
}

void LibraryWindow::Toggle(const RECT* originScreenRectPx) {
    if (visible_ && !hiding_ && !runningOnlyMode_) {
        Hide();
    } else {
        Show(originScreenRectPx, true);
    }
}

void LibraryWindow::ToggleRunningApps(const RECT& originScreenRectPx) {
    if (visible_ && !hiding_ && runningOnlyMode_) {
        Hide();
    } else {
        ShowRunningApps(originScreenRectPx, true);
    }
}

void LibraryWindow::RebuildGroups() {
    groups_.clear();
    searchResults_.clear();
    if (!config_) return;

    std::vector<const AppEntry*> visibleApps;
    for (const auto& a : config_->apps) {
        if (!a.hidden) visibleApps.push_back(&a);
    }

    if (!searchQueryW_.empty() || !imeCompW_.empty()) {
        std::wstring query = ToLowerWide(searchQueryW_ + imeCompW_);
        std::string queryUtf8 = WideToUtf8(query);
        for (const AppEntry* a : visibleApps) {
            std::string nameLow = ToLowerUtf8(a->name);
            std::wstring exeName = std::filesystem::path(Utf8ToWide(a->targetPath)).filename().wstring();
            std::string exeLow = WideToUtf8(ToLowerWide(exeName));
            if (nameLow.find(queryUtf8) != std::string::npos ||
                exeLow.find(queryUtf8) != std::string::npos) {
                searchResults_.push_back(a);
            }
        }
        return;
    }

    // 1. 建议（按启动频次与最近使用时间排序）
    {
        CategoryGroup g;
        g.name = "建议";
        std::vector<const AppEntry*> sorted = visibleApps;
        std::stable_sort(sorted.begin(), sorted.end(), [](const AppEntry* a, const AppEntry* b) {
            if (a->launchCount != b->launchCount) return a->launchCount > b->launchCount;
            if (a->lastLaunchTime != b->lastLaunchTime) return a->lastLaunchTime > b->lastLaunchTime;
            return ToLowerUtf8(a->name) < ToLowerUtf8(b->name);
        });
        for (size_t i = 0; i < sorted.size() && i < 12; ++i) {
            g.apps.push_back(sorted[i]);
        }
        if (!g.apps.empty()) groups_.push_back(std::move(g));
    }

    // 2. 最近添加
    {
        CategoryGroup g;
        g.name = "最近添加";
        std::vector<const AppEntry*> sorted = visibleApps;
        std::stable_sort(sorted.begin(), sorted.end(), [](const AppEntry* a, const AppEntry* b) {
            if (a->createdTime != b->createdTime) return a->createdTime > b->createdTime;
            return ToLowerUtf8(a->name) < ToLowerUtf8(b->name);
        });
        for (size_t i = 0; i < sorted.size() && i < 12; ++i) {
            g.apps.push_back(sorted[i]);
        }
        if (!g.apps.empty()) groups_.push_back(std::move(g));
    }

    // 3. 固定分类
    for (const auto& cat : GetMutableCategories()) {
        CategoryGroup g;
        g.name = cat;
        for (const AppEntry* a : visibleApps) {
            if (a->category == cat) {
                g.apps.push_back(a);
            }
        }
        if (!g.apps.empty()) {
            groups_.push_back(std::move(g));
        }
    }
}

void LibraryWindow::ComputeLayout() {
    hitZones_.clear();

    if (runningOnlyMode_) {
        // 将「正在运行」叠层浮窗自然锚定于 Dock 正上方偏中下区，显著缩短形变飞行轨迹
        float panelW = std::min(760.0f, winWidthDip_ - 96.0f);
        float panelH = std::min(510.0f, winHeightDip_ - 170.0f);
        float originCx = (folderOriginRect_.right > folderOriginRect_.left)
            ? (folderOriginRect_.left + folderOriginRect_.right) * 0.5f
            : (winWidthDip_ * 0.5f);
        float px = std::clamp(originCx - panelW * 0.5f, 36.0f, std::max(36.0f, winWidthDip_ - panelW - 36.0f));
        // 若接近屏幕中心则直接居中更规整，同时保持底部与 Dock 上缘约 118 DIP 舒适间距
        if (std::abs(originCx - winWidthDip_ * 0.5f) < 220.0f) {
            px = (winWidthDip_ - panelW) * 0.5f;
        }
        float py = std::clamp(winHeightDip_ - panelH - 118.0f, 52.0f, std::max(52.0f, (winHeightDip_ - panelH) * 0.5f));
        folderPanelRect_ = D2D1::RectF(px, py, px + panelW, py + panelH);
        folderCloseRect_ = D2D1::RectF(folderPanelRect_.right - 52.0f, py + 23.0f,
                                       folderPanelRect_.right - 26.0f, py + 49.0f);

        int fCols = std::max(3, static_cast<int>((panelW - 72.0f) / 132.0f));
        lastGridCols_ = fCols;
        float cellW = 116.0f;
        float cellH = 112.0f;
        float fGapX = (panelW - 72.0f - fCols * cellW) / std::max(1, fCols - 1);
        float fGapY = 18.0f;

        int fRows = static_cast<int>((runningApps_.size() + fCols - 1) / fCols);
        float innerH = fRows * cellH + std::max(0, fRows - 1) * fGapY;
        float viewH = panelH - 96.0f;
        folderMaxScrollY_ = std::max(0.0f, innerH - viewH);
        folderScrollY_ = std::clamp(folderScrollY_, 0.0f, folderMaxScrollY_);
        targetFolderScrollY_ = std::clamp(targetFolderScrollY_, 0.0f, folderMaxScrollY_);

        float listStartX = px + 36.0f;
        float listStartY = py + 74.0f;
        for (size_t i = 0; i < runningApps_.size(); ++i) {
            int r = static_cast<int>(i / fCols);
            int c = static_cast<int>(i % fCols);
            float ax = listStartX + c * (cellW + fGapX);
            float ay = listStartY + r * (cellH + fGapY) - folderScrollY_;
            HitZone hz;
            hz.kind = HitZone::Kind::FolderApp;
            hz.rect = D2D1::RectF(ax + (cellW - 70.0f) * 0.5f, ay + 4.0f,
                                  ax + (cellW + 70.0f) * 0.5f, ay + 74.0f);
            hz.app = &runningApps_[i];
            hz.groupIndex = -1;
            hitZones_.push_back(hz);
        }
        return;
    }

    // 顶部居中加宽液态玻璃胶囊搜索框
    float searchW = std::min(380.0f, winWidthDip_ - 80.0f);
    float searchH = 44.0f;
    float searchX = (winWidthDip_ - searchW) * 0.5f;
    float searchY = 42.0f;
    searchBoxRect_ = D2D1::RectF(searchX, searchY, searchX + searchW, searchY + searchH);
    searchClearRect_ = D2D1::RectF(searchBoxRect_.right - 34.0f, searchBoxRect_.top + 10.0f,
                                   searchBoxRect_.right - 10.0f, searchBoxRect_.bottom - 10.0f);

    float contentTop = searchBoxRect_.bottom + 34.0f;
    float footerReserve = 58.0f;

    if (!searchQueryW_.empty() || !imeCompW_.empty()) {
        int cols = std::max(3, std::min(6, static_cast<int>((winWidthDip_ - 160.0f) / 140.0f)));
        lastGridCols_ = cols;
        float cellW = 128.0f;
        float cellH = 124.0f;
        float gapX = 24.0f;
        float gapY = 24.0f;
        float totalW = cols * cellW + (cols - 1) * gapX;
        float startX = (winWidthDip_ - totalW) * 0.5f;

        int rows = static_cast<int>((searchResults_.size() + cols - 1) / cols);
        float totalH = rows * cellH + std::max(0, rows - 1) * gapY;
        maxScrollY_ = std::max(0.0f, totalH - (winHeightDip_ - contentTop - footerReserve));
        scrollY_ = std::clamp(scrollY_, 0.0f, maxScrollY_);
        targetScrollY_ = std::clamp(targetScrollY_, 0.0f, maxScrollY_);

        for (size_t i = 0; i < searchResults_.size(); ++i) {
            int r = static_cast<int>(i / cols);
            int c = static_cast<int>(i % cols);
            float x = startX + c * (cellW + gapX);
            float y = contentTop + r * (cellH + gapY) - scrollY_;
            D2D1_RECT_F iconRect = D2D1::RectF(x + (cellW - 74.0f) * 0.5f, y + 6.0f,
                                               x + (cellW + 74.0f) * 0.5f, y + 80.0f);
            HitZone hz;
            hz.kind = HitZone::Kind::SearchApp;
            hz.rect = iconRect;
            hz.app = searchResults_[i];
            hitZones_.push_back(hz);
        }
        return;
    }

    int cols = 4;
    if (winWidthDip_ < 920.0f) cols = 2;
    else if (winWidthDip_ < 1180.0f) cols = 3;

    float cardSize = 188.0f;
    float gapX = 36.0f;
    float gapY = 54.0f;
    float totalW = cols * cardSize + (cols - 1) * gapX;
    float startX = (winWidthDip_ - totalW) * 0.5f;

    int rows = static_cast<int>((groups_.size() + cols - 1) / cols);
    float totalH = rows * (cardSize + 34.0f) + std::max(0, rows - 1) * (gapY - 34.0f);
    maxScrollY_ = std::max(0.0f, totalH - (winHeightDip_ - contentTop - footerReserve));
    scrollY_ = std::clamp(scrollY_, 0.0f, maxScrollY_);
    targetScrollY_ = std::clamp(targetScrollY_, 0.0f, maxScrollY_);

    for (size_t gi = 0; gi < groups_.size(); ++gi) {
        int r = static_cast<int>(gi / cols);
        int c = static_cast<int>(gi % cols);
        float cx = startX + c * (cardSize + gapX);
        float cy = contentTop + r * (cardSize + gapY) - scrollY_;

        auto& grp = groups_[gi];
        grp.cardRect = D2D1::RectF(cx, cy, cx + cardSize, cy + cardSize);
        grp.labelRect = D2D1::RectF(cx - 10.0f, cy + cardSize + 8.0f,
                                    cx + cardSize + 10.0f, cy + cardSize + 30.0f);

        float pad = 16.0f;
        float slotGap = 12.0f;
        float slotSize = (cardSize - pad * 2.0f - slotGap) * 0.5f;
        bool hasSubGrid = grp.apps.size() > 4;

        if (expandedGroupIdx_ < 0) {
            size_t largeCount = hasSubGrid ? 3 : std::min<size_t>(4, grp.apps.size());
            for (size_t k = 0; k < largeCount; ++k) {
                int sr = static_cast<int>(k / 2);
                int sc = static_cast<int>(k % 2);
                float sx = cx + pad + sc * (slotSize + slotGap);
                float sy = cy + pad + sr * (slotSize + slotGap);
                HitZone hz;
                hz.kind = HitZone::Kind::LargeApp;
                hz.rect = D2D1::RectF(sx, sy, sx + slotSize, sy + slotSize);
                hz.app = grp.apps[k];
                hz.groupIndex = static_cast<int>(gi);
                hitZones_.push_back(hz);
            }
            if (hasSubGrid) {
                float sx = cx + pad + (slotSize + slotGap);
                float sy = cy + pad + (slotSize + slotGap);
                HitZone hz;
                hz.kind = HitZone::Kind::SubFolderGrid;
                hz.rect = D2D1::RectF(sx, sy, sx + slotSize, sy + slotSize);
                hz.groupIndex = static_cast<int>(gi);
                hitZones_.push_back(hz);
            }
        }
    }

    if (expandedGroupIdx_ >= 0 && expandedGroupIdx_ < static_cast<int>(groups_.size())) {
        const auto& grp = groups_[static_cast<size_t>(expandedGroupIdx_)];
        float panelW = std::min(760.0f, winWidthDip_ - 96.0f);
        float panelH = std::min(550.0f, winHeightDip_ - 160.0f);
        float px = (winWidthDip_ - panelW) * 0.5f;
        float py = (winHeightDip_ - panelH) * 0.5f + 16.0f;
        folderPanelRect_ = D2D1::RectF(px, py, px + panelW, py + panelH);
        folderCloseRect_ = D2D1::RectF(folderPanelRect_.right - 52.0f, py + 23.0f,
                                       folderPanelRect_.right - 26.0f, py + 49.0f);

        int fCols = std::max(3, static_cast<int>((panelW - 72.0f) / 132.0f));
        lastGridCols_ = fCols;
        float cellW = 116.0f;
        float cellH = 112.0f;
        float fGapX = (panelW - 72.0f - fCols * cellW) / std::max(1, fCols - 1);
        float fGapY = 18.0f;

        int fRows = static_cast<int>((grp.apps.size() + fCols - 1) / fCols);
        float innerH = fRows * cellH + std::max(0, fRows - 1) * fGapY;
        float viewH = panelH - 96.0f;
        folderMaxScrollY_ = std::max(0.0f, innerH - viewH);
        folderScrollY_ = std::clamp(folderScrollY_, 0.0f, folderMaxScrollY_);
        targetFolderScrollY_ = std::clamp(targetFolderScrollY_, 0.0f, folderMaxScrollY_);

        float listStartX = px + 36.0f;
        float listStartY = py + 74.0f;
        for (size_t i = 0; i < grp.apps.size(); ++i) {
            int r = static_cast<int>(i / fCols);
            int c = static_cast<int>(i % fCols);
            float ax = listStartX + c * (cellW + fGapX);
            float ay = listStartY + r * (cellH + fGapY) - folderScrollY_;
            HitZone hz;
            hz.kind = HitZone::Kind::FolderApp;
            hz.rect = D2D1::RectF(ax + (cellW - 70.0f) * 0.5f, ay + 4.0f,
                                  ax + (cellW + 70.0f) * 0.5f, ay + 74.0f);
            hz.app = grp.apps[i];
            hz.groupIndex = expandedGroupIdx_;
            hitZones_.push_back(hz);
        }
    }
}

void LibraryWindow::UpdateImePosition() {
    if (!hwnd_) return;
    HIMC himc = ImmGetContext(hwnd_);
    if (!himc) return;

    float scale = dpi_ / 96.0f;
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = static_cast<LONG>((searchBoxRect_.left + 46.0f) * scale);
    cf.ptCurrentPos.y = static_cast<LONG>((searchBoxRect_.bottom + 6.0f) * scale);
    ImmSetCompositionWindow(himc, &cf);

    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos = cf.ptCurrentPos;
    ImmSetCandidateWindow(himc, &cand);

    ImmReleaseContext(hwnd_, himc);
}

void LibraryWindow::EnsureCachedResources() {
    if (!device_ || !device_->DWriteFactory()) return;
    IDWriteFactory* dw = device_->DWriteFactory();
    if (!fmtSearch_) {
        fmtSearch_ = CreateTextFormat(dw, 15.0f, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_TEXT_ALIGNMENT_LEADING,
                                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (!fmtCount_) fmtCount_ = CreateTextFormat(dw, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    if (!fmtCardTitle_) fmtCardTitle_ = CreateTextFormat(dw, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    if (!fmtAppName_) fmtAppName_ = CreateTextFormat(dw, 13.0f);
    if (!fmtFolderHead_) fmtFolderHead_ = CreateTextFormat(dw, 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (!fmtBadge_) fmtBadge_ = CreateTextFormat(dw, 12.0f);
    if (!fmtHint_) fmtHint_ = CreateTextFormat(dw, 11.5f);
    if (!fmtTip_) fmtTip_ = CreateTextFormat(dw, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM);
}

void LibraryWindow::DrawSearchIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect, float alpha) {
    ComPtr<ID2D1SolidColorBrush> brush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f * alpha), brush.GetAddressOf());
    if (!brush) return;

    float cx = rect.left + (rect.right - rect.left) * 0.43f;
    float cy = rect.top + (rect.bottom - rect.top) * 0.43f;
    float r = (rect.right - rect.left) * 0.30f;
    ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush.Get(), 1.6f);
    ctx->DrawLine(D2D1::Point2F(cx + r * 0.72f, cy + r * 0.72f),
                  D2D1::Point2F(rect.right - 2.0f, rect.bottom - 2.0f),
                  brush.Get(), 1.8f);
}

void LibraryWindow::DrawScrollbar(ID2D1DeviceContext* ctx, float rightX, float topY, float viewH,
                                  float scrollY, float maxScrollY, float alpha) {
    if (maxScrollY <= 1.0f || viewH <= 40.0f) return;
    float thumbH = std::max(36.0f, viewH * (viewH / (viewH + maxScrollY)));
    float ratio = std::clamp(scrollY / maxScrollY, 0.0f, 1.0f);
    float thumbY = topY + ratio * (viewH - thumbH);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(rightX - 4.0f, thumbY, rightX, thumbY + thumbH), 2.0f, 2.0f);
    ComPtr<ID2D1SolidColorBrush> barBrush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f * alpha), barBrush.GetAddressOf());
    if (barBrush) ctx->FillRoundedRectangle(rr, barBrush.Get());
}

void LibraryWindow::DrawSearchBar(ID2D1DeviceContext* ctx, float alpha) {
    float openEase = hiding_ ? EaseOutCubic(openAnim_) : EaseOutBack(openAnim_);
    float barScale = (openAnim_ < 0.999f || hiding_) ? (0.92f + 0.08f * openEase) : 1.0f;
    float barOffsetY = (openAnim_ < 0.999f || hiding_) ? ((1.0f - openEase) * -22.0f) : 0.0f;
    if (std::abs(barScale - 1.0f) > 0.001f || std::abs(barOffsetY) > 0.1f) {
        float bcx = (searchBoxRect_.left + searchBoxRect_.right) * 0.5f;
        float bcy = (searchBoxRect_.top + searchBoxRect_.bottom) * 0.5f;
        ctx->SetTransform(
            D2D1::Matrix3x2F::Scale(barScale, barScale, D2D1::Point2F(bcx, bcy)) *
            D2D1::Matrix3x2F::Translation(0.0f, barOffsetY));
    }

    GlassPalette pal = GetGlassPalette(2);
    pal.glassTop.a *= 0.75f;
    pal.glassBottom.a *= 0.75f;
    DrawLiquidGlassPanel(device_->D2DFactory(), ctx, searchBoxRect_, 22.0f, pal, alpha, nullptr, nullptr, nullptr, 3);

    bool isEmpty = searchQueryW_.empty() && imeCompW_.empty();
    std::wstring displayText = isEmpty ? L"App 资源库" : (searchQueryW_ + imeCompW_);

    IDWriteTextFormat* fmt = fmtSearch_.Get();
    if (!fmt) return;

    ComPtr<IDWriteTextLayout> layout;
    float maxTextW = (searchBoxRect_.right - searchBoxRect_.left) - (isEmpty ? 64.0f : 112.0f);
    if (FAILED(device_->DWriteFactory()->CreateTextLayout(
            displayText.c_str(), static_cast<UINT32>(displayText.size()),
            fmt, maxTextW, 30.0f, layout.GetAddressOf())) || !layout) {
        return;
    }

    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);

    float iconSize = 15.0f;
    float gap = 9.0f;
    float groupW = iconSize + gap + tm.width;
    float startX = isEmpty
        ? (searchBoxRect_.left + (searchBoxRect_.right - searchBoxRect_.left - groupW) * 0.5f)
        : (searchBoxRect_.left + 18.0f);
    float midY = (searchBoxRect_.top + searchBoxRect_.bottom) * 0.5f;

    DrawSearchIcon(ctx, D2D1::RectF(startX, midY - iconSize * 0.5f, startX + iconSize, midY + iconSize * 0.5f), alpha);

    if (!isEmpty && !imeCompW_.empty()) {
        DWRITE_TEXT_RANGE compRange{
            static_cast<UINT32>(searchQueryW_.size()),
            static_cast<UINT32>(imeCompW_.size())
        };
        layout->SetUnderline(TRUE, compRange);
    }

    ComPtr<ID2D1SolidColorBrush> textBrush;
    ctx->CreateSolidColorBrush(
        D2D1::ColorF(1.0f, 1.0f, 1.0f, (isEmpty ? 0.72f : 0.96f) * alpha),
        textBrush.GetAddressOf());
    if (textBrush) {
        ctx->DrawTextLayout(D2D1::Point2F(startX + iconSize + gap, midY - 15.0f), layout.Get(), textBrush.Get());
    }

    // 聚焦时绘制静态细腻圆角竖线输入光标（不启用闪烁计时器，保持零空闲能耗）
    if (searchFocused_) {
        float caretX = isEmpty
            ? (startX + iconSize + gap - 3.0f)
            : std::min(searchClearRect_.left - 70.0f, startX + iconSize + gap + tm.width + 2.5f);
        ComPtr<ID2D1SolidColorBrush> caretBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.84f * alpha), caretBrush.GetAddressOf());
        if (caretBrush) {
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(caretX, midY - 9.0f, caretX + 1.6f, midY + 9.0f), 0.8f, 0.8f),
                caretBrush.Get());
        }
    }

    // 有查询输入时，右侧显示精致的一键清空按钮与匹配数目
    if (!isEmpty) {
        float cCx = (searchClearRect_.left + searchClearRect_.right) * 0.5f;
        float cCy = (searchClearRect_.top + searchClearRect_.bottom) * 0.5f;
        ComPtr<ID2D1SolidColorBrush> cBg;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha), cBg.GetAddressOf());
        if (cBg) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cCx, cCy), 9.5f, 9.5f), cBg.Get());

        ComPtr<ID2D1SolidColorBrush> xBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * alpha), xBrush.GetAddressOf());
        if (xBrush) {
            ctx->DrawLine(D2D1::Point2F(cCx - 3.5f, cCy - 3.5f), D2D1::Point2F(cCx + 3.5f, cCy + 3.5f), xBrush.Get(), 1.4f);
            ctx->DrawLine(D2D1::Point2F(cCx + 3.5f, cCy - 3.5f), D2D1::Point2F(cCx - 3.5f, cCy + 3.5f), xBrush.Get(), 1.4f);
        }

        wchar_t cntBuf[32];
        std::swprintf(cntBuf, 32, L"%zu 项", searchResults_.size());
        if (fmtCount_) {
            DrawTextWithShadow(ctx, cntBuf, fmtCount_.Get(),
                               D2D1::RectF(searchClearRect_.left - 62.0f, searchBoxRect_.top,
                                           searchClearRect_.left - 8.0f, searchBoxRect_.bottom),
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.58f * alpha), 0.25f);
        }
    }
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
}

void LibraryWindow::DrawCategoryGrid(ID2D1DeviceContext* ctx, float alpha) {
    ID2D1Factory1* d2dFactory = device_->D2DFactory();
    float gridTop = searchBoxRect_.bottom + 20.0f;
    float gridBottom = winHeightDip_ - 44.0f;
    ctx->PushAxisAlignedClip(D2D1::RectF(0.0f, gridTop, winWidthDip_, gridBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    IDWriteTextFormat* titleFmt = fmtCardTitle_.Get();
    GlassPalette cardPal = GetGlassPalette(1);

    // 展开大文件夹时让底层网格柔和后退微缩（增强景深层感）
    float bgFolderDepth = (expandedGroupIdx_ >= 0) ? EaseOutCubic(folderAnim_) : 0.0f;
    float bgScale = 1.0f - 0.04f * bgFolderDepth;
    float gridBaseAlpha = alpha * (1.0f - 0.28f * bgFolderDepth);
    float gridCx = winWidthDip_ * 0.5f;
    float gridCy = (gridTop + gridBottom) * 0.5f;
    D2D1::Matrix3x2F bgDepthMat = (bgScale < 0.999f)
        ? D2D1::Matrix3x2F::Scale(bgScale, bgScale, D2D1::Point2F(gridCx, gridCy))
        : D2D1::Matrix3x2F::Identity();

    // 预索引每个热区对应的悬停与按压状态
    const HitZone* hoveredHz = (hoveredZoneIdx_ >= 0 && hoveredZoneIdx_ < static_cast<int>(hitZones_.size()))
        ? &hitZones_[static_cast<size_t>(hoveredZoneIdx_)]
        : nullptr;
    const HitZone* pressedHz = (pressedZoneIdx_ >= 0 && pressedZoneIdx_ < static_cast<int>(hitZones_.size()))
        ? &hitZones_[static_cast<size_t>(pressedZoneIdx_)]
        : nullptr;

    // 按到 Dock 原点的波纹辐射顺序错峰升起，让资源库卡片呈现与 Dock 图标呼应的连续流体动效
    float originCx = (libraryOriginRect_.right > libraryOriginRect_.left)
        ? (libraryOriginRect_.left + libraryOriginRect_.right) * 0.5f
        : (winWidthDip_ * 0.5f);
    float originCy = (libraryOriginRect_.bottom > libraryOriginRect_.top)
        ? (libraryOriginRect_.top + libraryOriginRect_.bottom) * 0.5f
        : (winHeightDip_ - 60.0f);

    for (size_t gi = 0; gi < groups_.size(); ++gi) {
        const auto& grp = groups_[gi];
        if (grp.labelRect.bottom < gridTop || grp.cardRect.top > gridBottom) continue;

        float cardCx = (grp.cardRect.left + grp.cardRect.right) * 0.5f;
        float cardCy = (grp.cardRect.top + grp.cardRect.bottom) * 0.5f;
        float distNorm = std::clamp(std::hypot(cardCx - originCx, cardCy - originCy) / 1100.0f, 0.0f, 1.0f);
        float delay = std::min(0.24f, distNorm * 0.22f);
        float openClamped = std::clamp(openAnim_, 0.0f, 1.0f);
        float cardT = hiding_
            ? openClamped
            : ((openAnim_ >= 0.999f && std::abs(openVel_) <= 0.01f) ? 1.0f : std::clamp((openAnim_ - delay) / (1.0f - delay), 0.0f, 1.0f));
        float cardEase = (cardT >= 0.999f && openAnim_ <= 1.001f) ? 1.0f : cardT;
        float cardAlpha = gridBaseAlpha * std::clamp(cardT * 1.55f, 0.0f, 1.0f);
        if (cardAlpha <= 0.01f) continue;

        float launchGlobalShrink = launchAnimating_ ? (1.0f - 0.04f * EaseOutCubic(launchAnimPhase_)) : 1.0f;
        float cardScale = ((std::abs(cardEase - 1.0f) <= 0.002f) ? 1.0f : (0.82f + 0.18f * cardEase)) * launchGlobalShrink;
        float pullT = (std::abs(cardEase - 1.0f) <= 0.002f) ? 0.0f : (1.0f - cardEase);
        float cardOffX = (originCx - cardCx) * 0.06f * pullT;
        float cardOffY = pullT * 34.0f;
        if (std::abs(cardScale - 1.0f) > 0.001f || std::abs(cardOffX) > 0.1f || std::abs(cardOffY) > 0.1f) {
            ctx->SetTransform(
                D2D1::Matrix3x2F::Scale(cardScale, cardScale, D2D1::Point2F(cardCx, cardCy)) *
                D2D1::Matrix3x2F::Translation(cardOffX, cardOffY) *
                bgDepthMat);
        } else {
            ctx->SetTransform(bgDepthMat);
        }

        DrawLiquidGlassPanel(
            d2dFactory, ctx, grp.cardRect, 34.0f, cardPal, cardAlpha,
            nullptr, nullptr, noiseBrush_.Get(), 3);

        float cardW = grp.cardRect.right - grp.cardRect.left;
        float pad = 16.0f;
        float slotGap = 12.0f;
        float slotSize = (cardW - pad * 2.0f - slotGap) * 0.5f;
        bool hasSubGrid = grp.apps.size() > 4;
        size_t largeCount = hasSubGrid ? 3 : std::min<size_t>(4, grp.apps.size());

        for (size_t k = 0; k < largeCount; ++k) {
            int sr = static_cast<int>(k / 2);
            int sc = static_cast<int>(k % 2);
            float sx = grp.cardRect.left + pad + sc * (slotSize + slotGap);
            float sy = grp.cardRect.top + pad + sr * (slotSize + slotGap);
            D2D1_RECT_F r = D2D1::RectF(sx, sy, sx + slotSize, sy + slotSize);
            const AppEntry* app = grp.apps[k];

            bool isLaunching = (launchAnimating_ && !pendingLaunchAppId_.empty() && app->id == pendingLaunchAppId_);
            bool isHov = (hoveredHz && hoveredHz->kind == HitZone::Kind::LargeApp &&
                          hoveredHz->groupIndex == static_cast<int>(gi) && hoveredHz->app == app);
            bool isPressed = (pressedHz && pressedHz->kind == HitZone::Kind::LargeApp &&
                              pressedHz->groupIndex == static_cast<int>(gi) && pressedHz->app == app);
            if (isLaunching) {
                float lp = std::min(1.0f, launchAnimPhase_ / 0.55f);
                float grow = 9.0f * std::sin(lp * kPi) + 4.5f * EaseOutCubic(lp);
                r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
            } else if (isPressed) {
                float shrink = 5.0f * pressAnim_;
                r.left += shrink; r.top += shrink; r.right -= shrink; r.bottom -= shrink;
            } else if (isHov) {
                float grow = 3.2f * hoverAnim_;
                r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
            }
            float iconRad = (r.right - r.left) * 0.25f;
            ID2D1Bitmap1* bmp = icons_->GetBitmap(*app, ctx, device_->WicFactory());
            DrawSquircleIcon(d2dFactory, ctx, bmp, r, iconRad,
                             app->needsBackingPlate, cardAlpha,
                             isLaunching ? 1.4f : ((isHov && !isPressed) ? (0.9f * hoverAnim_) : 0.1f));
            if (isPressed && pressAnim_ > 0.01f) {
                ComPtr<ID2D1SolidColorBrush> pressMask;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * pressAnim_ * cardAlpha), pressMask.GetAddressOf());
                if (pressMask) ctx->FillRoundedRectangle(D2D1::RoundedRect(r, iconRad, iconRad), pressMask.Get());
            }
        }

        if (hasSubGrid) {
            float baseX = grp.cardRect.left + pad + (slotSize + slotGap);
            float baseY = grp.cardRect.top + pad + (slotSize + slotGap);
            D2D1_RECT_F subBox = D2D1::RectF(baseX - 3.0f, baseY - 3.0f, baseX + slotSize + 3.0f, baseY + slotSize + 3.0f);
            bool subHov = (hoveredHz && hoveredHz->kind == HitZone::Kind::SubFolderGrid &&
                           hoveredHz->groupIndex == static_cast<int>(gi));
            bool subPressed = (pressedHz && pressedHz->kind == HitZone::Kind::SubFolderGrid &&
                               pressedHz->groupIndex == static_cast<int>(gi));
            float subGrow = subPressed ? (-2.2f * pressAnim_) : (subHov ? (1.8f * hoverAnim_) : 0.0f);
            if (subPressed) {
                float shrink = 3.8f * pressAnim_;
                subBox.left += shrink; subBox.top += shrink; subBox.right -= shrink; subBox.bottom -= shrink;
            } else if (subHov) {
                float bgGrow = 2.0f * hoverAnim_;
                subBox.left -= bgGrow; subBox.top -= bgGrow; subBox.right += bgGrow; subBox.bottom += bgGrow;
            }
            if (subHov || subPressed) {
                ComPtr<ID2D1SolidColorBrush> hovBg;
                float bgA = subPressed ? (0.18f + 0.16f * pressAnim_) : (0.24f * hoverAnim_);
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, bgA * cardAlpha), hovBg.GetAddressOf());
                if (hovBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(subBox, 14.0f, 14.0f), hovBg.Get());
            }

            float subGap = std::max(3.5f, 6.0f + subGrow * 1.1f);
            float subSize = std::max(10.0f, (slotSize - subGap + subGrow * 0.6f) * 0.5f);
            float startSubX = baseX + (slotSize - (subSize * 2.0f + subGap)) * 0.5f;
            float startSubY = baseY + (slotSize - (subSize * 2.0f + subGap)) * 0.5f;
            for (size_t m = 0; m < 4; ++m) {
                size_t appIdx = 3 + m;
                if (appIdx >= grp.apps.size()) break;
                int sr = static_cast<int>(m / 2);
                int sc = static_cast<int>(m % 2);
                float sx = startSubX + sc * (subSize + subGap);
                float sy = startSubY + sr * (subSize + subGap);
                D2D1_RECT_F r = D2D1::RectF(sx, sy, sx + subSize, sy + subSize);
                const AppEntry* app = grp.apps[appIdx];
                ID2D1Bitmap1* bmp = icons_->GetBitmap(*app, ctx, device_->WicFactory());
                DrawSquircleIcon(d2dFactory, ctx, bmp, r, subSize * 0.26f, app->needsBackingPlate, cardAlpha, subHov ? 0.5f : 0.0f);
            }
        }

        if (titleFmt) {
            DrawTextWithShadow(ctx, Utf8ToWide(grp.name), titleFmt, grp.labelRect,
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f * cardAlpha), 0.48f);
        }
    }
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());

    DrawScrollbar(ctx, winWidthDip_ - 14.0f, gridTop + 8.0f, gridBottom - gridTop - 16.0f,
                  scrollY_, maxScrollY_, gridBaseAlpha);

    ctx->PopAxisAlignedClip();

    // 悬停分类大图标或 2x2 小子网格时，在上方浮出带小箭头的液态玻璃名称 Tooltip
    if (expandedGroupIdx_ < 0 && hoveredHz && hoverAnim_ > 0.08f && fmtTip_) {
        std::wstring tipW;
        if (hoveredHz->kind == HitZone::Kind::LargeApp && hoveredHz->app) {
            tipW = Utf8ToWide(hoveredHz->app->name);
        } else if (hoveredHz->kind == HitZone::Kind::SubFolderGrid &&
                   hoveredHz->groupIndex >= 0 &&
                   hoveredHz->groupIndex < static_cast<int>(groups_.size())) {
            const auto& g = groups_[static_cast<size_t>(hoveredHz->groupIndex)];
            wchar_t buf[128];
            std::swprintf(buf, 128, L"展开「%ls」· %zu 个应用",
                          Utf8ToWide(g.name).c_str(), g.apps.size());
            tipW = buf;
        }
        if (!tipW.empty() && hoveredHz->rect.bottom > gridTop && hoveredHz->rect.top < gridBottom) {
            float tipCx = (hoveredHz->rect.left + hoveredHz->rect.right) * 0.5f;
            DrawFloatingTip(d2dFactory, ctx, device_->DWriteFactory(), fmtTip_.Get(),
                            tipW, tipCx, hoveredHz->rect.top, winWidthDip_, hoverAnim_, alpha);
        }
    }
}

void LibraryWindow::DrawSearchResultsGrid(ID2D1DeviceContext* ctx, float alpha) {
    ID2D1Factory1* d2dFactory = device_->D2DFactory();
    float gridTop = searchBoxRect_.bottom + 20.0f;
    float gridBottom = winHeightDip_ - 44.0f;
    ctx->PushAxisAlignedClip(D2D1::RectF(0.0f, gridTop, winWidthDip_, gridBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    IDWriteTextFormat* nameFmt = fmtAppName_.Get();

    if (searchResults_.empty()) {
        std::wstring emptyW = L"未找到匹配的应用";
        if (nameFmt) {
            DrawTextWithShadow(ctx, emptyW, nameFmt,
                               D2D1::RectF(0.0f, gridTop + 80.0f, winWidthDip_, gridTop + 120.0f),
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f * alpha), 0.40f);
        }
        ctx->PopAxisAlignedClip();
        return;
    }

    int searchIdx = 0;
    for (size_t i = 0; i < hitZones_.size(); ++i) {
        const auto& hz = hitZones_[i];
        if (hz.kind != HitZone::Kind::SearchApp || !hz.app) continue;
        bool isSelected = (searchIdx == selectedIdx_);
        ++searchIdx;
        if (hz.rect.bottom + 32.0f < gridTop || hz.rect.top > gridBottom) continue;

        bool isLaunching = (launchAnimating_ && !pendingLaunchAppId_.empty() && hz.app->id == pendingLaunchAppId_);
        bool hovered = (static_cast<int>(i) == hoveredZoneIdx_);
        bool pressed = (static_cast<int>(i) == pressedZoneIdx_);
        DrawSelectionTile(ctx, hz.rect, alpha, isSelected, hovered);
        D2D1_RECT_F r = hz.rect;
        if (isLaunching) {
            float lp = std::min(1.0f, launchAnimPhase_ / 0.55f);
            float grow = 9.0f * std::sin(lp * kPi) + 4.5f * EaseOutCubic(lp);
            r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
        } else if (pressed) {
            float shrink = 5.0f * pressAnim_;
            r.left += shrink; r.top += shrink; r.right -= shrink; r.bottom -= shrink;
        } else if (hovered || isSelected) {
            float grow = hovered ? 3.5f : 2.0f;
            r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
        }
        float iconRad = (r.right - r.left) * 0.25f;
        ID2D1Bitmap1* bmp = icons_->GetBitmap(*hz.app, ctx, device_->WicFactory());
        DrawSquircleIcon(d2dFactory, ctx, bmp, r, iconRad,
                         hz.app->needsBackingPlate, alpha,
                         isLaunching ? 1.4f : ((!pressed && (hovered || isSelected)) ? 1.0f : 0.15f));
        if (pressed && pressAnim_ > 0.01f) {
            ComPtr<ID2D1SolidColorBrush> pressMask;
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * pressAnim_ * alpha), pressMask.GetAddressOf());
            if (pressMask) ctx->FillRoundedRectangle(D2D1::RoundedRect(r, iconRad, iconRad), pressMask.Get());
        }

        if (nameFmt) {
            std::wstring nameW = Utf8ToWide(hz.app->name);
            D2D1_RECT_F lr = D2D1::RectF(hz.rect.left - 22.0f, hz.rect.bottom + 8.0f,
                                         hz.rect.right + 22.0f, hz.rect.bottom + 30.0f);
            DrawTextWithShadow(ctx, nameW, nameFmt, lr,
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f * alpha), 0.45f);
        }
    }

    DrawScrollbar(ctx, winWidthDip_ - 14.0f, gridTop + 8.0f, gridBottom - gridTop - 16.0f,
                  scrollY_, maxScrollY_, alpha);
    ctx->PopAxisAlignedClip();
}

void LibraryWindow::DrawExpandedFolderOverlay(ID2D1DeviceContext* ctx, float alpha) {
    if (expandedGroupIdx_ < 0 || expandedGroupIdx_ >= static_cast<int>(groups_.size())) return;
    const auto& grp = groups_[static_cast<size_t>(expandedGroupIdx_)];
    DrawFolderModalOverlay(ctx, alpha, Utf8ToWide(grp.name), L"当前分类暂无应用", grp.apps.size(), false);
}

void LibraryWindow::DrawFolderModalOverlay(ID2D1DeviceContext* ctx,
                                           float alpha,
                                           const std::wstring& titleW,
                                           const std::wstring& emptyHintW,
                                           size_t totalCount,
                                           bool drawRunningDots) {
    if (folderAnim_ <= 0.005f) return;

    // fLin 允许轻微弹簧过冲至 ~1.03，用于流畅缩放张力与无缝回弹收口
    float fLin = std::clamp(folderAnim_, 0.0f, 1.06f);
    float fMorph = std::clamp(fLin, 0.0f, 1.05f);
    float fAlpha = alpha * std::clamp(fLin * 1.45f, 0.0f, 1.0f);

    ComPtr<ID2D1SolidColorBrush> dimBrush;
    ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.34f * std::min(1.0f, fAlpha)), dimBrush.GetAddressOf());
    if (dimBrush) ctx->FillRectangle(D2D1::RectF(0, 0, winWidthDip_, winHeightDip_), dimBrush.Get());

    bool hasOrigin = (folderOriginRect_.right > folderOriginRect_.left && folderOriginRect_.bottom > folderOriginRect_.top);
    D2D1_RECT_F panelR{};
    if (hasOrigin) {
        panelR = D2D1::RectF(
            LerpFloat(folderOriginRect_.left, folderPanelRect_.left, fMorph),
            LerpFloat(folderOriginRect_.top, folderPanelRect_.top, fMorph),
            LerpFloat(folderOriginRect_.right, folderPanelRect_.right, fMorph),
            LerpFloat(folderOriginRect_.bottom, folderPanelRect_.bottom, fMorph));
    } else {
        float scale = 0.88f + 0.12f * fMorph;
        float cx = (folderPanelRect_.left + folderPanelRect_.right) * 0.5f;
        float cy = (folderPanelRect_.top + folderPanelRect_.bottom) * 0.5f;
        float halfW = (folderPanelRect_.right - folderPanelRect_.left) * 0.5f * scale;
        float halfH = (folderPanelRect_.bottom - folderPanelRect_.top) * 0.5f * scale;
        panelR = D2D1::RectF(cx - halfW, cy - halfH, cx + halfW, cy + halfH);
    }

    if (launchAnimating_) {
        float shrink = 1.0f - 0.045f * EaseOutCubic(launchAnimPhase_);
        float cx = (panelR.left + panelR.right) * 0.5f;
        float cy = (panelR.top + panelR.bottom) * 0.5f;
        float hw = (panelR.right - panelR.left) * 0.5f * shrink;
        float hh = (panelR.bottom - panelR.top) * 0.5f * shrink;
        panelR = D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
    }

    float panelRad = hasOrigin
        ? LerpFloat(folderOriginCornerRad_, 32.0f, std::clamp(fLin, 0.0f, 1.0f))
        : 32.0f;
    float sweepX = -1.0f;
    float sweepStr = 0.0f;
    if (!folderClosing_ && fLin > 0.15f && fLin < 0.94f) {
        float u = (fLin - 0.15f) / 0.79f;
        sweepX = panelR.left + (panelR.right - panelR.left) * u;
        sweepStr = std::sin(u * kPi) * 0.65f;
    }
    GlassPalette folderPal = GetGlassPalette(2);
    DrawLiquidGlassPanel(device_->D2DFactory(), ctx, panelR, panelRad, folderPal, fAlpha,
                         nullptr, nullptr, noiseBrush_.Get(), 4, sweepX, sweepStr);

    // 共享元素无缝交叉过渡：形变前段 (0..0.34) 保留 2x2 预览图标并舒展淡出，自然衔接至完整图标网格
    float panelWCur = panelR.right - panelR.left;
    float panelHCur = panelR.bottom - panelR.top;
    if (hasOrigin && fLin < 0.42f && panelWCur > 24.0f && panelHCur > 24.0f) {
        float ghostA = fAlpha * std::clamp(1.0f - fLin / 0.38f, 0.0f, 1.0f);
        if (ghostA > 0.01f) {
            const std::vector<AppEntry>* previewSrc = runningOnlyMode_ ? &runningApps_ : nullptr;
            const std::vector<const AppEntry*>* catSrc =
                (!runningOnlyMode_ && expandedGroupIdx_ >= 0 && expandedGroupIdx_ < static_cast<int>(groups_.size()))
                    ? &groups_[static_cast<size_t>(expandedGroupIdx_)].apps
                    : nullptr;
            size_t count = previewSrc ? previewSrc->size() : (catSrc ? catSrc->size() : 0);
            float gSide = std::min(panelWCur, panelHCur);
            float gPad = gSide * 0.13f;
            float gGap = gSide * 0.08f;
            float gIcon = std::max(8.0f, (gSide - gPad * 2.0f - gGap) * 0.5f);
            float gBaseX = (panelR.left + panelR.right) * 0.5f - (gIcon * 2.0f + gGap) * 0.5f;
            float gBaseY = (panelR.top + panelR.bottom) * 0.5f - (gIcon * 2.0f + gGap) * 0.5f;
            for (size_t k = 0; k < 4 && k < count; ++k) {
                size_t srcIdx = runningOnlyMode_ ? k : std::min(count - 1, 3 + k);
                const AppEntry* gApp = previewSrc ? &(*previewSrc)[srcIdx] : (*catSrc)[srcIdx];
                if (!gApp) continue;
                int gr = static_cast<int>(k / 2);
                int gc = static_cast<int>(k % 2);
                float gx = gBaseX + gc * (gIcon + gGap);
                float gy = gBaseY + gr * (gIcon + gGap);
                D2D1_RECT_F gRect = D2D1::RectF(gx, gy, gx + gIcon, gy + gIcon);
                ID2D1Bitmap1* bmp = icons_->GetBitmap(*gApp, ctx, device_->WicFactory());
                DrawSquircleIcon(device_->D2DFactory(), ctx, bmp, gRect, gIcon * 0.25f,
                                 gApp->needsBackingPlate, ghostA, 0.0f);
            }
        }
    }

    // 标题与内部列表随形变打开至 22% 后顺滑淡入（无突兀跳变）
    float contentAlpha = fAlpha * std::clamp((fLin - 0.20f) / 0.48f, 0.0f, 1.0f);
    if (contentAlpha <= 0.01f) return;

    // 标题、数量胶囊徽章与右上角圆形关闭按钮
    if (fmtFolderHead_) {
        DrawTextWithShadow(ctx, titleW, fmtFolderHead_.Get(),
                           D2D1::RectF(panelR.left + 30.0f, panelR.top + 18.0f, panelR.right - 172.0f, panelR.top + 56.0f),
                           D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * contentAlpha), 0.35f);
    }

    D2D1_RECT_F badgeR = D2D1::RectF(panelR.right - 148.0f, panelR.top + 23.0f, panelR.right - 62.0f, panelR.top + 49.0f);
    ComPtr<ID2D1SolidColorBrush> badgeBg;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * contentAlpha), badgeBg.GetAddressOf());
    if (badgeBg) ctx->FillRoundedRectangle(D2D1::RoundedRect(badgeR, 13.0f, 13.0f), badgeBg.Get());

    wchar_t badgeText[32];
    std::swprintf(badgeText, 32, L"%zu 个应用", totalCount);
    if (fmtBadge_) {
        DrawTextWithShadow(ctx, badgeText, fmtBadge_.Get(), badgeR,
                           D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f * contentAlpha), 0.25f);
    }

    D2D1_RECT_F closeR = D2D1::RectF(panelR.right - 52.0f, panelR.top + 23.0f, panelR.right - 26.0f, panelR.top + 49.0f);
    float cCx = (closeR.left + closeR.right) * 0.5f;
    float cCy = (closeR.top + closeR.bottom) * 0.5f;
    ComPtr<ID2D1SolidColorBrush> closeBg;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f * contentAlpha), closeBg.GetAddressOf());
    if (closeBg) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cCx, cCy), 13.0f, 13.0f), closeBg.Get());
    ComPtr<ID2D1SolidColorBrush> closeX;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f * contentAlpha), closeX.GetAddressOf());
    if (closeX) {
        ctx->DrawLine(D2D1::Point2F(cCx - 4.2f, cCy - 4.2f), D2D1::Point2F(cCx + 4.2f, cCy + 4.2f), closeX.Get(), 1.5f);
        ctx->DrawLine(D2D1::Point2F(cCx + 4.2f, cCy - 4.2f), D2D1::Point2F(cCx - 4.2f, cCy + 4.2f), closeX.Get(), 1.5f);
    }

    D2D1_RECT_F listClip = D2D1::RectF(panelR.left + 12.0f, panelR.top + 66.0f, panelR.right - 12.0f, panelR.bottom - 16.0f);
    ctx->PushAxisAlignedClip(listClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    IDWriteTextFormat* itemFmt = fmtAppName_.Get();
    if (totalCount == 0 && itemFmt) {
        DrawTextWithShadow(ctx, emptyHintW, itemFmt, listClip,
                           D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f * contentAlpha), 0.30f);
        ctx->PopAxisAlignedClip();
        return;
    }

    ID2D1Factory1* d2dFactory = device_->D2DFactory();
    int folderIdx = 0;
    for (size_t i = 0; i < hitZones_.size(); ++i) {
        const auto& hz = hitZones_[i];
        if (hz.kind != HitZone::Kind::FolderApp || !hz.app) continue;
        int curIdx = folderIdx++;
        bool isSelected = (curIdx == selectedIdx_);
        if (hz.rect.bottom + 28.0f < listClip.top || hz.rect.top > listClip.bottom) continue;

        float itemDelay = std::min(0.22f, static_cast<float>(curIdx) * 0.018f);
        float itemT = (fLin >= 0.999f)
            ? 1.0f
            : std::clamp((fLin - 0.16f - itemDelay) / (1.0f - 0.16f - itemDelay), 0.0f, 1.0f);
        float itemEase = (itemT >= 0.999f) ? 1.0f : EaseOutBack(itemT);
        float itemAlpha = contentAlpha * ((itemT >= 0.999f) ? 1.0f : std::clamp(itemT * 1.6f, 0.0f, 1.0f));
        if (itemAlpha <= 0.01f) continue;

        bool isLaunching = (launchAnimating_ && !pendingLaunchAppId_.empty() && hz.app->id == pendingLaunchAppId_);
        bool hovered = (static_cast<int>(i) == hoveredZoneIdx_);
        bool pressed = (static_cast<int>(i) == pressedZoneIdx_);
        DrawSelectionTile(ctx, hz.rect, itemAlpha, isSelected, hovered);
        D2D1_RECT_F r = hz.rect;
        if (itemEase < 0.999f || itemEase > 1.001f) {
            float icx = (r.left + r.right) * 0.5f;
            float icy = (r.top + r.bottom) * 0.5f;
            float ihalf = (r.right - r.left) * 0.5f * (0.78f + 0.22f * itemEase);
            r = D2D1::RectF(icx - ihalf, icy - ihalf, icx + ihalf, icy + ihalf);
        }
        if (isLaunching) {
            float lp = std::min(1.0f, launchAnimPhase_ / 0.55f);
            float grow = 9.0f * std::sin(lp * kPi) + 4.5f * EaseOutCubic(lp);
            r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
        } else if (pressed) {
            float shrink = 5.0f * pressAnim_;
            r.left += shrink; r.top += shrink; r.right -= shrink; r.bottom -= shrink;
        } else if (hovered || isSelected) {
            float grow = hovered ? 3.5f : 2.0f;
            r.left -= grow; r.top -= grow; r.right += grow; r.bottom += grow;
        }
        float iconRad = (r.right - r.left) * 0.25f;
        ID2D1Bitmap1* bmp = icons_->GetBitmap(*hz.app, ctx, device_->WicFactory());
        DrawSquircleIcon(d2dFactory, ctx, bmp, r, iconRad,
                         hz.app->needsBackingPlate, itemAlpha,
                         isLaunching ? 1.4f : ((!pressed && (hovered || isSelected)) ? 1.0f : 0.12f));
        if (pressed && pressAnim_ > 0.01f) {
            ComPtr<ID2D1SolidColorBrush> pressMask;
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f * pressAnim_ * itemAlpha), pressMask.GetAddressOf());
            if (pressMask) ctx->FillRoundedRectangle(D2D1::RoundedRect(r, iconRad, iconRad), pressMask.Get());
        }

        if (itemFmt) {
            std::wstring nameW = Utf8ToWide(hz.app->name);
            D2D1_RECT_F lr = D2D1::RectF(hz.rect.left - 20.0f, hz.rect.bottom + 6.0f,
                                         hz.rect.right + 20.0f, hz.rect.bottom + 28.0f);
            DrawTextWithShadow(ctx, nameW, itemFmt, lr,
                               D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f * itemAlpha), 0.42f);
        }

        if (drawRunningDots) {
            float midX = (hz.rect.left + hz.rect.right) * 0.5f;
            float dotY = hz.rect.bottom + 29.0f;
            bool isFg = (!activeAppId_.empty() && hz.app->id == activeAppId_);
            ComPtr<ID2D1SolidColorBrush> dotBrush;
            if (isFg) {
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.28f, 0.64f, 1.0f, 0.96f * itemAlpha), dotBrush.GetAddressOf());
                if (dotBrush) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(midX - 7.0f, dotY - 1.5f, midX + 7.0f, dotY + 1.5f), 1.5f, 1.5f),
                        dotBrush.Get());
                }
            } else {
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.86f * itemAlpha), dotBrush.GetAddressOf());
                if (dotBrush) {
                    ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(midX, dotY), 2.1f, 2.1f), dotBrush.Get());
                }
            }
        }
    }

    DrawScrollbar(ctx, panelR.right - 12.0f, listClip.top + 4.0f, listClip.bottom - listClip.top - 8.0f,
                  folderScrollY_, folderMaxScrollY_, contentAlpha);

    ctx->PopAxisAlignedClip();
}

void LibraryWindow::Render() {
    if (!hwnd_ || !visible_ || !device_ || !device_->IsValid()) return;

    ID2D1DeviceContext* ctx = surface_.BeginDraw();
    if (!ctx) return;

    EnsureCachedResources();

    float alpha = fadeAlpha_;

    // 1. 高饱和度通透全屏毛玻璃背景 + macOS Launchpad 景深缩放 + 护眼暗角径向渐变遮罩 + Acrylic 噪点
    if (blurredBg_) {
        float openEase = EaseOutCubic(openAnim_);
        float bgScale = 1.045f - 0.045f * openEase;
        if (launchAnimating_) {
            bgScale += 0.045f * EaseOutCubic(launchAnimPhase_);
        }
        ctx->SetTransform(D2D1::Matrix3x2F::Scale(
            bgScale, bgScale, D2D1::Point2F(winWidthDip_ * 0.5f, winHeightDip_ * 0.5f)));
        ctx->DrawBitmap(blurredBg_.Get(),
                        D2D1::RectF(0.0f, 0.0f, winWidthDip_, winHeightDip_),
                        alpha,
                        D2D1_INTERPOLATION_MODE_LINEAR);
        ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    {
        D2D1_GRADIENT_STOP vigStops[2] = {
            {0.0f, D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.32f * alpha)},
            {1.0f, D2D1::ColorF(0.02f, 0.03f, 0.06f, 0.54f * alpha)}
        };
        ComPtr<ID2D1GradientStopCollection> vCol;
        ComPtr<ID2D1RadialGradientBrush> vBrush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(vigStops, 2, vCol.GetAddressOf())) && vCol) {
            float rx = winWidthDip_ * 0.65f;
            float ry = winHeightDip_ * 0.65f;
            ctx->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(winWidthDip_ * 0.5f, winHeightDip_ * 0.45f),
                    D2D1::Point2F(0, 0), rx, ry),
                vCol.Get(), vBrush.GetAddressOf());
        }
        if (vBrush) {
            ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, winWidthDip_, winHeightDip_), vBrush.Get());
        }
    }

    if (noiseBrush_) {
        noiseBrush_->SetOpacity(0.020f * alpha);
        ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, winWidthDip_, winHeightDip_), noiseBrush_.Get());
    }

    if (runningOnlyMode_) {
        // 「正在运行」叠层模式：跳过搜索框与全部分类，直接从 Dock 图标原点形变展开运行应用切换浮层
        DrawFolderModalOverlay(ctx, alpha, L"正在运行", L"当前暂无正在运行的应用", runningApps_.size(), true);
    } else {
        // 2. 顶部液态玻璃胶囊搜索框
        DrawSearchBar(ctx, alpha);

        // 3. 主体网格
        if (!searchQueryW_.empty() || !imeCompW_.empty()) {
            DrawSearchResultsGrid(ctx, alpha);
        } else {
            DrawCategoryGrid(ctx, alpha);
        }

        // 4. 居中大文件夹展开浮层
        if (expandedGroupIdx_ >= 0) {
            DrawExpandedFolderOverlay(ctx, alpha);
        }
    }

    // 4.5 顶层点击液态玻璃折射涟漪光环
    if (clickRipplePhase_ > 0.0f) {
        float p = std::clamp(clickRipplePhase_, 0.0f, 1.0f);
        float rcx = (clickRippleRect_.left + clickRippleRect_.right) * 0.5f;
        float rcy = (clickRippleRect_.top + clickRippleRect_.bottom) * 0.5f;
        float baseHalf = std::max(12.0f, (clickRippleRect_.right - clickRippleRect_.left) * 0.5f);

        float flashA = 0.24f * std::pow(1.0f - p, 3.0f) * alpha;
        if (flashA > 0.005f) {
            D2D1_GRADIENT_STOP fStops[2] = {
                {0.0f, D2D1::ColorF(0.95f, 0.98f, 1.0f, flashA)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> fCol;
            ComPtr<ID2D1RadialGradientBrush> fBrush;
            float flashR = baseHalf * 1.25f;
            if (SUCCEEDED(ctx->CreateGradientStopCollection(fStops, 2, fCol.GetAddressOf())) && fCol) {
                ctx->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(rcx, rcy), D2D1::Point2F(0, 0), flashR, flashR),
                    fCol.Get(), fBrush.GetAddressOf());
                if (fBrush) ctx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), flashR, flashR), fBrush.Get());
            }
        }

        float rHalf = baseHalf * (0.82f + 0.78f * p);
        float rRad = rHalf * 0.50f;
        float ringA = 0.68f * (1.0f - p) * (1.0f - p) * alpha;
        ComPtr<ID2D1SolidColorBrush> ringBrush;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, ringA), ringBrush.GetAddressOf());
        if (ringBrush) {
            ctx->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(rcx - rHalf, rcy - rHalf, rcx + rHalf, rcy + rHalf), rRad, rRad),
                ringBrush.Get(), std::max(0.9f, 2.2f * (1.0f - p)));
        }
        if (p > 0.10f) {
            float p2 = (p - 0.10f) / 0.90f;
            float rHalf2 = baseHalf * (0.90f + 0.85f * p2);
            float rRad2 = rHalf2 * 0.50f;
            float ringA2 = 0.36f * (1.0f - p2) * (1.0f - p2) * alpha;
            ComPtr<ID2D1SolidColorBrush> ringBrush2;
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.86f, 0.94f, 1.0f, ringA2), ringBrush2.GetAddressOf());
            if (ringBrush2) {
                ctx->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(rcx - rHalf2, rcy - rHalf2, rcx + rHalf2, rcy + rHalf2), rRad2, rRad2),
                    ringBrush2.Get(), std::max(0.7f, 1.5f * (1.0f - p2)));
            }
        }
    }

    // 5. 底部极简交互提示条
    if (fmtHint_) {
        const wchar_t* hintTxt = runningOnlyMode_
            ? L"正在运行中  ·  左键激活切换窗口  ·  方向键 / 回车选择  ·  右键最小化或退出  ·  Esc 返回"
            : L"输入搜索  ·  方向键选择 / 回车启动  ·  右键管理分类与固定  ·  Esc 返回";
        DrawTextWithShadow(
            ctx,
            hintTxt,
            fmtHint_.Get(),
            D2D1::RectF(0.0f, winHeightDip_ - 34.0f, winWidthDip_, winHeightDip_ - 12.0f),
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.54f * alpha),
            0.35f);
    }

    HRESULT hr = surface_.EndDrawAndPresent();
    if (IsDeviceLostError(hr) && callbacks_.onDeviceLost) {
        callbacks_.onDeviceLost();
    }
}

void LibraryWindow::RequestRender() {
    if (!hwnd_ || !visible_) return;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void LibraryWindow::StartAnimTimer() {
    if (!hwnd_ || animTimerActive_) return;
    lastTickMs_ = GetTickCount64();
    SetTimer(hwnd_, kLibAnimTimerId, 15, nullptr);
    animTimerActive_ = true;
}

void LibraryWindow::StopAnimTimer() {
    if (hwnd_ && animTimerActive_) {
        KillTimer(hwnd_, kLibAnimTimerId);
    }
    animTimerActive_ = false;
}

void LibraryWindow::StepAnimations() {
    ULONGLONG now = GetTickCount64();
    float dt = std::clamp(static_cast<float>(now - lastTickMs_) / 1000.0f, 0.001f, 0.05f);
    lastTickMs_ = now;
    float k = 1.0f - std::exp(-16.0f * dt);

    bool moving = false;

    if (!hiding_) {
        if (StepSpring(openAnim_, openVel_, 1.0f, 360.0f, 30.0f, dt, 0.0f, 1.08f)) {
            moving = true;
        }
    }

    if (launchAnimating_) {
        launchAnimPhase_ = std::min(1.0f, launchAnimPhase_ + dt / 0.24f);
        if (!launchDispatched_ && launchAnimPhase_ >= 0.36f) {
            launchDispatched_ = true;
            if (pendingLaunchKind_ == PendingLaunchKind::ActivateHwnd && pendingActivateHwnd_) {
                if (callbacks_.onActivateWindow) callbacks_.onActivateWindow(pendingActivateHwnd_);
            } else if (pendingLaunchKind_ == PendingLaunchKind::NewInstance && !pendingLaunchAppId_.empty()) {
                if (callbacks_.onLaunchNewInstance) callbacks_.onLaunchNewInstance(pendingLaunchAppId_);
            } else if (!pendingLaunchAppId_.empty()) {
                if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(pendingLaunchAppId_);
            }
        }
        if (launchAnimPhase_ >= 0.36f) {
            float hideT = (launchAnimPhase_ - 0.36f) / 0.64f;
            fadeAlpha_ = std::max(0.0f, 1.0f - EaseInOutCubic(hideT));
        } else {
            fadeAlpha_ = 1.0f;
        }
        if (launchAnimPhase_ >= 1.0f) {
            launchAnimating_ = false;
            hiding_ = true;
            fadeAlpha_ = 0.0f;
            openAnim_ = 0.0f;
            openVel_ = 0.0f;
            if (callbacks_.onVisibilityChanged) {
                callbacks_.onVisibilityChanged(false, false);
            }
        } else {
            moving = true;
        }
    } else if (hiding_) {
        if (StepSpring(openAnim_, openVel_, 0.0f, 440.0f, 38.0f, dt, 0.0f, 1.05f)) {
            moving = true;
        }
        fadeAlpha_ = std::clamp(openAnim_, 0.0f, 1.0f);
    } else {
        float fDiff = targetFadeAlpha_ - fadeAlpha_;
        if (std::abs(fDiff) > 0.003f) {
            fadeAlpha_ += fDiff * k;
            moving = true;
        } else {
            fadeAlpha_ = targetFadeAlpha_;
        }
    }

    float sDiff = targetScrollY_ - scrollY_;
    if (std::abs(sDiff) > 0.35f) {
        scrollY_ += sDiff * k;
        ComputeLayout();
        moving = true;
    } else if (scrollY_ != targetScrollY_) {
        scrollY_ = targetScrollY_;
        ComputeLayout();
    }

    float fsDiff = targetFolderScrollY_ - folderScrollY_;
    if (std::abs(fsDiff) > 0.35f) {
        folderScrollY_ += fsDiff * k;
        ComputeLayout();
        moving = true;
    } else if (folderScrollY_ != targetFolderScrollY_) {
        folderScrollY_ = targetFolderScrollY_;
        ComputeLayout();
    }

    if (!folderClosing_ && (expandedGroupIdx_ >= 0 || runningOnlyMode_)) {
        if (StepSpring(folderAnim_, folderVel_, 1.0f, 370.0f, 31.0f, dt, 0.0f, 1.06f)) {
            moving = true;
        }
    } else if (folderClosing_) {
        if (StepSpring(folderAnim_, folderVel_, 0.0f, 460.0f, 39.0f, dt, 0.0f, 1.05f)) {
            moving = true;
        } else {
            folderAnim_ = 0.0f;
            folderVel_ = 0.0f;
            folderClosing_ = false;
            if (!runningOnlyMode_) {
                expandedGroupIdx_ = -1;
                selectedIdx_ = 0;
                ComputeLayout();
            }
        }
    }

    float targetHover = (hoveredZoneIdx_ >= 0) ? 1.0f : 0.0f;
    float hDiff = targetHover - hoverAnim_;
    if (std::abs(hDiff) > 0.005f) {
        hoverAnim_ += hDiff * k;
        moving = true;
    } else {
        hoverAnim_ = targetHover;
    }

    float kPress = 1.0f - std::exp(-28.0f * dt);
    float targetPress = (pressedZoneIdx_ >= 0) ? 1.0f : 0.0f;
    float pDiff = targetPress - pressAnim_;
    if (std::abs(pDiff) > 0.003f) {
        pressAnim_ += pDiff * kPress;
        moving = true;
    } else {
        pressAnim_ = targetPress;
    }

    if (clickRipplePhase_ > 0.0f) {
        clickRipplePhase_ += dt / 0.36f;
        if (clickRipplePhase_ >= 1.0f) {
            clickRipplePhase_ = 0.0f;
        } else {
            moving = true;
        }
    }

    if (hiding_ && fadeAlpha_ <= 0.005f) {
        StopAnimTimer();
        visible_ = false;
        hiding_ = false;
        runningOnlyMode_ = false;
        folderClosing_ = false;
        ShowWindow(hwnd_, SW_HIDE);
        noiseBrush_.Reset();
        blurredBg_.Reset();
        surface_.Shutdown();
        if (icons_) icons_->TrimMemory(16);
        if (device_) device_->TrimMemory();
        return;
    }

    Render();

    if (!moving) {
        StopAnimTimer();
    }
}

void LibraryWindow::ShowAppWindowsPickerMenu(const AppEntry& app, const D2D1_RECT_F& iconRectDip) {
    if (!hwnd_ || !callbacks_.onGetAppWindows) return;

    AppEntry appCopy = app;
    bool multiInst = SupportsMultipleInstances(appCopy);
    std::vector<AppWindowInfo> windows = callbacks_.onGetAppWindows(appCopy.id);
    if (windows.empty() && !multiInst) {
        if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(appCopy.id);
        return;
    }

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
        AppendMenuW(menu, flags, kCmdLibWinBase + static_cast<UINT>(i), label.c_str());
    }
    if (multiInst) {
        if (!windows.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdLibNewInstance, L"＋ 新建窗口");
    }

    float scale = dpi_ / 96.0f;
    float cxDip = (iconRectDip.left + iconRectDip.right) * 0.5f;
    float topDip = iconRectDip.top - 8.0f;
    POINT pt{static_cast<LONG>(std::lround(cxDip * scale)),
             static_cast<LONG>(std::lround(topDip * scale))};
    ClientToScreen(hwnd_, &pt);

    contextMenuOpen_ = true;
    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenuEx(
        menu,
        TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_RIGHTBUTTON | TPM_CENTERALIGN | TPM_BOTTOMALIGN | TPM_NONOTIFY,
        pt.x, pt.y, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    contextMenuOpen_ = false;
    DestroyMenu(menu);

    if (cmd == kCmdLibNewInstance) {
        clickRippleRect_ = iconRectDip;
        clickRipplePhase_ = 0.01f;
        launchAnimating_ = true;
        launchDispatched_ = false;
        launchAnimPhase_ = 0.01f;
        pendingLaunchKind_ = PendingLaunchKind::NewInstance;
        pendingLaunchAppId_ = appCopy.id;
        pendingActivateHwnd_ = nullptr;
        launchAnimRect_ = iconRectDip;
        StartAnimTimer();
    } else if (cmd >= kCmdLibWinBase && cmd < kCmdLibWinBase + windows.size()) {
        clickRippleRect_ = iconRectDip;
        clickRipplePhase_ = 0.01f;
        launchAnimating_ = true;
        launchDispatched_ = false;
        launchAnimPhase_ = 0.01f;
        pendingLaunchKind_ = PendingLaunchKind::ActivateHwnd;
        pendingLaunchAppId_ = appCopy.id;
        pendingActivateHwnd_ = windows[cmd - kCmdLibWinBase].hwnd;
        launchAnimRect_ = iconRectDip;
        StartAnimTimer();
    }
}

void LibraryWindow::HandleLeftClick(float xDip, float yDip, bool shiftHeld) {
    // 点击搜索框清除按钮
    if ((!searchQueryW_.empty() || !imeCompW_.empty()) &&
        xDip >= searchClearRect_.left && xDip <= searchClearRect_.right &&
        yDip >= searchClearRect_.top && yDip <= searchClearRect_.bottom) {
        searchQueryW_.clear();
        imeCompW_.clear();
        selectedIdx_ = 0;
        scrollY_ = 0.0f;
        targetScrollY_ = 0.0f;
        RebuildGroups();
        ComputeLayout();
        RequestRender();
        return;
    }

    if ((expandedGroupIdx_ >= 0 || runningOnlyMode_) && !folderClosing_ &&
        xDip >= folderCloseRect_.left - 4.0f && xDip <= folderCloseRect_.right + 4.0f &&
        yDip >= folderCloseRect_.top - 4.0f && yDip <= folderCloseRect_.bottom + 4.0f) {
        if (runningOnlyMode_) {
            Hide();
        } else {
            folderClosing_ = true;
            targetFolderAnim_ = 0.0f;
            selectedIdx_ = 0;
            StartAnimTimer();
        }
        return;
    }

    if (!runningOnlyMode_ &&
        xDip >= searchBoxRect_.left && xDip <= searchBoxRect_.right &&
        yDip >= searchBoxRect_.top && yDip <= searchBoxRect_.bottom) {
        searchFocused_ = true;
        UpdateImePosition();
        return;
    }

    for (const auto& hz : hitZones_) {
        if (xDip >= hz.rect.left && xDip <= hz.rect.right &&
            yDip >= hz.rect.top && yDip <= hz.rect.bottom) {
            if (hz.kind == HitZone::Kind::SubFolderGrid) {
                clickRippleRect_ = hz.rect;
                clickRipplePhase_ = 0.01f;
                expandedGroupIdx_ = hz.groupIndex;
                folderClosing_ = false;
                folderOriginRect_ = hz.rect;
                folderOriginCornerRad_ = 14.0f;
                selectedIdx_ = 0;
                folderScrollY_ = 0.0f;
                targetFolderScrollY_ = 0.0f;
                folderAnim_ = 0.02f;
                folderVel_ = 3.2f;
                targetFolderAnim_ = 1.0f;
                ComputeLayout();
                StartAnimTimer();
                return;
            }
            if (hz.app) {
                if (shiftHeld && SupportsMultipleInstances(*hz.app)) {
                    clickRippleRect_ = hz.rect;
                    clickRipplePhase_ = 0.01f;
                    launchAnimating_ = true;
                    launchDispatched_ = false;
                    launchAnimPhase_ = 0.01f;
                    pendingLaunchKind_ = PendingLaunchKind::NewInstance;
                    pendingLaunchAppId_ = hz.app->id;
                    pendingActivateHwnd_ = nullptr;
                    launchAnimRect_ = hz.rect;
                    StartAnimTimer();
                    return;
                }
                bool multiInst = SupportsMultipleInstances(*hz.app);
                std::vector<AppWindowInfo> wins = (multiInst && callbacks_.onGetAppWindows)
                    ? callbacks_.onGetAppWindows(hz.app->id)
                    : std::vector<AppWindowInfo>{};
                if (multiInst && wins.size() >= 2) {
                    clickRippleRect_ = hz.rect;
                    clickRipplePhase_ = 0.01f;
                    StartAnimTimer();
                    ShowAppWindowsPickerMenu(*hz.app, hz.rect);
                    return;
                }
                clickRippleRect_ = hz.rect;
                clickRipplePhase_ = 0.01f;
                launchAnimating_ = true;
                launchDispatched_ = false;
                launchAnimPhase_ = 0.01f;
                pendingLaunchKind_ = PendingLaunchKind::ActivateOrToggle;
                pendingLaunchAppId_ = hz.app->id;
                pendingActivateHwnd_ = nullptr;
                launchAnimRect_ = hz.rect;
                StartAnimTimer();
                return;
            }
        }
    }

    if (expandedGroupIdx_ >= 0 || runningOnlyMode_) {
        bool insidePanel = (xDip >= folderPanelRect_.left && xDip <= folderPanelRect_.right &&
                            yDip >= folderPanelRect_.top && yDip <= folderPanelRect_.bottom);
        if (!insidePanel && !folderClosing_) {
            if (runningOnlyMode_) {
                Hide();
            } else {
                folderClosing_ = true;
                targetFolderAnim_ = 0.0f;
                StartAnimTimer();
            }
        }
        return;
    }

    if (searchQueryW_.empty() && imeCompW_.empty()) {
        for (size_t gi = 0; gi < groups_.size(); ++gi) {
            const auto& r = groups_[gi].cardRect;
            if (xDip >= r.left && xDip <= r.right && yDip >= r.top && yDip <= r.bottom) {
                if (groups_[gi].apps.size() > 4) {
                    expandedGroupIdx_ = static_cast<int>(gi);
                    folderClosing_ = false;
                    folderOriginRect_ = r;
                    folderOriginCornerRad_ = 32.0f;
                    selectedIdx_ = 0;
                    folderScrollY_ = 0.0f;
                    targetFolderScrollY_ = 0.0f;
                    folderAnim_ = 0.02f;
                    folderVel_ = 3.0f;
                    targetFolderAnim_ = 1.0f;
                    ComputeLayout();
                    StartAnimTimer();
                }
                return;
            }
        }
    }

    Hide();
}

void LibraryWindow::HandleMiddleUp(float xDip, float yDip) {
    if (launchAnimating_) return;
    for (const auto& hz : hitZones_) {
        if (hz.app && xDip >= hz.rect.left && xDip <= hz.rect.right &&
            yDip >= hz.rect.top && yDip <= hz.rect.bottom) {
            bool multiInst = SupportsMultipleInstances(*hz.app);
            clickRippleRect_ = hz.rect;
            clickRipplePhase_ = 0.01f;
            launchAnimating_ = true;
            launchDispatched_ = false;
            launchAnimPhase_ = 0.01f;
            pendingLaunchKind_ = multiInst ? PendingLaunchKind::NewInstance : PendingLaunchKind::ActivateOrToggle;
            pendingLaunchAppId_ = hz.app->id;
            pendingActivateHwnd_ = nullptr;
            launchAnimRect_ = hz.rect;
            StartAnimTimer();
            return;
        }
    }
}

void LibraryWindow::HandleRightClick(int screenX, int screenY, float xDip, float yDip) {
    const AppEntry* targetApp = nullptr;
    for (const auto& hz : hitZones_) {
        if (hz.app && xDip >= hz.rect.left && xDip <= hz.rect.right &&
            yDip >= hz.rect.top && yDip <= hz.rect.bottom) {
            targetApp = hz.app;
            break;
        }
    }
    if (!targetApp || !config_) return;

    AppEntry appCopy = *targetApp;
    std::string appId = appCopy.id;
    bool isPinned = std::find(config_->pinnedIds.begin(), config_->pinnedIds.end(), appId) != config_->pinnedIds.end();
    bool multiInst = SupportsMultipleInstances(appCopy);
    std::vector<AppWindowInfo> openWindows;
    if (callbacks_.onGetAppWindows) {
        openWindows = callbacks_.onGetAppWindows(appId);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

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
            AppendMenuW(menu, wFlags, kCmdLibWinBase + static_cast<UINT>(i), title.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    if (multiInst) {
        AppendMenuW(menu, MF_STRING, kCmdLibNewInstance, L"＋ 新建窗口");
    } else {
        AppendMenuW(menu, MF_STRING, kCmdLibLaunch,
                    openWindows.empty() ? L"打开应用" : L"显示 / 激活窗口");
    }

    if (runningOnlyMode_ || !openWindows.empty()) {
        AppendMenuW(menu, MF_STRING, kCmdLibMinimizeApp, L"最小化 / 还原窗口");
        AppendMenuW(menu, MF_STRING, kCmdLibCloseApp, L"退出应用");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdLibPinToggle, isPinned ? L"从 Dock 中移除" : L"在 Dock 中保留");

    if (!runningOnlyMode_) {
        HMENU moveMenu = CreatePopupMenu();
        const auto& cats = GetMutableCategories();
        for (size_t i = 0; i < cats.size(); ++i) {
            UINT flags = MF_STRING | (appCopy.category == cats[i] ? MF_CHECKED : 0);
            std::wstring catW = Utf8ToWide(cats[i]);
            AppendMenuW(moveMenu, flags, kCmdLibMoveBase + static_cast<UINT>(i), catW.c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(moveMenu), L"移动到分类");
        AppendMenuW(menu, MF_STRING, kCmdLibHide, L"从资源库隐藏");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdLibOpenLocation, L"打开文件所在位置");

    contextMenuOpen_ = true;
    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                screenX, screenY, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    contextMenuOpen_ = false;
    DestroyMenu(menu);

    if (cmd >= kCmdLibWinBase && cmd < kCmdLibWinBase + openWindows.size()) {
        Hide();
        if (callbacks_.onActivateWindow) callbacks_.onActivateWindow(openWindows[cmd - kCmdLibWinBase].hwnd);
    } else if (cmd == kCmdLibNewInstance) {
        Hide();
        if (callbacks_.onLaunchNewInstance) callbacks_.onLaunchNewInstance(appId);
    } else if (cmd == kCmdLibLaunch) {
        Hide();
        if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(appId);
    } else if (cmd == kCmdLibMinimizeApp) {
        if (callbacks_.onMinimizeOrRestoreApp) callbacks_.onMinimizeOrRestoreApp(appId);
    } else if (cmd == kCmdLibCloseApp) {
        if (callbacks_.onCloseApp) callbacks_.onCloseApp(appId);
    } else if (cmd == kCmdLibPinToggle) {
        if (callbacks_.onTogglePin) callbacks_.onTogglePin(appId, !isPinned);
    } else if (cmd == kCmdLibHide) {
        if (callbacks_.onSetHidden) callbacks_.onSetHidden(appId, true);
    } else if (cmd == kCmdLibOpenLocation) {
        if (callbacks_.onOpenFileLocation) callbacks_.onOpenFileLocation(appId);
    } else if (cmd >= kCmdLibMoveBase && cmd < kCmdLibMoveBase + GetMutableCategories().size()) {
        const auto& cats = GetMutableCategories();
        const std::string& newCat = cats[cmd - kCmdLibMoveBase];
        if (callbacks_.onMoveCategory) callbacks_.onMoveCategory(appId, newCat);
    }
}

void LibraryWindow::HandleMouseWheel(int delta) {
    float step = -static_cast<float>(delta) / 120.0f * 96.0f;
    if (expandedGroupIdx_ >= 0 || runningOnlyMode_) {
        targetFolderScrollY_ = std::clamp(targetFolderScrollY_ + step, 0.0f, folderMaxScrollY_);
    } else {
        targetScrollY_ = std::clamp(targetScrollY_ + step, 0.0f, maxScrollY_);
    }
    StartAnimTimer();
}

void LibraryWindow::HandleKeyDown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (runningOnlyMode_) {
            Hide();
        } else if (expandedGroupIdx_ >= 0 && !folderClosing_) {
            folderClosing_ = true;
            targetFolderAnim_ = 0.0f;
            StartAnimTimer();
        } else if (!searchQueryW_.empty()) {
            searchQueryW_.clear();
            RebuildGroups();
            ComputeLayout();
            RequestRender();
        } else {
            Hide();
        }
        return;
    }

    if (vk == VK_BACK) {
        if (!runningOnlyMode_ && !searchQueryW_.empty()) {
            searchQueryW_.pop_back();
            selectedIdx_ = 0;
            scrollY_ = 0.0f;
            targetScrollY_ = 0.0f;
            RebuildGroups();
            ComputeLayout();
            RequestRender();
        }
        return;
    }

    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_TAB) {
        bool inFolder = runningOnlyMode_ || (expandedGroupIdx_ >= 0 && expandedGroupIdx_ < static_cast<int>(groups_.size()));
        bool inSearch = !runningOnlyMode_ && (!searchQueryW_.empty() || !imeCompW_.empty());
        if (!inFolder && !inSearch) return;

        int itemCount = runningOnlyMode_
            ? static_cast<int>(runningApps_.size())
            : (inFolder ? static_cast<int>(groups_[static_cast<size_t>(expandedGroupIdx_)].apps.size())
                        : static_cast<int>(searchResults_.size()));
        if (itemCount <= 0) return;

        int cols = std::max(1, lastGridCols_);
        selectedIdx_ = std::clamp(selectedIdx_, 0, itemCount - 1);
        if (vk == VK_LEFT) {
            selectedIdx_ = (selectedIdx_ > 0) ? (selectedIdx_ - 1) : (itemCount - 1);
        } else if (vk == VK_RIGHT || vk == VK_TAB) {
            selectedIdx_ = (selectedIdx_ + 1) % itemCount;
        } else if (vk == VK_UP) {
            if (selectedIdx_ - cols >= 0) selectedIdx_ -= cols;
        } else if (vk == VK_DOWN) {
            if (selectedIdx_ + cols < itemCount) selectedIdx_ += cols;
        }

        int row = selectedIdx_ / cols;
        if (inFolder) {
            float viewH = std::max(100.0f, (folderPanelRect_.bottom - folderPanelRect_.top) - 96.0f);
            float itemTop = row * (112.0f + 18.0f);
            float itemBot = itemTop + 112.0f;
            if (itemTop < targetFolderScrollY_) {
                targetFolderScrollY_ = itemTop;
            } else if (itemBot > targetFolderScrollY_ + viewH) {
                targetFolderScrollY_ = std::min(folderMaxScrollY_, itemBot - viewH);
            }
        } else {
            float contentTop = searchBoxRect_.bottom + 34.0f;
            float viewH = std::max(100.0f, winHeightDip_ - contentTop - 58.0f);
            float itemTop = row * (124.0f + 24.0f);
            float itemBot = itemTop + 124.0f;
            if (itemTop < targetScrollY_) {
                targetScrollY_ = itemTop;
            } else if (itemBot > targetScrollY_ + viewH) {
                targetScrollY_ = std::min(maxScrollY_, itemBot - viewH);
            }
        }
        StartAnimTimer();
        RequestRender();
        return;
    }

    if (vk == VK_RETURN) {
        if (runningOnlyMode_ && !runningApps_.empty()) {
            size_t idx = (selectedIdx_ >= 0 && selectedIdx_ < static_cast<int>(runningApps_.size()))
                ? static_cast<size_t>(selectedIdx_) : 0;
            std::string appId = runningApps_[idx].id;
            Hide();
            if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(appId);
        } else if (!searchResults_.empty()) {
            size_t idx = (selectedIdx_ >= 0 && selectedIdx_ < static_cast<int>(searchResults_.size()))
                ? static_cast<size_t>(selectedIdx_) : 0;
            std::string appId = searchResults_[idx]->id;
            Hide();
            if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(appId);
        } else if (expandedGroupIdx_ >= 0 && !groups_[static_cast<size_t>(expandedGroupIdx_)].apps.empty()) {
            const auto& fApps = groups_[static_cast<size_t>(expandedGroupIdx_)].apps;
            size_t idx = (selectedIdx_ >= 0 && selectedIdx_ < static_cast<int>(fApps.size()))
                ? static_cast<size_t>(selectedIdx_) : 0;
            std::string appId = fApps[idx]->id;
            Hide();
            if (callbacks_.onLaunchApp) callbacks_.onLaunchApp(appId);
        }
    }
}

void LibraryWindow::HandleChar(wchar_t ch) {
    if (runningOnlyMode_ || ch < 0x20 || ch == 0x7F) return;
    if (expandedGroupIdx_ >= 0) {
        expandedGroupIdx_ = -1;
        folderAnim_ = 0.0f;
        targetFolderAnim_ = 0.0f;
    }
    searchQueryW_.push_back(ch);
    selectedIdx_ = 0;
    scrollY_ = 0.0f;
    targetScrollY_ = 0.0f;
    RebuildGroups();
    ComputeLayout();
    RequestRender();
}

void LibraryWindow::HandleImeComposition(LPARAM lParam) {
    HIMC himc = ImmGetContext(hwnd_);
    if (!himc) return;

    if (lParam & GCS_RESULTSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
        if (bytes > 0) {
            std::wstring res(static_cast<size_t>(bytes / sizeof(wchar_t)), L'\0');
            ImmGetCompositionStringW(himc, GCS_RESULTSTR, res.data(), static_cast<DWORD>(bytes));
            searchQueryW_ += res;
        }
        imeCompW_.clear();
    }

    if (lParam & GCS_COMPSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
        if (bytes > 0) {
            imeCompW_.resize(static_cast<size_t>(bytes / sizeof(wchar_t)));
            ImmGetCompositionStringW(himc, GCS_COMPSTR, imeCompW_.data(), static_cast<DWORD>(bytes));
        } else {
            imeCompW_.clear();
        }
    }

    ImmReleaseContext(hwnd_, himc);
    UpdateImePosition();
    selectedIdx_ = 0;
    scrollY_ = 0.0f;
    targetScrollY_ = 0.0f;
    RebuildGroups();
    ComputeLayout();
    RequestRender();
}

LRESULT CALLBACK LibraryWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    LibraryWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<LibraryWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<LibraryWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT LibraryWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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
        case WM_MOUSEMOVE: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            int hit = -1;
            for (size_t i = 0; i < hitZones_.size(); ++i) {
                const auto& r = hitZones_[i].rect;
                if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                    hit = static_cast<int>(i);
                    break;
                }
            }
            if (pressedZoneIdx_ >= 0 && hit != pressedZoneIdx_) {
                pressedZoneIdx_ = -1;
                StartAnimTimer();
            }
            if (hit != hoveredZoneIdx_) {
                hoveredZoneIdx_ = hit;
                if (hit >= 0) {
                    hoverAnim_ = 0.15f;
                    StartAnimTimer();
                } else {
                    hoverAnim_ = 0.0f;
                    RequestRender();
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (launchAnimating_) return 0;
            lButtonDownInside_ = true;
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            int hit = -1;
            for (size_t i = 0; i < hitZones_.size(); ++i) {
                const auto& r = hitZones_[i].rect;
                if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                    hit = static_cast<int>(i);
                    break;
                }
            }
            pressedZoneIdx_ = hit;
            if (hit >= 0) {
                StartAnimTimer();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!lButtonDownInside_ || launchAnimating_) return 0;
            lButtonDownInside_ = false;
            if (pressedZoneIdx_ >= 0) {
                pressedZoneIdx_ = -1;
                StartAnimTimer();
            }
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            bool shiftHeld = (wParam & MK_SHIFT) != 0 || ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            HandleLeftClick(x, y, shiftHeld);
            return 0;
        }
        case WM_MBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            HandleMiddleUp(x, y);
            return 0;
        }
        case WM_RBUTTONUP: {
            float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale;
            float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale;
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd_, &pt);
            HandleRightClick(pt.x, pt.y, x, y);
            return 0;
        }
        case WM_MOUSEWHEEL:
            HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_KEYDOWN:
            HandleKeyDown(wParam);
            return 0;
        case WM_CHAR:
            HandleChar(static_cast<wchar_t>(wParam));
            return 0;
        case WM_IME_STARTCOMPOSITION:
            UpdateImePosition();
            return DefWindowProcW(hwnd_, msg, wParam, lParam);
        case WM_IME_COMPOSITION:
            HandleImeComposition(lParam);
            if (lParam & (GCS_RESULTSTR | GCS_COMPSTR)) {
                return 0;
            }
            break;
        case WM_IME_ENDCOMPOSITION:
            imeCompW_.clear();
            RebuildGroups();
            ComputeLayout();
            RequestRender();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && visible_ && !hiding_ && !contextMenuOpen_ && !launchAnimating_) {
                if (HWND topOverlay = FindFullscreenTopmostOverlay(monitorRectPx_)) {
                    YieldBelowWindow(topOverlay);
                    return 0;
                }
                if (GetTickCount64() - showTickMs_ > 180) {
                    Hide();
                }
            }
            return 0;
        case WM_TIMER:
            if (wParam == kLibAnimTimerId) {
                StepAnimations();
                return 0;
            }
            break;
        case WM_DPICHANGED:
            dpi_ = static_cast<float>(HIWORD(wParam));
            if (visible_) {
                Show();
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace gd
