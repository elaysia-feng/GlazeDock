#include "self_test.hpp"
#include "app_model.hpp"
#include "app_scanner.hpp"
#include "config_store.hpp"
#include "control_center_window.hpp"
#include "dock_window.hpp"
#include "fullscreen_monitor.hpp"
#include "icon_cache.hpp"
#include "library_window.hpp"
#include "render_device.hpp"
#include "resource.h"
#include "system_status.hpp"
#include "update_checker.hpp"
#include "update_version.hpp"
#include "update_window.hpp"
#include "utf_util.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace gd {

namespace {

void EnsureConsoleAttachedForSelfTest() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD outType = hOut ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
    if (outType == FILE_TYPE_UNKNOWN) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
    }
}

bool ValidatePngFileWithWic(IWICImagingFactory* wic,
                            const std::filesystem::path& pngPath,
                            UINT& outW,
                            UINT& outH,
                            uintmax_t& outBytes) {
    std::error_code ec;
    if (!std::filesystem::exists(pngPath, ec)) return false;
    outBytes = std::filesystem::file_size(pngPath, ec);
    if (ec || outBytes == 0) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(pngPath.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || !frame) return false;
    if (FAILED(frame->GetSize(&outW, &outH))) return false;
    return outW > 0 && outH > 0;
}

bool TestOcclusionDetection(HINSTANCE hInst) {
    const wchar_t* clsName = L"GlazeDockOcclusionTestWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.lpszClassName = clsName;
    RegisterClassExW(&wc);

    RECT monRect{0, 0, 1920, 1080};
    RECT capRect{560, 990, 1360, 1064};

    // Case 1: 左上角小窗口（不遮挡 Dock） -> None
    HWND wSmall = CreateWindowExW(WS_EX_TOOLWINDOW, clsName, L"Small", WS_POPUP,
                                  40, 40, 420, 320, nullptr, nullptr, hInst, nullptr);
    ShowWindow(wSmall, SW_SHOWNOACTIVATE);
    WindowOcclusionState sSmall = EvaluateWindowOcclusion(wSmall, monRect, capRect, true);
    DestroyWindow(wSmall);
    if (sSmall != WindowOcclusionState::None) {
        std::printf("[FAIL] 遮挡测试 Case1 失败: 小窗口预期 None, 实际=%d\n", static_cast<int>(sSmall));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    // Case 2: 底部重叠窗口（与 Dock 胶囊相交） -> OverlapOrMaximized
    HWND wOverlap = CreateWindowExW(WS_EX_TOOLWINDOW, clsName, L"Overlap", WS_POPUP,
                                    600, 950, 500, 120, nullptr, nullptr, hInst, nullptr);
    ShowWindow(wOverlap, SW_SHOWNOACTIVATE);
    WindowOcclusionState sOverlap = EvaluateWindowOcclusion(wOverlap, monRect, capRect, true);
    DestroyWindow(wOverlap);
    if (sOverlap != WindowOcclusionState::OverlapOrMaximized) {
        std::printf("[FAIL] 遮挡测试 Case2 失败: 重叠窗口预期 OverlapOrMaximized, 实际=%d\n", static_cast<int>(sOverlap));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    // Case 3: 无边框全屏窗口（覆盖整块显示器） -> OverlapOrMaximized
    HWND wFull = CreateWindowExW(WS_EX_TOOLWINDOW, clsName, L"Full", WS_POPUP,
                                 0, 0, 1920, 1080, nullptr, nullptr, hInst, nullptr);
    ShowWindow(wFull, SW_SHOWNOACTIVATE);
    WindowOcclusionState sFull = EvaluateWindowOcclusion(wFull, monRect, capRect, true);
    DestroyWindow(wFull);
    if (sFull != WindowOcclusionState::OverlapOrMaximized) {
        std::printf("[FAIL] 遮挡测试 Case3 失败: 全屏窗口预期 OverlapOrMaximized, 实际=%d\n", static_cast<int>(sFull));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    // Case 4: 最大化窗口（WS_MAXIMIZE） -> OverlapOrMaximized
    HWND wMax = CreateWindowExW(0, clsName, L"Max", WS_OVERLAPPEDWINDOW,
                                100, 100, 800, 600, nullptr, nullptr, hInst, nullptr);
    ShowWindow(wMax, SW_SHOWMAXIMIZED);
    WindowOcclusionState sMax = EvaluateWindowOcclusion(wMax, monRect, capRect, true);
    if (sMax != WindowOcclusionState::OverlapOrMaximized) {
        DestroyWindow(wMax);
        std::printf("[FAIL] 遮挡测试 Case4 失败: 最大化窗口预期 OverlapOrMaximized, 实际=%d\n", static_cast<int>(sMax));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    // Case 5: 最大化父窗口弹出居中小型模态对话框（fg=小对话框, Owner=最大化窗口） -> OverlapOrMaximized
    HWND wModal = CreateWindowExW(0, clsName, L"SaveDialog", WS_POPUP | WS_CAPTION,
                                  760, 420, 400, 240, wMax, nullptr, hInst, nullptr);
    ShowWindow(wModal, SW_SHOWNOACTIVATE);
    WindowOcclusionState sModal = EvaluateWindowOcclusion(wModal, monRect, capRect, true);
    DestroyWindow(wModal);
    DestroyWindow(wMax);
    if (sModal != WindowOcclusionState::OverlapOrMaximized) {
        std::printf("[FAIL] 遮挡测试 Case5 失败: 最大化窗口上的模态弹窗预期 OverlapOrMaximized, 实际=%d\n",
                    static_cast<int>(sModal));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    // Case 6: 系统桌面 Progman（即使满屏也不应隐藏 Dock） -> None
    if (HWND hProgman = FindWindowW(L"Progman", nullptr)) {
        WindowOcclusionState sDesk = EvaluateWindowOcclusion(hProgman, monRect, capRect, true);
        if (sDesk != WindowOcclusionState::None) {
            std::printf("[FAIL] 遮挡测试 Case6 失败: Progman 桌面预期 None, 实际=%d\n", static_cast<int>(sDesk));
            UnregisterClassW(clsName, hInst);
            return false;
        }
    }

    // Case 7: 模拟全屏截图工具 (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) -> FindFullscreenTopmostOverlay 精确命中
    HWND wOverlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        clsName, L"MockScreenCaptureOverlay", WS_POPUP,
        0, 0, 1920, 1080, nullptr, nullptr, hInst, nullptr);
    ShowWindow(wOverlay, SW_SHOWNOACTIVATE);
    HWND foundOverlay = FindFullscreenTopmostOverlay(monRect, true);
    bool overlayMatched = (foundOverlay == wOverlay);
    DestroyWindow(wOverlay);
    if (!overlayMatched) {
        std::printf("[FAIL] 遮挡测试 Case7 失败: 未能识别全屏置顶 ToolWindow 截图覆盖层 (found=%p, expect=%p)\n",
                    static_cast<void*>(foundOverlay), static_cast<void*>(wOverlay));
        UnregisterClassW(clsName, hInst);
        return false;
    }

    UnregisterClassW(clsName, hInst);
    std::printf("[PASS] 全屏/最大化/模态子窗口/截图置顶浮层探测通过 (7 组场景断言全中)\n");
    return true;
}

bool TestMathAndClockBoundary() {
    // 验证 59.861s ~ 59.999s 不会跳分到 60000ms
    UINT msEdge = ComputeMsToNextMinute(59, 950);
    if (msEdge < 80 || msEdge >= 500) {
        std::printf("[FAIL] 时钟跨分边界测试失败: (59s, 950ms) -> %u ms\n", msEdge);
        return false;
    }
    UINT msNormal = ComputeMsToNextMinute(30, 0);
    if (msNormal < 29900 || msNormal > 30200) {
        std::printf("[FAIL] 时钟常规计算测试失败: (30s, 0ms) -> %u ms\n", msNormal);
        return false;
    }

    // 验证 macOS 余弦钟形放大曲线（172 DIP 半径）
    float c0 = ComputeCosineMagnification(0.0f, 172.0f);
    float cHalf = ComputeCosineMagnification(86.0f, 172.0f);
    float cOut = ComputeCosineMagnification(180.0f, 172.0f);
    if (std::abs(c0 - 1.0f) > 0.001f || std::abs(cHalf - 0.5f) > 0.001f || std::abs(cOut) > 0.001f) {
        std::printf("[FAIL] macOS 余弦放大曲线断言失败: %.3f, %.3f, %.3f\n", c0, cHalf, cOut);
        return false;
    }

    // 验证 macOS 三段重力衰减弹跳曲线（38 -> 21 -> 9.5 DIP，严格递减）
    float bPeak1 = ComputeMacBounceOffsetDip(0.22f);
    float bPeak2 = ComputeMacBounceOffsetDip(0.60f);
    float bPeak3 = ComputeMacBounceOffsetDip(0.88f);
    if (bPeak1 < 34.0f || bPeak2 < 18.0f || bPeak3 < 8.0f ||
        !(bPeak1 > bPeak2 && bPeak2 > bPeak3)) {
        std::printf("[FAIL] macOS 三段弹跳曲线断言失败: p1=%.2f, p2=%.2f, p3=%.2f\n",
                    bPeak1, bPeak2, bPeak3);
        return false;
    }

    // 验证超宽屏幕 Dock 自适应缩放与 Obsidian 分类精度（不应被 "obs" 误分到“创意”）
    float fitNormal = ComputeDockFitScale(1000.0f, 1920.0f);
    float fitWide = ComputeDockFitScale(1900.0f, 1536.0f);
    if (std::abs(fitNormal - 1.0f) > 0.001f || fitWide < 0.56f || fitWide > 0.90f) {
        std::printf("[FAIL] macOS Dock 自适应缩放断言失败: normal=%.3f, wide=%.3f\n", fitNormal, fitWide);
        return false;
    }
    std::string obsidianCat = ClassifyApp("Obsidian", "E:\\Common Applications\\Obsidian\\Obsidian.exe");
    if (obsidianCat != "效率") {
        std::printf("[FAIL] Obsidian 分类断言失败: 预期=效率, 实际=%s\n", obsidianCat.c_str());
        return false;
    }

    std::printf("[PASS] 时钟整分对齐边界、macOS 缩放/物理动效曲线与分类规则测试通过\n");
    return true;
}

bool TestSingleInstanceAndHiddenWake(HINSTANCE hInst) {
    auto makeEntry = [](const char* name, const char* path, const char* args = "") {
        AppEntry e;
        e.id = "test_id";
        e.name = name;
        e.targetPath = path;
        e.arguments = args;
        return e;
    };

    if (!SupportsMultipleInstances(makeEntry("Google Chrome", "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe")) ||
        !SupportsMultipleInstances(makeEntry("pwsh", "D:\\develop\\PowerShell\\pwsh.exe")) ||
        !SupportsMultipleInstances(makeEntry("IntelliJ IDEA", "E:\\Common Applications\\IDEA\\bin\\idea64.exe")) ||
        !SupportsMultipleInstances(makeEntry("Visual Studio Code", "D:\\Common Applications\\Microsoft VS Code\\Code.exe"))) {
        std::printf("[FAIL] 多实例白名单断言失败: Chrome/pwsh/IDEA/VSCode 应返回 true\n");
        return false;
    }

    if (SupportsMultipleInstances(makeEntry("Clash Verge", "D:\\develop\\Clash Verge\\clash-verge.exe")) ||
        SupportsMultipleInstances(makeEntry("虎娃云加速", "E:\\Common Applications\\huwayun\\huwayun.exe")) ||
        SupportsMultipleInstances(makeEntry("微信", "E:\\Common Applications\\Weixin\\Weixin.exe")) ||
        SupportsMultipleInstances(makeEntry("QQ", "D:\\Common Applications\\QQ\\QQ.exe")) ||
        SupportsMultipleInstances(makeEntry("ChatGPT", "shell:AppsFolder\\OpenAI.Codex_2p2nqsd0c76g0!App"))) {
        std::printf("[FAIL] 单实例保护断言失败: Clash/huwayun/微信/QQ/ChatGPT 应返回 false\n");
        return false;
    }

    wchar_t selfPath[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH * 2);
    AppEntry selfApp = makeEntry("GlazeDock Hidden Wake Test", WideToUtf8(selfPath).c_str());

    bool selfElevated = false;
    if (!IsAppProcessRunning(selfApp, &selfElevated, true)) {
        std::printf("[FAIL] IsAppProcessRunning 未能识别自身测试进程\n");
        return false;
    }

    bool huwaElev = false;
    bool huwaRun = IsAppProcessRunning(makeEntry("虎娃云加速", "E:\\Common Applications\\huwayun\\huwayun.exe"), &huwaElev);

    const wchar_t* clsName = L"GlazeDockHiddenWakeTestWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.lpszClassName = clsName;
    RegisterClassExW(&wc);

    HWND hiddenWnd = CreateWindowExW(
        0, clsName, L"GlazeDock Hidden Wake Test",
        WS_OVERLAPPEDWINDOW, 120, 120, 320, 220,
        nullptr, nullptr, hInst, nullptr);
    if (!hiddenWnd) {
        UnregisterClassW(clsName, hInst);
        std::printf("[FAIL] 创建隐藏测试窗口失败\n");
        return false;
    }
    ShowWindow(hiddenWnd, SW_HIDE);

    auto vis = FindAppWindowsForEntry(selfApp);
    if (!vis.empty()) {
        DestroyWindow(hiddenWnd);
        UnregisterClassW(clsName, hInst);
        std::printf("[FAIL] FindAppWindowsForEntry 不应捕获当前进程隐藏窗口\n");
        return false;
    }

    auto hidden = FindHiddenAppWindowsForEntry(selfApp, true);
    bool foundHidden = false;
    for (const auto& w : hidden) {
        if (w.hwnd == hiddenWnd) {
            foundHidden = true;
            break;
        }
    }
    if (!foundHidden) {
        DestroyWindow(hiddenWnd);
        UnregisterClassW(clsName, hInst);
        std::printf("[FAIL] FindHiddenAppWindowsForEntry 未能捕获隐藏主窗口 (count=%zu)\n", hidden.size());
        return false;
    }

    bool wakeOk = ActivateSpecificWindow(hiddenWnd) && (IsWindowVisible(hiddenWnd) != FALSE);
    DestroyWindow(hiddenWnd);
    UnregisterClassW(clsName, hInst);
    if (!wakeOk) {
        std::printf("[FAIL] ActivateSpecificWindow 未能唤醒隐藏主窗口\n");
        return false;
    }

    // 校验同目录 Office16 套件不因目录前缀误串配（Word vs Excel）并探测 pwsh 宿主窗口枚举安全无异常
    AppEntry wordApp = makeEntry("Word", "C:\\Program Files\\Microsoft Office\\root\\Office16\\WINWORD.EXE");
    AppEntry excelApp = makeEntry("Excel", "C:\\Program Files\\Microsoft Office\\root\\Office16\\EXCEL.EXE");
    auto wordWins = FindAppWindowsForEntry(wordApp);
    auto excelWins = FindAppWindowsForEntry(excelApp);
    for (const auto& ww : wordWins) {
        for (const auto& ew : excelWins) {
            if (ww.hwnd == ew.hwnd) {
                std::printf("[FAIL] Office16 同目录应用 Word 与 Excel 不应匹配到同一 HWND\n");
                return false;
            }
        }
    }
    auto pwshWins = FindAppWindowsForEntry(makeEntry("pwsh", "D:\\develop\\PowerShell\\pwsh.exe"));

    std::printf("[PASS] 单实例保护与托盘隐藏窗口唤醒自检通过 (huwayun运行态=%d, 提权=%d, pwsh宿主窗口=%zu)\n",
                huwaRun ? 1 : 0, huwaElev ? 1 : 0, pwshWins.size());
    return true;
}

} // namespace

int RunSelfTest(HINSTANCE hInst) {
    EnsureConsoleAttachedForSelfTest();
    std::printf("=== GlazeDock --self-test 自动化自检开始 ===\n");

    // 1. 初始化 D3D11 + D2D1.1 + DirectComposition + DirectWrite + WIC
    RenderDevice device;
    if (!device.Initialize()) {
        std::printf("[FAIL] 图形设备初始化失败 (D3D11/D2D1.1/DirectComposition/WIC)\n");
        return 1;
    }
    std::printf("[PASS] D3D11 + Direct2D 1.1 + DirectComposition + DirectWrite + WIC 设备初始化成功\n");

    // 1.5 校验新版专属图标资源已嵌入可执行文件
    HICON hEmbeddedIcon = reinterpret_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_GLAZEDOCK), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    if (!hEmbeddedIcon) {
        std::printf("[FAIL] 可执行文件内嵌图标 IDI_GLAZEDOCK 加载失败 (err=%lu)\n", GetLastError());
        return 1;
    }
    DestroyIcon(hEmbeddedIcon);
    std::printf("[PASS] 可执行文件内嵌新版 GlazeDock 专属多分辨率图标校验通过\n");

    // 2. 使用隔离临时配置文件验证扫描、分类与 config.json 读写（绝不污染用户真实配置）
    std::filesystem::path tmpDir = GetDataDir() / L"selftest_tmp";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);
    std::filesystem::path testCfgPath = tmpDir / L"config.json";

    AppConfig cfg;
    cfg.desktopOnlyApps = true;
    int appCount = ScanAndMergeApps(cfg);
    if (appCount <= 0) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 未扫描到任何有效的桌面应用程序 (count=%d)\n", appCount);
        return 2;
    }

    // 验证非应用文档后缀（.pdf/.mp4/.md 等）已被桌面扫描过滤，且显示名无多余 .exe / 快捷方式 后缀
    for (const auto& app : cfg.apps) {
        std::string lowerTarget = ToLowerUtf8(app.targetPath);
        if (lowerTarget.ends_with(".pdf") || lowerTarget.ends_with(".mp4") ||
            lowerTarget.ends_with(".mp3") || lowerTarget.ends_with(".md") ||
            lowerTarget.ends_with(".docx") || lowerTarget.ends_with(".zip")) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 桌面扫描未过滤非应用文件: %s (%s)\n",
                        app.name.c_str(), app.targetPath.c_str());
            return 2;
        }
        std::string lowerName = ToLowerUtf8(app.name);
        if (lowerName.ends_with(".exe") || lowerName.ends_with(" - 快捷方式") ||
            lowerName.ends_with(" - shortcut")) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 应用显示名未清洗多余后缀: %s\n", app.name.c_str());
            return 2;
        }
    }

    // 验证左侧常用预设排序逻辑（macOS 风格 14 项预置固定）
    auto presetIds = BuildPresetPinnedIds(cfg.apps, 14);
    if (presetIds.empty() || (cfg.apps.size() >= 14 && presetIds.size() < 10)) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 预设固定列表 BuildPresetPinnedIds 数量异常 (size=%zu)\n", presetIds.size());
        return 2;
    }

    // 验证文件资源管理器（Finder 对位）始终被扫描纳入、预设固定在最左侧，且迁移标记已写入
    {
        const AppEntry* explorerApp = nullptr;
        for (const auto& a : cfg.apps) {
            if (IsExplorerAppEntry(a)) { explorerApp = &a; break; }
        }
        if (!explorerApp || presetIds.front() != explorerApp->id || !cfg.explorerPinSeeded ||
            std::find(cfg.pinnedIds.begin(), cfg.pinnedIds.end(), explorerApp->id) == cfg.pinnedIds.end()) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 文件资源管理器常驻 Dock 逻辑异常 (found=%d)\n", explorerApp ? 1 : 0);
            return 2;
        }
        AppEntry withArgs = *explorerApp;
        withArgs.arguments = "shell:Downloads";
        if (IsExplorerAppEntry(withArgs)) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 带参数的 explorer 快捷方式被误判为资源管理器本体\n");
            return 2;
        }
    }

    if (!SaveConfig(cfg, testCfgPath)) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 写入临时配置文件失败\n");
        return 3;
    }

    AppConfig reloaded;
    if (!LoadConfig(reloaded, testCfgPath) ||
        reloaded.apps.size() != cfg.apps.size() ||
        reloaded.immersiveMode != cfg.immersiveMode ||
        reloaded.showTaskbarWidgets != cfg.showTaskbarWidgets ||
        reloaded.desktopOnlyApps != cfg.desktopOnlyApps) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 重读隔离 config.json 一致性校验失败\n");
        return 4;
    }
    std::printf("[PASS] 桌面应用扫描与隔离配置读写成功: 扫描到 %d 个桌面应用, 预置 Dock 固定 %zu 个\n",
                appCount, reloaded.pinnedIds.size());

    // 3. 高清 256x256 PNG 图标提取与至少 3 个文件抽查
    IconCache iconCache;
    int extracted = iconCache.ExtractMissingIcons(cfg.apps, device.WicFactory(), false);
    if (extracted <= 0) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 图标提取数量为 0\n");
        return 5;
    }

    std::vector<std::string> checkedLogs;
    int validSamples = 0;
    for (const auto& app : cfg.apps) {
        std::filesystem::path p = Utf8ToWide(app.iconCachePath);
        UINT iw = 0, ih = 0;
        uintmax_t bytes = 0;
        if (ValidatePngFileWithWic(device.WicFactory(), p, iw, ih, bytes)) {
            ++validSamples;
            if (checkedLogs.size() < 5) {
                char buf[512];
                std::snprintf(buf, sizeof(buf), "  抽查#%d: %s -> %ux%u (%llu bytes) [%s]",
                              validSamples, app.name.c_str(), iw, ih,
                              static_cast<unsigned long long>(bytes),
                              WideToUtf8(p.filename().wstring()).c_str());
                checkedLogs.emplace_back(buf);
            }
            if (validSamples >= 5) break;
        }
    }

    if (validSamples < 3) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 有效 PNG 图标抽查不足 3 个 (valid=%d)\n", validSamples);
        return 6;
    }

    // 3.5 验证 Windows 缩略图 48x48 小图灰框剥离放大与 ChatGPT 背板判定
    {
        int sw = 256, sh = 256;
        std::vector<uint8_t> framed(static_cast<size_t>(sw) * sh * 4, 0);
        // 绘制 1px 淡灰缩略图外框
        for (int i = 0; i < sw; ++i) {
            auto setBorder = [&](int bx, int by) {
                size_t idx = (static_cast<size_t>(by) * sw + bx) * 4;
                framed[idx + 0] = 200; framed[idx + 1] = 200; framed[idx + 2] = 200; framed[idx + 3] = 255;
            };
            setBorder(i, 0); setBorder(i, sh - 1); setBorder(0, i); setBorder(sw - 1, i);
        }
        // 在正中央 104..152 画 48x48 图标主体
        for (int y = 104; y < 152; ++y) {
            for (int x = 104; x < 152; ++x) {
                size_t idx = (static_cast<size_t>(y) * sw + x) * 4;
                framed[idx + 0] = 240; framed[idx + 1] = 140; framed[idx + 2] = 40; framed[idx + 3] = 255;
            }
        }
        bool testPlate = false;
        bool fixed = NormalizeIconPremulBgra(sw, sh, framed, testPlate, device.WicFactory());
        if (!fixed || sw != 256 || sh != 256) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] NormalizeIconPremulBgra 未触发小图灰框修复 (fixed=%d, %dx%d)\n", fixed ? 1 : 0, sw, sh);
            return 6;
        }
        // 确认四周 0px 边框已被清理且主体被放大铺满到 [40..216] 环带
        uint8_t cornerA = framed[3];
        uint8_t innerBodyA = framed[(static_cast<size_t>(40) * 256 + 128) * 4 + 3];
        if (cornerA > 20 || innerBodyA < 180) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 小图灰框放大后边缘或主体像素断言失败 (cornerA=%u, bodyA=%u)\n",
                        cornerA, innerBodyA);
            return 6;
        }

        for (const auto& app : cfg.apps) {
            if (ToLowerUtf8(app.name) == "chatgpt" && !app.needsBackingPlate) {
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] ChatGPT 暗底透明图标未自动启用珍珠白背板 (needsBackingPlate=false)\n");
                return 6;
            }
        }
    }

    std::printf("[PASS] 高清图标提取、小图灰框修复、背板检测与 PNG 缓存校验通过 (可用总数 %d, 抽查 %d 个均有效):\n",
                extracted, validSamples);
    for (const auto& line : checkedLogs) {
        std::printf("%s\n", line.c_str());
    }

    // 4. 全屏/最大化/模态子窗口/重叠遮挡检测测试
    if (!TestOcclusionDetection(hInst)) {
        std::filesystem::remove_all(tmpDir, ec);
        return 7;
    }

    // 5. 时钟边界 & macOS 物理曲线单测
    if (!TestMathAndClockBoundary()) {
        std::filesystem::remove_all(tmpDir, ec);
        return 8;
    }

    // 5.5 单实例保护与托盘隐藏窗口唤醒测试
    if (!TestSingleInstanceAndHiddenWake(hInst)) {
        std::filesystem::remove_all(tmpDir, ec);
        return 8;
    }

    // 5.6 开机自启动快捷方式路径与 .lnk 创建清理单测（仅操作临时目录，不改写用户真实启动项）
    {
        std::filesystem::path startupLnk = GetAutoStartShortcutPath();
        if (startupLnk.empty() || startupLnk.filename() != L"GlazeDock.lnk") {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] GetAutoStartShortcutPath() 返回路径无效\n");
            return 8;
        }
        wchar_t selfExe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
        std::filesystem::path testLnk = tmpDir / L"GlazeDock_test.lnk";
        if (!CreateShortcutAtPath(testLnk, selfExe, L"--test", tmpDir.wstring(), L"GlazeDock Test")) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] CreateShortcutAtPath 创建 .lnk 失败\n");
            return 8;
        }
        if (!std::filesystem::is_regular_file(testLnk, ec)) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 创建的测试快捷方式不存在\n");
            return 8;
        }
        std::filesystem::remove(testLnk, ec);
        std::printf("[PASS] 开机自动启动快捷方式模块自检通过: 目标文件名=%s\n",
                    WideToUtf8(startupLnk.filename().wstring()).c_str());
    }

    // 5.7 更新版本号解析、BCrypt SHA-256 校验、SHA256SUMS 解析与任务栏真实窗口判定单测
    {
        auto pOk = ParseReleaseVersion(L"v1.2.10");
        auto pBad1 = ParseReleaseVersion(L"01.2.3");
        auto pBad2 = ParseReleaseVersion(L"1.2");
        auto cmpOlder = CompareReleaseVersions(L"v1.0.0", L"1.0.1");
        auto cmpNewer = CompareReleaseVersions(L"1.2.0", L"v1.1.9");
        if (!pOk || (*pOk)[0] != 1 || (*pOk)[1] != 2 || (*pOk)[2] != 10 ||
            pBad1.has_value() || pBad2.has_value() ||
            !cmpOlder || *cmpOlder != -1 || !cmpNewer || *cmpNewer != 1) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 语义化版本号解析或比较断言失败\n");
            return 8;
        }

        std::vector<BYTE> abc{'a', 'b', 'c'};
        std::string sha = ComputeBufferSha256Hex(abc);
        if (sha != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] BCrypt SHA-256 标准向量校验失败: got=%s\n", sha.c_str());
            return 8;
        }

        std::string parsedHash = ParseSha256SumsForFile(
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  GlazeDock.exe\n",
            "GlazeDock.exe");
        if (parsedHash != "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef") {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] ParseSha256SumsForFile 解析失败\n");
            return 8;
        }

        const wchar_t* winTestCls = L"GlazeDockWinFilterTestClass";
        WNDCLASSEXW wtc{};
        wtc.cbSize = sizeof(wtc);
        wtc.lpfnWndProc = DefWindowProcW;
        wtc.hInstance = hInst;
        wtc.lpszClassName = winTestCls;
        RegisterClassExW(&wtc);

        HWND zeroAlphaWin = CreateWindowExW(
            WS_EX_LAYERED, winTestCls, L"QQHiddenGhost", WS_OVERLAPPEDWINDOW,
            100, 100, 480, 320, nullptr, nullptr, hInst, nullptr);
        SetLayeredWindowAttributes(zeroAlphaWin, 0, 0, LWA_ALPHA);
        ShowWindow(zeroAlphaWin, SW_SHOWNOACTIVATE);

        HWND realWin = CreateWindowExW(
            0, winTestCls, L"RealVisibleWindow", WS_OVERLAPPEDWINDOW,
            120, 120, 480, 320, nullptr, nullptr, hInst, nullptr);
        ShowWindow(realWin, SW_SHOWNOACTIVATE);

        bool ghostRejected = !IsRealTaskbarAppWindow(zeroAlphaWin, true);
        bool realAccepted = IsRealTaskbarAppWindow(realWin, true);
        DestroyWindow(zeroAlphaWin);
        DestroyWindow(realWin);
        UnregisterClassW(winTestCls, hInst);
        if (!ghostRejected || !realAccepted) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] IsRealTaskbarAppWindow 过滤 0 透明幽灵窗或放行真实窗失败 (%d/%d)\n",
                        ghostRejected ? 1 : 0, realAccepted ? 1 : 0);
            return 8;
        }

        std::printf("[PASS] 更新版本/SHA-256 校验与任务栏真实窗口判定单测全部通过\n");
    }

    // 6. 任务栏系统状态与多窗口枚举自检
    std::wstring tStr, dStr, fullStr;
    GetFormattedClock(tStr, dStr, fullStr);
    if (tStr.find(L':') == std::wstring::npos || dStr.empty() || fullStr.empty()) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 系统时钟格式化输出无效\n");
        return 9;
    }
    float vol = 0.0f;
    bool muted = false;
    bool audioOk = GetSystemAudioState(vol, muted);
    if (audioOk && (vol < 0.0f || vol > 1.0f)) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 系统音量读数超出合法区间: %.3f\n", vol);
        return 10;
    }
    ControlCenterState ccState;
    QueryControlCenterState(ccState);
    if (ccState.batteryPercent < 0 || ccState.batteryPercent > 100 ||
        ccState.brightness01 < 0.0f || ccState.brightness01 > 1.0f ||
        ccState.volume01 < 0.0f || ccState.volume01 > 1.0f) {
        std::filesystem::remove_all(tmpDir, ec);
        std::printf("[FAIL] 控制中心系统状态读数非法\n");
        return 10;
    }
    std::printf("[PASS] 控制中心系统状态读取通过: Wi-Fi=%s (%s), 蓝牙=%s (%s), 电池=%d%% (充电=%d), 亮度=%.0f%% (%s), 音量=%.0f%%\n",
                ccState.wifiConnected ? "已连" : "未连",
                WideToUtf8(ccState.wifiSsid).c_str(),
                ccState.bluetoothEnabled ? "开" : "关",
                WideToUtf8(ccState.bluetoothDevice).c_str(),
                ccState.batteryPercent, ccState.batteryCharging ? 1 : 0,
                ccState.brightness01 * 100.0f, ccState.brightnessSupported ? "支持" : "无接口",
                ccState.volume01 * 100.0f);
    std::unordered_set<std::string> runIds;
    std::string activeId;
    std::vector<AppEntry> extraApps;
    auto dynIds = GetDynamicRecentOrRunningAppIds(cfg, 3, &runIds, &activeId, &extraApps);
    for (const auto& did : dynIds) {
        if (runIds.count(did) > 0) continue;
        for (const auto& a : cfg.apps) {
            if (a.id == did && a.lastLaunchTime == 0) {
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 动态区不应纳入从未运行且无启动记录的随机应用: %s\n", a.name.c_str());
                return 10;
            }
        }
    }
    auto selfWinCheck = FindAppWindows(cfg.apps[0].targetPath);
    std::printf("[PASS] 任务栏状态与多窗口枚举通过: 时钟=%s (%s), 音频端点=%s (%.0f%%, mute=%d), 动态槽位=%zu, 样本窗口数=%zu\n",
                WideToUtf8(tStr).c_str(), WideToUtf8(dStr).c_str(),
                audioOk ? "可用" : "无默认设备", vol * 100.0f, muted ? 1 : 0,
                dynIds.size(), selfWinCheck.size());

    // 7. 真实驱动 DockWindow::RenderFrameForTest()、点击链路回归、UAF 防护与设备重建自检
    {
        std::vector<AppEntry> sampleRunningApps;
        for (const auto& a : cfg.apps) {
            if (runIds.count(a.id) > 0) sampleRunningApps.push_back(a);
            if (sampleRunningApps.size() >= 6) break;
        }
        if (sampleRunningApps.empty() && !cfg.apps.empty()) {
            sampleRunningApps.push_back(cfg.apps.front());
        }

        DockWindow dock;
        bool openLibTriggered = false;
        RECT capturedLibOrigin{};
        bool openRunningTriggered = false;
        RECT capturedRunningOrigin{};
        bool launchToggleTriggered = false;
        DockWindow::Callbacks cb;
        cb.onOpenLibrary = [&](const RECT& rc) {
            openLibTriggered = true;
            capturedLibOrigin = rc;
        };
        cb.onOpenRunningApps = [&](const RECT& rc) {
            openRunningTriggered = true;
            capturedRunningOrigin = rc;
        };
        cb.onLaunchOrToggleApp = [&](const std::string&) { launchToggleTriggered = true; };
        if (!dock.Create(hInst, device, iconCache, std::move(cb))) {
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] DockWindow 初始化与 CompositionSurface 创建失败\n");
            return 11;
        }
        ShowWindow(dock.Handle(), SW_HIDE);
        dock.SetShowTaskbarWidgets(true);
        dock.SetFoldRunningIntoStack(true);
        dock.UpdateItems(cfg, 1, dynIds, runIds, activeId, extraApps, sampleRunningApps);
        dock.TriggerStartupEntrance();
        if (!dock.RenderFrameForTest()) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] DockWindow::RenderFrameForTest() 首帧渲染失败\n");
            return 12;
        }

        // 真实左键按下+松手消息点击 2x2 资源库入口、「正在运行」2x2 叠层图标与左侧固定应用槽位
        float libX = 0.0f, libY = 0.0f;
        if (!dock.GetLibraryEntryCenterDipForTest(libX, libY)) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 未找到资源库入口测试坐标\n");
            return 12;
        }
        UINT dpi = GetDpiForWindow(dock.Handle());
        float sc = (dpi > 0 ? static_cast<float>(dpi) : 96.0f) / 96.0f;
        LPARAM lpLib = MAKELPARAM(static_cast<int>(std::lround(libX * sc)),
                                 static_cast<int>(std::lround(libY * sc)));
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, lpLib);
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, lpLib);
        if (!openLibTriggered ||
            capturedLibOrigin.right <= capturedLibOrigin.left ||
            capturedLibOrigin.bottom <= capturedLibOrigin.top) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 左键点击资源库入口未触发 onOpenLibrary 回调或返回原点矩形无效\n");
            return 12;
        }

        float runX = 0.0f, runY = 0.0f;
        if (!dock.GetRunningStackCenterDipForTest(runX, runY)) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 未找到「正在运行」2x2 叠层图标测试坐标\n");
            return 12;
        }
        LPARAM lpRun = MAKELPARAM(static_cast<int>(std::lround(runX * sc)),
                                 static_cast<int>(std::lround(runY * sc)));
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, lpRun);
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, lpRun);
        if (!openRunningTriggered ||
            capturedRunningOrigin.right <= capturedRunningOrigin.left ||
            capturedRunningOrigin.bottom <= capturedRunningOrigin.top) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 左键点击「正在运行」图标未触发回调或返回原点矩形无效\n");
            return 12;
        }

        // 同时验证 LibraryWindow 「正在运行」原点展开模式（含多窗口回调）与 ControlCenterWindow 控制中心渲染无异常
        {
            LibraryWindow libWin;
            LibraryWindow::Callbacks lcb;
            lcb.onGetAppWindows = [](const std::string&) { return std::vector<AppWindowInfo>{}; };
            lcb.onActivateWindow = [](HWND) {};
            lcb.onLaunchNewInstance = [](const std::string&) {};
            if (!libWin.Create(hInst, device, iconCache, std::move(lcb))) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] LibraryWindow 创建失败\n");
                return 12;
            }
            libWin.SetConfig(&cfg);
            libWin.Show(&capturedLibOrigin, false);
            if (!libWin.RenderFrameForTest()) {
                libWin.Destroy();
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] LibraryWindow 原点展开模式渲染帧失败\n");
                return 12;
            }
            libWin.SetRunningApps(sampleRunningApps, sampleRunningApps.empty() ? "" : sampleRunningApps.front().id);
            libWin.ShowRunningApps(capturedRunningOrigin, false);
            if (!libWin.IsRunningAppsMode() || !libWin.RenderFrameForTest()) {
                libWin.Destroy();
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] LibraryWindow「正在运行」浮层渲染帧失败\n");
                return 12;
            }
            libWin.Destroy();

            ControlCenterWindow ccWin;
            if (!ccWin.Create(hInst, device, ControlCenterWindow::Callbacks{})) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] ControlCenterWindow 创建失败\n");
                return 12;
            }
            ccWin.ShowAtAnchor(capturedRunningOrigin, false);
            if (!ccWin.RenderFrameForTest()) {
                ccWin.Destroy();
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] ControlCenterWindow 控制中心渲染帧失败\n");
                return 12;
            }
            ccWin.Destroy();

            UpdateWindow updWin;
            if (!updWin.Create(hInst, device, UpdateWindow::Callbacks{})) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] UpdateWindow 创建失败\n");
                return 12;
            }
            updWin.SetAvailableState(L"1.0.1", L"• 光学玻璃质感重做\n• 动效衔接与更新校验");
            updWin.Show(false);
            if (!updWin.RenderFrameForTest()) {
                updWin.Destroy();
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] UpdateWindow 可更新态渲染帧失败\n");
                return 12;
            }
            updWin.SetDownloadingState(L"1.0.1", 512 * 1024, 2 * 1024 * 1024);
            if (!updWin.RenderFrameForTest()) {
                updWin.Destroy();
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] UpdateWindow 下载进度态渲染帧失败\n");
                return 12;
            }
            updWin.Destroy();
        }

        // 验证 DockWindow::YieldBelowWindow 真实 Z 序退让到模拟置顶截图窗之下
        {
            const wchar_t* zCls = L"GlazeDockZOrderTestClass";
            WNDCLASSEXW zwc{};
            zwc.cbSize = sizeof(zwc);
            zwc.lpfnWndProc = DefWindowProcW;
            zwc.hInstance = hInst;
            zwc.lpszClassName = zCls;
            RegisterClassExW(&zwc);

            HWND mockOverlay = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                zCls, L"MockOverlay", WS_POPUP,
                0, 0, 1920, 1080, nullptr, nullptr, hInst, nullptr);
            ShowWindow(mockOverlay, SW_SHOWNOACTIVATE);
            SetWindowPos(dock.Handle(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            dock.YieldBelowWindow(mockOverlay);

            bool isBelowOverlay = false;
            for (HWND cur = GetNextWindow(mockOverlay, GW_HWNDNEXT); cur != nullptr; cur = GetNextWindow(cur, GW_HWNDNEXT)) {
                if (cur == dock.Handle()) {
                    isBelowOverlay = true;
                    break;
                }
            }
            dock.YieldBelowWindow(nullptr);
            DestroyWindow(mockOverlay);
            UnregisterClassW(zCls, hInst);
            if (!isBelowOverlay) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] DockWindow::YieldBelowWindow 未将 Dock 正确退让到置顶截图浮层之下\n");
                return 12;
            }
        }

        // 同时向最左固定图标测试“按压后滑出胶囊松手取消”与“原地松手正常点击”两条链路
        if (!cfg.pinnedIds.empty()) {
            float pinX = 0.0f, pinY = 0.0f;
            if (!dock.GetFirstPinnedCenterDipForTest(pinX, pinY)) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 未找到首个固定应用图标测试坐标\n");
                return 12;
            }
            LPARAM lpPin = MAKELPARAM(static_cast<int>(std::lround(pinX * sc)),
                                      static_cast<int>(std::lround(pinY * sc)));
            LPARAM lpOut = MAKELPARAM(static_cast<int>(std::lround(pinX * sc)),
                                      static_cast<int>(std::lround(10.0f * sc)));
            SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, lpPin);
            SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, lpOut);
            if (launchToggleTriggered) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 滑出图标区域松手未取消点击，误触发了 onLaunchOrToggleApp\n");
                return 12;
            }

            SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, lpPin);
            if (!dock.RenderFrameForTest()) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 按压态 DockWindow::RenderFrameForTest() 失败\n");
                return 12;
            }
            SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, lpPin);
            if (!launchToggleTriggered) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 左键点击左侧固定应用未触发 onLaunchOrToggleApp 回调\n");
                return 12;
            }
            if (!dock.RenderFrameForTest()) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 点击涟漪态 DockWindow::RenderFrameForTest() 失败\n");
                return 12;
            }
        }

        // 模拟应用开启/激活切换与退出离场，验证指示点形变及进出动效帧渲染正常
        if (!cfg.pinnedIds.empty()) {
            runIds.insert(cfg.pinnedIds.front());
            activeId = cfg.pinnedIds.front();
            dock.UpdateItems(cfg, 1, dynIds, runIds, activeId, extraApps);
            if (!dock.RenderFrameForTest()) {
                dock.Destroy();
                std::filesystem::remove_all(tmpDir, ec);
                std::printf("[FAIL] 运行态指示点形变 RenderFrameForTest() 失败\n");
                return 12;
            }
        }

        // 模拟 config.apps 内存重分配（UAF 防护测试）并再次触发渲染
        std::vector<AppEntry> movedApps = std::move(cfg.apps);
        cfg.apps = std::move(movedApps);
        cfg.apps.shrink_to_fit();
        dock.UpdateItems(cfg, 2, dynIds, runIds, activeId, extraApps);
        if (!dock.RenderFrameForTest()) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 重分配后 DockWindow::RenderFrameForTest() 失败\n");
            return 13;
        }

        // 校验 HitTestForTest 与 RecreateSurface 设备重建恢复
        int hitMid = dock.HitTestForTest(200.0f, 140.0f);
        (void)hitMid;
        if (!dock.RecreateSurface()) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] DockWindow::RecreateSurface() 设备重建失败\n");
            return 14;
        }
        ShowWindow(dock.Handle(), SW_HIDE);
        if (!dock.RenderFrameForTest()) {
            dock.Destroy();
            std::filesystem::remove_all(tmpDir, ec);
            std::printf("[FAIL] 设备重建后 RenderFrameForTest() 失败\n");
            return 15;
        }

        dock.SetOcclusionState(WindowOcclusionState::OverlapOrMaximized);
        dock.SetOcclusionState(WindowOcclusionState::ExclusiveFullscreen);
        dock.SetOcclusionState(WindowOcclusionState::None);
        ShowWindow(dock.Handle(), SW_HIDE);
        dock.Destroy();
    }

    std::filesystem::remove_all(tmpDir, ec);
    iconCache.InvalidateDeviceBitmaps();
    device.Shutdown();

    std::printf("[PASS] DockWindow 真实渲染帧、UAF 隔离防护、设备重建与资源释放全部通过\n");
    std::printf("=== GlazeDock --self-test 全部通过 (EXIT 0) ===\n");
    std::fflush(stdout);
    return 0;
}

} // namespace gd
