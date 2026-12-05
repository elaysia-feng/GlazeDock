#include "fullscreen_monitor.hpp"
#include "app_scanner.hpp"
#include "utf_util.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <filesystem>
#include <unordered_map>

namespace gd {

namespace {

bool IsShellDesktopClass(const wchar_t* clsName) {
    return _wcsicmp(clsName, L"Progman") == 0 ||
           _wcsicmp(clsName, L"WorkerW") == 0 ||
           _wcsicmp(clsName, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(clsName, L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(clsName, L"NotifyIconOverflowWindow") == 0 ||
           _wcsicmp(clsName, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           _wcsicmp(clsName, L"Shell_InputSwitchTopLevelWindow") == 0 ||
           _wcsicmp(clsName, L"Windows.UI.Core.CoreWindow") == 0;
}

bool GetExactWindowRect(HWND hwnd, RECT& outRect) {
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outRect, sizeof(outRect)))) {
        if (outRect.right > outRect.left && outRect.bottom > outRect.top) {
            return true;
        }
    }
    return GetWindowRect(hwnd, &outRect) && outRect.right > outRect.left && outRect.bottom > outRect.top;
}

bool RectsIntersect(const RECT& a, const RECT& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

bool QueryProcessImagePath(DWORD pid, std::wstring& outPath) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    wchar_t exePath[MAX_PATH * 2] = {};
    DWORD size = MAX_PATH * 2;
    BOOL ok = QueryFullProcessImageNameW(hProc, 0, exePath, &size);
    CloseHandle(hProc);
    if (!ok || exePath[0] == L'\0') return false;
    outPath = exePath;
    return true;
}

bool IsIgnoredBackgroundProcess(const std::wstring& normPath) {
    return normPath.find(L"\\textinputhost.exe") != std::wstring::npos ||
           normPath.find(L"\\shellexperiencehost.exe") != std::wstring::npos ||
           normPath.find(L"\\searchhost.exe") != std::wstring::npos ||
           normPath.find(L"\\startmenuexperiencehost.exe") != std::wstring::npos;
}

bool ResolveWindowExePath(HWND hwnd, std::wstring& outExePath) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    if (!QueryProcessImagePath(pid, outExePath)) return false;
    std::wstring norm = NormalizePath(outExePath);

    // 对 UWP 宿主窗口 ApplicationFrameHost.exe，深入子窗口查找真实的 UWP 应用进程路径
    if (norm.find(L"\\applicationframehost.exe") != std::wstring::npos) {
        struct UwpChildCtx {
            DWORD hostPid = 0;
            std::wstring realExe;
        } uctx{pid, {}};

        EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
            auto* uc = reinterpret_cast<UwpChildCtx*>(lp);
            DWORD cpid = 0;
            GetWindowThreadProcessId(child, &cpid);
            if (cpid != 0 && cpid != uc->hostPid) {
                std::wstring path;
                if (QueryProcessImagePath(cpid, path)) {
                    std::wstring cnorm = NormalizePath(path);
                    if (cnorm.find(L"\\applicationframehost.exe") == std::wstring::npos) {
                        uc->realExe = std::move(path);
                        return FALSE;
                    }
                }
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&uctx));

        if (!uctx.realExe.empty()) {
            outExePath = std::move(uctx.realExe);
            return true;
        }
        return false;
    }

    return !IsIgnoredBackgroundProcess(norm);
}

struct RunningEnumCtx {
    const std::unordered_map<std::wstring, std::string>* normPathToId = nullptr;
    const std::unordered_map<std::wstring, std::string>* exeNameToId = nullptr;
    const std::vector<std::pair<std::wstring, std::string>>* dirPrefixesToId = nullptr;
    const std::unordered_map<DWORD, std::pair<DWORD, std::wstring>>* pidTree = nullptr;
    std::string pwshFallbackId;
    HWND fgHwnd = nullptr;
    std::unordered_set<std::string> runningIds;
    std::string activeAppId;
    std::unordered_map<std::string, AppEntry> runtimeExtraById;
    std::vector<AppEntry> runtimeExtraApps;
};

BOOL CALLBACK EnumRunningAppsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<RunningEnumCtx*>(lParam);
    if (!IsRealTaskbarAppWindow(hwnd, false)) return TRUE;

    wchar_t clsName[128] = {};
    if (GetClassNameW(hwnd, clsName, 128) > 0 && IsShellDesktopClass(clsName)) {
        return TRUE;
    }

    std::wstring exePath;
    if (!ResolveWindowExePath(hwnd, exePath)) return TRUE;

    std::wstring norm = NormalizePath(exePath);
    if (norm.empty()) return TRUE;

    std::wstring exeName = ToLowerWide(std::filesystem::path(norm).filename().wstring());
    if ((exeName == L"conhost.exe" || exeName == L"openconsole.exe") && ctx->pidTree) {
        DWORD wpid = 0;
        GetWindowThreadProcessId(hwnd, &wpid);
        auto pit = ctx->pidTree->find(wpid);
        if (pit != ctx->pidTree->end() && pit->second.first != 0) {
            HANDLE hParent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pit->second.first);
            if (hParent) {
                wchar_t pBuf[MAX_PATH * 2] = {};
                DWORD pSz = MAX_PATH * 2;
                if (QueryFullProcessImageNameW(hParent, 0, pBuf, &pSz) && pBuf[0] != L'\0') {
                    exePath = pBuf;
                    norm = NormalizePath(exePath);
                    exeName = ToLowerWide(std::filesystem::path(norm).filename().wstring());
                }
                CloseHandle(hParent);
            }
        }
    }

    std::string appId;
    auto it = ctx->normPathToId->find(norm);
    if (it != ctx->normPathToId->end()) {
        appId = it->second;
    } else if (exeName == L"windowsterminal.exe" && !ctx->pwshFallbackId.empty()) {
        wchar_t wtTitle[256] = {};
        GetWindowTextW(hwnd, wtTitle, 256);
        std::string wtLow = ToLowerUtf8(WideToUtf8(wtTitle));
        bool looksCmd = (wtLow.find("command prompt") != std::string::npos ||
                         wtLow.find("命令提示符") != std::string::npos ||
                         wtLow.find("cmd.exe") != std::string::npos);
        if (!looksCmd) {
            appId = ctx->pwshFallbackId;
        }
    }

    if (appId.empty() && ctx->exeNameToId) {
        auto nit = ctx->exeNameToId->find(exeName);
        if (nit != ctx->exeNameToId->end()) {
            appId = nit->second;
        }
    }
    if (appId.empty() && ctx->dirPrefixesToId) {
        for (const auto& kv : *ctx->dirPrefixesToId) {
            if (!kv.first.empty() && norm.rfind(kv.first + L"\\", 0) == 0) {
                appId = kv.second;
                break;
            }
        }
    }
    if (appId.empty()) {
        appId = HashIdHex(norm);
        if (ctx->runtimeExtraById.find(appId) == ctx->runtimeExtraById.end()) {
            AppEntry extra;
            extra.id = appId;
            std::filesystem::path p(exePath);
            std::wstring stem = p.stem().wstring();
            extra.name = WideToUtf8(stem.empty() ? L"应用" : stem);
            extra.targetPath = WideToUtf8(exePath);
            extra.workingDir = WideToUtf8(p.parent_path().wstring());
            extra.category = "其他";
            extra.iconCachePath = WideToUtf8((GetIconCacheDir() / (Utf8ToWide(appId) + L".png")).wstring());
            ctx->runtimeExtraById[appId] = extra;
            ctx->runtimeExtraApps.push_back(std::move(extra));
        }
    }

    ctx->runningIds.insert(appId);
    if (hwnd == ctx->fgHwnd && ctx->activeAppId.empty()) {
        ctx->activeAppId = appId;
    }
    return TRUE;
}

} // namespace

namespace {

bool IsSingleWindowOccluding(HWND hwnd,
                             const RECT& dockMonitorRect,
                             const RECT& dockCapsuleScreenRect) {
    if (!hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;

    wchar_t clsName[128] = {};
    if (GetClassNameW(hwnd, clsName, 128) > 0 && IsShellDesktopClass(clsName)) {
        return false;
    }

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    RECT wr{};
    if (!GetExactWindowRect(hwnd, wr)) return false;
    if (!RectsIntersect(wr, dockMonitorRect)) return false;

    if (IsZoomed(hwnd)) return true;

    bool coversMonitor =
        wr.left <= dockMonitorRect.left + 4 &&
        wr.top <= dockMonitorRect.top + 4 &&
        wr.right >= dockMonitorRect.right - 4 &&
        wr.bottom >= dockMonitorRect.bottom - 4;
    if (coversMonitor) return true;

    if (dockCapsuleScreenRect.right > dockCapsuleScreenRect.left &&
        dockCapsuleScreenRect.bottom > dockCapsuleScreenRect.top &&
        RectsIntersect(wr, dockCapsuleScreenRect)) {
        return true;
    }
    return false;
}

} // namespace

WindowOcclusionState EvaluateWindowOcclusion(HWND fg,
                                             const RECT& dockMonitorRect,
                                             const RECT& dockCapsuleScreenRect,
                                             bool allowOwnProcessForTest) {
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        return WindowOcclusionState::None;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || (!allowOwnProcessForTest && pid == GetCurrentProcessId())) {
        return WindowOcclusionState::None;
    }

    if (IsSingleWindowOccluding(fg, dockMonitorRect, dockCapsuleScreenRect)) {
        return WindowOcclusionState::OverlapOrMaximized;
    }

    // 关键修复：若当前前景是一个小尺寸模态弹窗（如“另存为”/查找框/设置弹框），追溯其顶层所有者窗口
    HWND rootOwner = GetAncestor(fg, GA_ROOTOWNER);
    if (rootOwner && rootOwner != fg) {
        DWORD ownerPid = 0;
        GetWindowThreadProcessId(rootOwner, &ownerPid);
        if (ownerPid != 0 && (allowOwnProcessForTest || ownerPid != GetCurrentProcessId())) {
            if (IsSingleWindowOccluding(rootOwner, dockMonitorRect, dockCapsuleScreenRect)) {
                return WindowOcclusionState::OverlapOrMaximized;
            }
        }
    }

    // 若非自检隔离测试，按 Z 序检查下方可见普通桌面窗口（遇到桌面壳即停止），避免非前景全屏/最大化底层窗口被小悬浮窗盖住时 Dock 穿透出现
    if (!allowOwnProcessForTest) {
        struct ZOrderOccCtx {
            RECT mon{};
            RECT cap{};
            bool occluded = false;
        } zctx{dockMonitorRect, dockCapsuleScreenRect, false};

        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<ZOrderOccCtx*>(lp);
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

            int cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
                return TRUE;
            }
            RECT wr{};
            if (!GetWindowRect(hwnd, &wr) || (wr.right - wr.left) < 4 || (wr.bottom - wr.top) < 4) {
                return TRUE;
            }

            wchar_t cls[128] = {};
            if (GetClassNameW(hwnd, cls, 128) > 0) {
                if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0) {
                    return FALSE;
                }
                if (IsShellDesktopClass(cls)) return TRUE;
            }

            LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
            if (ex & WS_EX_TOOLWINDOW) return TRUE;

            DWORD wpid = 0;
            GetWindowThreadProcessId(hwnd, &wpid);
            if (wpid == 0 || wpid == GetCurrentProcessId()) return TRUE;

            if (IsSingleWindowOccluding(hwnd, c->mon, c->cap)) {
                c->occluded = true;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&zctx));

        if (zctx.occluded) {
            return WindowOcclusionState::OverlapOrMaximized;
        }
    }

    return WindowOcclusionState::None;
}

WindowOcclusionState GetForegroundOcclusionState(const RECT& dockMonitorRect,
                                                 const RECT& dockCapsuleScreenRect) {
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN) {
            return WindowOcclusionState::ExclusiveFullscreen;
        }
    }
    return EvaluateWindowOcclusion(GetForegroundWindow(), dockMonitorRect, dockCapsuleScreenRect);
}

HWND FindFullscreenTopmostOverlay(const RECT& dockMonitorRect, bool allowOwnProcessForTest) {
    LONG monW = dockMonitorRect.right - dockMonitorRect.left;
    LONG monH = dockMonitorRect.bottom - dockMonitorRect.top;
    if (monW <= 0 || monH <= 0) return nullptr;

    struct OverlayCtx {
        RECT mon{};
        LONG minW = 0;
        LONG minH = 0;
        DWORD selfPid = 0;
        bool allowOwn = false;
        HWND found = nullptr;
    } octx{
        dockMonitorRect,
        static_cast<LONG>(monW * 0.95),
        static_cast<LONG>(monH * 0.95),
        GetCurrentProcessId(),
        allowOwnProcessForTest,
        nullptr
    };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<OverlayCtx*>(lp);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TOPMOST) == 0) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || (!c->allowOwn && pid == c->selfPid)) return TRUE;

        wchar_t clsName[128] = {};
        if (GetClassNameW(hwnd, clsName, 128) > 0 && IsShellDesktopClass(clsName)) {
            return TRUE;
        }

        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
            return TRUE;
        }

        RECT wr{};
        if (!GetExactWindowRect(hwnd, wr)) return TRUE;
        if (!RectsIntersect(wr, c->mon)) return TRUE;

        if ((wr.right - wr.left) >= c->minW && (wr.bottom - wr.top) >= c->minH) {
            c->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&octx));

    return octx.found;
}

bool IsForegroundFullscreenApp() {
    POINT ptOrigin{0, 0};
    HMONITOR mon = MonitorFromPoint(ptOrigin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;
    RECT empty{};
    return GetForegroundOcclusionState(mi.rcMonitor, empty) != WindowOcclusionState::None;
}

void CollectRunningDesktopAppsImpl(const AppConfig& config,
                                   std::unordered_set<std::string>& outRunningIds,
                                   std::unordered_set<std::string>* outVisibleRunningIds,
                                   std::string& outActiveAppId,
                                   std::vector<AppEntry>& outRuntimeExtraApps) {
    std::unordered_set<std::string> pinnedSet(config.pinnedIds.begin(), config.pinnedIds.end());
    std::unordered_map<std::wstring, std::string> normPathToId;
    std::unordered_map<std::wstring, std::string> exeNameToId;
    std::vector<std::pair<std::wstring, std::string>> dirPrefixesToId;

    auto isGenericExe = [](const std::wstring& fnLow) {
        return fnLow == L"launcher.exe" || fnLow == L"app.exe" || fnLow == L"main.exe" ||
               fnLow == L"cmd.exe" || fnLow == L"powershell.exe" || fnLow == L"pwsh.exe" ||
               fnLow == L"python.exe" || fnLow == L"pythonw.exe" ||
               fnLow == L"java.exe" || fnLow == L"javaw.exe" ||
               fnLow == L"node.exe" || fnLow == L"rundll32.exe";
    };

    std::string pwshId;
    bool hasExplicitWt = false;
    for (const auto& app : config.apps) {
        if (app.hidden) continue;
        std::string targetLow = ToLowerUtf8(app.targetPath);
        if (targetLow.rfind("shell:appsfolder\\", 0) == 0) {
            if (targetLow.find("openai.codex") != std::string::npos) {
                // 仅映射 ChatGPT.exe，不映射 CLI codex.exe，避免命令行工具误点亮 ChatGPT 图标
                exeNameToId.emplace(L"chatgpt.exe", app.id);
            }
            continue;
        }
        if (targetLow.ends_with(".url")) continue;
        std::string argsLow = ToLowerUtf8(app.arguments);
        if (!argsLow.empty() &&
            (targetLow.find("chrome_proxy.exe") != std::string::npos ||
             targetLow.find("msedge_proxy.exe") != std::string::npos ||
             targetLow.find("\\hyp.exe") != std::string::npos ||
             argsLow.find("--pin-url=") != std::string::npos ||
             argsLow.find("--app=") != std::string::npos ||
             argsLow.find("--app-id=") != std::string::npos ||
             argsLow.find("--game=") != std::string::npos)) {
            continue;
        }

        std::wstring norm = NormalizePath(Utf8ToWide(app.targetPath));
        normPathToId[norm] = app.id;
        std::wstring dirPrefix = ExtractAppFamilyDirPrefix(norm, false);
        if (!dirPrefix.empty()) {
            dirPrefixesToId.emplace_back(std::move(dirPrefix), app.id);
        }
        std::wstring fn = ToLowerWide(std::filesystem::path(norm).filename().wstring());
        if (fn == L"pwsh.exe" && pwshId.empty()) pwshId = app.id;
        if (fn == L"windowsterminal.exe") hasExplicitWt = true;
        if (!fn.empty() && !isGenericExe(fn) && exeNameToId.find(fn) == exeNameToId.end()) {
            exeNameToId[fn] = app.id;
        }
    }

    std::unordered_map<DWORD, std::pair<DWORD, std::wstring>> pidTree;
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    pidTree[pe.th32ProcessID] = {pe.th32ParentProcessID, ToLowerWide(pe.szExeFile)};
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
    }

    RunningEnumCtx ctx;
    ctx.normPathToId = &normPathToId;
    ctx.exeNameToId = &exeNameToId;
    ctx.dirPrefixesToId = &dirPrefixesToId;
    ctx.pidTree = &pidTree;
    if (!hasExplicitWt && !pwshId.empty()) {
        ctx.pwshFallbackId = pwshId;
    }
    ctx.fgHwnd = GetForegroundWindow();
    EnumWindows(EnumRunningAppsProc, reinterpret_cast<LPARAM>(&ctx));

    if (outVisibleRunningIds) {
        *outVisibleRunningIds = ctx.runningIds;
    }

    // 补充感知缩入托盘或后台常驻运行的单实例应用（严格隔离会话，排除 Session 0 系统服务与辅助守护进程）
    std::unordered_map<std::wstring, std::string> bgNormToId;
    std::unordered_map<std::wstring, std::string> bgExeToId;
    for (const auto& app : config.apps) {
        if (app.hidden || ctx.runningIds.count(app.id) > 0) continue;
        if (IsExplorerAppEntry(app)) continue; // explorer.exe 外壳常驻，仅凭真实文件窗口判定运行态
        bool trackBg = (!SupportsMultipleInstances(app)) || (pinnedSet.count(app.id) > 0);
        if (!trackBg) continue;
        std::string targetLow = ToLowerUtf8(app.targetPath);
        if (targetLow.rfind("shell:appsfolder\\", 0) == 0) {
            if (targetLow.find("openai.codex") != std::string::npos) {
                bgExeToId.emplace(L"chatgpt.exe", app.id);
            }
            continue;
        }
        if (targetLow.ends_with(".url")) continue;
        std::wstring norm = NormalizePath(Utf8ToWide(app.targetPath));
        std::wstring fn = ToLowerWide(std::filesystem::path(norm).filename().wstring());
        if (fn.empty() || isGenericExe(fn)) continue;
        if (!norm.empty()) bgNormToId[norm] = app.id;
        bgExeToId.emplace(fn, app.id);
    }

    if (!bgNormToId.empty() || !bgExeToId.empty()) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            DWORD selfPid = GetCurrentProcessId();
            DWORD mySession = 0;
            bool hasMySession = (ProcessIdToSessionId(selfPid, &mySession) != FALSE);
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ProcessID == 0 || pe.th32ProcessID == selfPid) continue;
                    if (hasMySession) {
                        DWORD procSession = 0;
                        if (ProcessIdToSessionId(pe.th32ProcessID, &procSession) && procSession != mySession) {
                            continue;
                        }
                    }
                    std::wstring fnLow = ToLowerWide(pe.szExeFile);
                    if (IsIgnoredBackgroundServiceExeName(fnLow)) continue;

                    std::wstring fullNorm;
                    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                    if (hProc) {
                        wchar_t buf[MAX_PATH * 2] = {};
                        DWORD sz = MAX_PATH * 2;
                        if (QueryFullProcessImageNameW(hProc, 0, buf, &sz) && buf[0] != L'\0') {
                            fullNorm = NormalizePath(buf);
                        }
                        CloseHandle(hProc);
                    }
                    if (!fullNorm.empty()) {
                        auto it = bgNormToId.find(fullNorm);
                        if (it != bgNormToId.end()) {
                            ctx.runningIds.insert(it->second);
                            continue;
                        }
                        for (const auto& kv : dirPrefixesToId) {
                            if (!kv.first.empty() && fullNorm.rfind(kv.first + L"\\", 0) == 0) {
                                ctx.runningIds.insert(kv.second);
                                break;
                            }
                        }
                    }
                    auto eit = bgExeToId.find(fnLow);
                    if (eit != bgExeToId.end()) {
                        ctx.runningIds.insert(eit->second);
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
    }

    outRunningIds = std::move(ctx.runningIds);
    outActiveAppId = std::move(ctx.activeAppId);
    outRuntimeExtraApps = std::move(ctx.runtimeExtraApps);
}

void CollectRunningDesktopApps(const AppConfig& config,
                               std::unordered_set<std::string>& outRunningIds,
                               std::string& outActiveAppId,
                               std::vector<AppEntry>& outRuntimeExtraApps) {
    CollectRunningDesktopAppsImpl(config, outRunningIds, nullptr, outActiveAppId, outRuntimeExtraApps);
}

std::vector<std::string> GetDynamicRecentOrRunningAppIds(
    const AppConfig& config,
    size_t maxCount,
    std::unordered_set<std::string>* outRunningIds,
    std::string* outActiveAppId,
    std::vector<AppEntry>* outRuntimeExtraApps,
    std::unordered_set<std::string>* outVisibleRunningIds) {
    std::unordered_set<std::string> pinnedSet(config.pinnedIds.begin(), config.pinnedIds.end());
    std::unordered_set<std::string> runningIds;
    std::unordered_set<std::string> visibleRunningIds;
    std::string activeId;
    std::vector<AppEntry> extras;
    CollectRunningDesktopAppsImpl(config, runningIds, &visibleRunningIds, activeId, extras);

    if (outRunningIds) *outRunningIds = runningIds;
    if (outActiveAppId) *outActiveAppId = activeId;
    if (outRuntimeExtraApps) *outRuntimeExtraApps = extras;
    if (outVisibleRunningIds) *outVisibleRunningIds = visibleRunningIds;

    struct Candidate {
        std::string id;
        bool visibleWindow = false;
        bool running = false;
        bool active = false;
        int64_t lastLaunch = 0;
        int64_t launchCount = 0;
    };
    std::vector<Candidate> visibleList;
    std::vector<Candidate> recentList;
    std::unordered_set<std::string> used;

    for (const auto& app : config.apps) {
        if (app.hidden || pinnedSet.count(app.id)) continue;
        bool isRunning = runningIds.count(app.id) > 0;
        bool isVisible = visibleRunningIds.count(app.id) > 0;
        if (isVisible) {
            visibleList.push_back({app.id, true, true, (app.id == activeId), app.lastLaunchTime, app.launchCount});
            used.insert(app.id);
        } else if (isRunning || app.lastLaunchTime > 0) {
            recentList.push_back({app.id, false, isRunning, (app.id == activeId), app.lastLaunchTime, app.launchCount});
            used.insert(app.id);
        }
    }

    // 纳入当前正在运行但未在配置内的可见第三方/便携程序
    for (const auto& ex : extras) {
        if (pinnedSet.count(ex.id) || used.count(ex.id)) continue;
        visibleList.push_back({ex.id, true, true, (ex.id == activeId), ex.lastLaunchTime, ex.launchCount});
        used.insert(ex.id);
    }

    auto cmpCandidate = [](const Candidate& a, const Candidate& b) {
        if (a.running != b.running) return a.running > b.running;
        if (a.active != b.active) return a.active > b.active;
        if (a.lastLaunch != b.lastLaunch) return a.lastLaunch > b.lastLaunch;
        return a.launchCount > b.launchCount;
    };
    std::stable_sort(visibleList.begin(), visibleList.end(), cmpCandidate);
    std::stable_sort(recentList.begin(), recentList.end(), cmpCandidate);

    // macOS 逻辑：全部可见运行中应用优先显示（设安全上限 10），最近使用/后台托盘应用最多显示 maxCount 个（默认 3）
    constexpr size_t kMaxVisibleDynamic = 10;
    std::vector<std::string> out;
    for (size_t i = 0; i < visibleList.size() && i < kMaxVisibleDynamic; ++i) {
        out.push_back(visibleList[i].id);
    }
    for (size_t i = 0; i < recentList.size() && i < maxCount; ++i) {
        out.push_back(recentList[i].id);
    }
    return out;
}

} // namespace gd
