#include "app_scanner.hpp"
#include "com_ptr.hpp"
#include "utf_util.hpp"

#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

namespace gd {

namespace {

int64_t FileTimeToUnixSeconds(const FILETIME& ft) {
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    // FILETIME 纪元为 1601-01-01，Unix 纪元为 1970-01-01，差值为 11644473600 秒
    constexpr uint64_t kEpochDiff = 11644473600ULL;
    uint64_t secs = uli.QuadPart / 10000000ULL;
    if (secs < kEpochDiff) return 0;
    return static_cast<int64_t>(secs - kEpochDiff);
}

int64_t NowUnixSeconds() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

std::wstring CleanDisplayName(std::wstring_view raw) {
    std::wstring s(raw);
    auto trim = [](std::wstring& t) {
        while (!t.empty() && (t.back() == L' ' || t.back() == L'\t' || t.back() == L'\r' || t.back() == L'\n')) {
            t.pop_back();
        }
        size_t start = 0;
        while (start < t.size() && (t[start] == L' ' || t[start] == L'\t' || t[start] == L'\r' || t[start] == L'\n')) {
            ++start;
        }
        if (start > 0) t.erase(0, start);
    };
    trim(s);

    static const wchar_t* kSuffixes[] = {L" - 快捷方式", L" - shortcut", L".exe"};
    bool stripped = true;
    while (stripped) {
        stripped = false;
        std::wstring low = ToLowerWide(s);
        for (const wchar_t* sufW : kSuffixes) {
            std::wstring suf(sufW);
            if (low.size() > suf.size() &&
                low.compare(low.size() - suf.size(), suf.size(), suf) == 0) {
                s.resize(s.size() - suf.size());
                trim(s);
                stripped = true;
                break;
            }
        }
    }
    return s.empty() ? std::wstring(raw) : s;
}

bool ContainsAny(const std::string& haystackLower, const std::vector<std::string>& needles) {
    for (const auto& n : needles) {
        if (haystackLower.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsIgnoredShortcut(const std::wstring& nameW, const std::wstring& targetW, const std::wstring& argsW) {
    std::string nameLower = ToLowerUtf8(WideToUtf8(nameW));
    std::string targetLower = ToLowerUtf8(WideToUtf8(targetW));
    std::string argsLower = ToLowerUtf8(WideToUtf8(argsW));

    static const std::vector<std::string> kIgnoreWords = {
        "uninstall", "卸载", "uninst", "remove", "repair", "修复",
        "readme", "manual", "help", "documentation", "docs", "release notes",
        "website", "homepage", "主页", "帮助", "说明", "文档", "反馈", "用户手册",
        "更新日志", "changelog", "license", "关于", "检查更新"
    };

    if (ContainsAny(nameLower, kIgnoreWords)) return true;

    if (targetLower.find("http://") != std::string::npos ||
        targetLower.find("https://") != std::string::npos ||
        targetLower.find("ms-settings:") != std::string::npos) {
        return true;
    }

    if (targetLower.find("unins0") != std::string::npos ||
        targetLower.find("uninstall") != std::string::npos) {
        return true;
    }

    // 仅当为纯网页说明/帮助/官网链接且不是浏览器 PWA（chrome_proxy / msedge_proxy）时过滤
    bool isPwaProxy = (targetLower.find("chrome_proxy.exe") != std::string::npos ||
                       targetLower.find("msedge_proxy.exe") != std::string::npos);
    if (!isPwaProxy &&
        (argsLower.find("http://") != std::string::npos || argsLower.find("https://") != std::string::npos) &&
        (nameLower.find("网站") != std::string::npos || nameLower.find("官网") != std::string::npos ||
         nameLower.find("support") != std::string::npos || nameLower.find("help") != std::string::npos)) {
        return true;
    }

    // 过滤非可执行文件（如 .html, .chm, .txt, .pdf）
    std::filesystem::path tp(targetW);
    std::wstring ext = ToLowerWide(tp.extension().wstring());
    if (ext != L".exe" && ext != L".bat" && ext != L".cmd" && ext != L".msc") {
        return true;
    }

    // 检查目标是否存在
    DWORD attr = GetFileAttributesW(targetW.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }

    return false;
}

bool ResolveShortcut(const std::filesystem::path& lnkPath,
                     std::wstring& outTarget,
                     std::wstring& outArgs,
                     std::wstring& outWorkDir) {
    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(shellLink.GetAddressOf()));
    if (FAILED(hr) || !shellLink) return false;

    ComPtr<IPersistFile> persist;
    hr = shellLink->QueryInterface(IID_PPV_ARGS(persist.GetAddressOf()));
    if (FAILED(hr) || !persist) return false;

    hr = persist->Load(lnkPath.c_str(), STGM_READ);
    if (FAILED(hr)) return false;

    wchar_t targetBuf[MAX_PATH * 2] = {};
    WIN32_FIND_DATAW wfd{};
    hr = shellLink->GetPath(targetBuf, MAX_PATH * 2, &wfd, SLGP_RAWPATH);
    if (FAILED(hr) || targetBuf[0] == L'\0') {
        hr = shellLink->GetPath(targetBuf, MAX_PATH * 2, &wfd, 0);
    }
    if (FAILED(hr) || targetBuf[0] == L'\0') return false;

    wchar_t expanded[MAX_PATH * 2] = {};
    DWORD expLen = ExpandEnvironmentStringsW(targetBuf, expanded, MAX_PATH * 2);
    outTarget = (expLen > 0 && expLen < MAX_PATH * 2) ? expanded : targetBuf;

    // 兼容 64 位系统下 System32/SysWOW64 重定向回落
    if (GetFileAttributesW(outTarget.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring lower = ToLowerWide(outTarget);
        const std::wstring pf86 = L"\\program files (x86)\\";
        size_t pos = lower.find(pf86);
        if (pos != std::wstring::npos) {
            std::wstring alt = outTarget;
            alt.replace(pos, pf86.size(), L"\\Program Files\\");
            if (GetFileAttributesW(alt.c_str()) != INVALID_FILE_ATTRIBUTES) {
                outTarget = alt;
            }
        }
    }

    wchar_t argsBuf[1024] = {};
    if (SUCCEEDED(shellLink->GetArguments(argsBuf, 1024))) {
        outArgs = argsBuf;
    }

    wchar_t dirBuf[MAX_PATH * 2] = {};
    if (SUCCEEDED(shellLink->GetWorkingDirectory(dirBuf, MAX_PATH * 2))) {
        wchar_t expDir[MAX_PATH * 2] = {};
        DWORD dlen = ExpandEnvironmentStringsW(dirBuf, expDir, MAX_PATH * 2);
        outWorkDir = (dlen > 0 && dlen < MAX_PATH * 2) ? expDir : dirBuf;
    }
    if (outWorkDir.empty()) {
        outWorkDir = std::filesystem::path(outTarget).parent_path().wstring();
    }

    return true;
}

std::vector<std::filesystem::path> GetStartMenuRoots() {
    std::vector<std::filesystem::path> roots;
    const KNOWNFOLDERID folderIds[] = {
        FOLDERID_CommonPrograms,
        FOLDERID_Programs
    };
    for (const auto& fid : folderIds) {
        wchar_t* pathPtr = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &pathPtr)) && pathPtr) {
            std::error_code ec;
            std::filesystem::path p(pathPtr);
            if (std::filesystem::exists(p, ec)) {
                roots.push_back(p);
            }
            CoTaskMemFree(pathPtr);
        }
    }
    return roots;
}

std::vector<std::filesystem::path> GetDesktopRoots() {
    std::vector<std::filesystem::path> roots;
    const KNOWNFOLDERID folderIds[] = {
        FOLDERID_Desktop,
        FOLDERID_PublicDesktop
    };
    for (const auto& fid : folderIds) {
        wchar_t* pathPtr = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &pathPtr)) && pathPtr) {
            std::error_code ec;
            std::filesystem::path p(pathPtr);
            if (std::filesystem::exists(p, ec)) {
                roots.push_back(p);
            }
            CoTaskMemFree(pathPtr);
        }
    }
    return roots;
}

std::wstring MakeEntryUniqueKey(const std::wstring& normTarget, const std::wstring& argsW) {
    if (argsW.empty()) return normTarget;
    return normTarget + L"|" + ToLowerWide(argsW);
}

bool IsIsolatedShortcutEntry(const AppEntry& app) {
    std::string targetLow = ToLowerUtf8(app.targetPath);
    if (targetLow.ends_with(".url")) return true;
    std::string argsLow = ToLowerUtf8(app.arguments);
    if (!argsLow.empty() &&
        (targetLow.find("chrome_proxy.exe") != std::string::npos ||
         targetLow.find("msedge_proxy.exe") != std::string::npos ||
         targetLow.find("\\hyp.exe") != std::string::npos ||
         argsLow.find("--pin-url=") != std::string::npos ||
         argsLow.find("--app=") != std::string::npos ||
         argsLow.find("--app-id=") != std::string::npos ||
         argsLow.find("--game=") != std::string::npos)) {
        return true;
    }
    return false;
}

std::wstring ExtractInstallDirPrefix(const std::wstring& normPath, bool isolated) {
    if (isolated || normPath.empty()) return {};
    std::wstring low = ToLowerWide(normPath);
    if (low.rfind(L"shell:appsfolder\\", 0) == 0) return {};
    std::filesystem::path p(normPath);
    std::wstring fn = ToLowerWide(p.filename().wstring());
    // 严格限定仅对已知启动器壳程序开启安装目录族回退，防止 Office16 等同目录直启应用互相误匹配
    if (fn != L"ksolaunch.exe" && fn != L"update.exe" &&
        fn != L"squirrel.exe" && fn != L"uu_launcher.exe") {
        return {};
    }
    std::wstring parent = NormalizePath(p.parent_path().wstring());
    if (parent.size() <= 3) return {}; // 跳过驱动器根目录（如 C:/）

    static const wchar_t* kSharedDirs[] = {
        L":\\windows",
        L":\\windows\\system32",
        L":\\windows\\syswow64",
        L":\\program files",
        L":\\program files (x86)"
    };
    for (const wchar_t* s : kSharedDirs) {
        std::wstring sw(s);
        if (parent.size() >= sw.size() &&
            parent.compare(parent.size() - sw.size(), sw.size(), sw) == 0) {
            return {};
        }
    }
    if (parent.size() >= 8 && parent.compare(parent.size() - 8, 8, L"\\desktop") == 0) {
        return {};
    }
    return parent;
}

bool IsIgnoredBackgroundServiceExe(const std::wstring& exeNameLower) {
    static const std::unordered_set<std::wstring> kIgnoredExes = {
        L"clash-verge-service.exe",
        L"verge-mihomo.exe",
        L"verge-mihomo-alpha.exe",
        L"wpscloudsvr.exe",
        L"atlascore_amd64.exe",
        L"qqkit.exe",
        L"crashpad_handler.exe",
        L"crashpad_handler_x64.exe",
        L"geminicrashpadhandler.exe",
        L"promecefpluginhost.exe",
        L"douyin_guard.exe",
        L"douyin_tray.exe",
        L"douyin_widget.exe",
        L"weixinext.exe",
        L"weixinupdate.exe",
        L"jianyingprotray.exe",
        L"ttdaemon.exe",
        L"vehelper.exe",
        L"uu_agent.exe",
        L"uu_ball.exe",
        L"uu_cloudsyn.exe",
        L"uu_download.exe",
        L"uu_translate.exe",
        L"uu_neths_helper.exe",
        L"todesk_service.exe",
        L"extension-host.exe",
        L"node_repl.exe"
    };
    return kIgnoredExes.count(exeNameLower) > 0;
}

bool IsNonTaskbarSystemClassName(const wchar_t* cls) {
    if (!cls || cls[0] == L'\0') return false;
    return _wcsicmp(cls, L"Progman") == 0 ||
           _wcsicmp(cls, L"WorkerW") == 0 ||
           _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0 ||
           _wcsicmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           _wcsicmp(cls, L"Shell_InputSwitchTopLevelWindow") == 0 ||
           _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
           _wcsicmp(cls, L"IME") == 0 ||
           _wcsicmp(cls, L"Default IME") == 0 ||
           _wcsicmp(cls, L"MSCTFIME UI") == 0 ||
           _wcsicmp(cls, L"SysShadow") == 0 ||
           _wcsicmp(cls, L"tooltips_class32") == 0 ||
           _wcsicmp(cls, L"Chrome_SystemMessageWindow") == 0 ||
           _wcsicmp(cls, L"Intermediate D3D Window") == 0 ||
           _wcsicmp(cls, L"DummyDWMListenerWindow") == 0 ||
           _wcsicmp(cls, L"EdgeUiInputTopWndClass") == 0 ||
           _wcsicmp(cls, L"QTrayIconMessageWindow") == 0 ||
           _wcsicmp(cls, L"OleMainThreadWndClass") == 0 ||
           _wcsicmp(cls, L"GDI+ Hook Window Class") == 0;
}

bool IsGenericExeName(const std::wstring& exeNameLower) {
    return exeNameLower == L"launcher.exe" ||
           exeNameLower == L"app.exe" ||
           exeNameLower == L"main.exe" ||
           exeNameLower == L"cmd.exe" ||
           exeNameLower == L"powershell.exe" ||
           exeNameLower == L"pwsh.exe" ||
           exeNameLower == L"python.exe" ||
           exeNameLower == L"pythonw.exe" ||
           exeNameLower == L"java.exe" ||
           exeNameLower == L"javaw.exe" ||
           exeNameLower == L"node.exe" ||
           exeNameLower == L"rundll32.exe";
}

struct EnumAllMatchCtx {
    std::wstring targetNorm;
    std::wstring targetExeName;
    std::wstring appDirPrefix;
    bool allowExeFallback = false;
    HWND fgHwnd = nullptr;
    std::vector<AppWindowInfo> exactMatches;
    std::vector<AppWindowInfo> nameMatches;
    std::vector<AppWindowInfo> dirMatches;
};

BOOL CALLBACK EnumAllAppWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumAllMatchCtx*>(lParam);
    if (!IsRealTaskbarAppWindow(hwnd, false)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;

    auto queryPath = [](DWORD targetPid, std::wstring& out) -> bool {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, targetPid);
        if (!hProc) return false;
        wchar_t exePath[MAX_PATH * 2] = {};
        DWORD size = MAX_PATH * 2;
        BOOL ok = QueryFullProcessImageNameW(hProc, 0, exePath, &size);
        CloseHandle(hProc);
        if (ok && exePath[0] != L'\0') {
            out = exePath;
            return true;
        }
        return false;
    };

    std::wstring exePath;
    if (!queryPath(pid, exePath)) return TRUE;

    std::wstring norm = NormalizePath(exePath);
    if (norm.find(L"\\applicationframehost.exe") != std::wstring::npos) {
        struct UwpChildFind {
            DWORD hostPid = 0;
            std::wstring realNorm;
        } ucf{pid, {}};
        EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
            auto* u = reinterpret_cast<UwpChildFind*>(lp);
            DWORD cpid = 0;
            GetWindowThreadProcessId(child, &cpid);
            if (cpid != 0 && cpid != u->hostPid) {
                HANDLE hP = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, cpid);
                if (hP) {
                    wchar_t buf[MAX_PATH * 2] = {};
                    DWORD sz = MAX_PATH * 2;
                    if (QueryFullProcessImageNameW(hP, 0, buf, &sz)) {
                        std::wstring cn = NormalizePath(buf);
                        if (cn.find(L"\\applicationframehost.exe") == std::wstring::npos) {
                            u->realNorm = std::move(cn);
                            CloseHandle(hP);
                            return FALSE;
                        }
                    }
                    CloseHandle(hP);
                }
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ucf));
        if (ucf.realNorm.empty()) return TRUE;
        norm = std::move(ucf.realNorm);
    }

    std::wstring exeName = ToLowerWide(std::filesystem::path(norm).filename().wstring());
    bool isExact = (norm == ctx->targetNorm);
    bool isNameMatch = (!isExact && ctx->allowExeFallback && !ctx->targetExeName.empty() && exeName == ctx->targetExeName);
    bool isDirMatch = (!isExact && !isNameMatch && !ctx->appDirPrefix.empty() &&
                       norm.rfind(ctx->appDirPrefix + L"\\", 0) == 0);
    if (!isExact && !isNameMatch && !isDirMatch) return TRUE;

    wchar_t titleBuf[256] = {};
    GetWindowTextW(hwnd, titleBuf, 256);
    std::wstring title = titleBuf[0] != L'\0' ? titleBuf : std::filesystem::path(norm).stem().wstring();

    AppWindowInfo info;
    info.hwnd = hwnd;
    info.pid = pid;
    info.title = std::move(title);
    info.isMinimized = (IsIconic(hwnd) != FALSE);
    info.isForeground = (hwnd == ctx->fgHwnd);

    if (isExact) {
        ctx->exactMatches.push_back(std::move(info));
    } else if (isNameMatch) {
        ctx->nameMatches.push_back(std::move(info));
    } else {
        ctx->dirMatches.push_back(std::move(info));
    }
    return TRUE;
}

} // namespace

bool IsIgnoredBackgroundServiceExeName(const std::wstring& exeNameLower) {
    return IsIgnoredBackgroundServiceExe(exeNameLower);
}

std::wstring ExtractAppFamilyDirPrefix(const std::wstring& normPath, bool isolated) {
    return ExtractInstallDirPrefix(normPath, isolated);
}

bool IsRealTaskbarAppWindow(HWND hwnd, bool allowOwnProcessForTest) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || (!allowOwnProcessForTest && pid == GetCurrentProcessId())) return false;

    LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) || (exStyle & WS_EX_NOACTIVATE)) return false;
    if ((exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) {
        return false;
    }
    if (exStyle & WS_EX_LAYERED) {
        BYTE bAlpha = 255;
        DWORD dwFlags = 0;
        if (GetLayeredWindowAttributes(hwnd, nullptr, &bAlpha, &dwFlags) &&
            (dwFlags & LWA_ALPHA) && bAlpha == 0) {
            return false;
        }
    }

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) > 0 && IsNonTaskbarSystemClassName(cls)) {
        return false;
    }

    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    bool hasTitle = (GetWindowTextLengthW(hwnd) > 0);
    bool iconic = (IsIconic(hwnd) != FALSE);

    if ((exStyle & WS_EX_APPWINDOW) == 0) {
        HWND owner = GetWindow(hwnd, GW_OWNER);
        if (owner != nullptr) {
            if (IsWindowVisible(owner) || !hasTitle ||
                (style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX)) == 0) {
                return false;
            }
        }
    }

    if (!iconic) {
        RECT wr{};
        if (!GetWindowRect(hwnd, &wr)) return false;
        long w = wr.right - wr.left;
        long h = wr.bottom - wr.top;
        if (w < 120 || h < 80) return false;
        if (MonitorFromRect(&wr, MONITOR_DEFAULTTONULL) == nullptr) return false;
        if (!hasTitle && (style & WS_CAPTION) == 0 && (exStyle & WS_EX_APPWINDOW) == 0) {
            return false;
        }
        if (!hasTitle && (w < 300 || h < 200)) {
            return false;
        }
    }

    return true;
}

std::string ClassifyApp(const std::string& nameUtf8, const std::string& targetPathUtf8) {
    std::string combined = ToLowerUtf8(nameUtf8 + " " + targetPathUtf8);

    static const std::vector<std::string> kDev = {
        "visual studio", "vscode", "code.exe", "cursor", "windsurf", "antigravity",
        "jetbrains", "intellij", "pycharm", "clion", "webstorm", "goland", "rider", "datagrip",
        "git", "github", "gitlab", "docker", "postman", "navicat", "dbeaver", "wireshark",
        "cmake", "python", "node", "anaconda", "sublime", "notepad++", "terminal", "powershell",
        "pwsh", "kimi", "minimax", "workbuddy", "react", "嘉立创",
        "cmd.exe", "wt.exe", "wsl", "mingw", "android studio", "xcode", "keil", "lceda", "立创"
    };
    if (ContainsAny(combined, kDev)) return "开发";

    static const std::vector<std::string> kSocial = {
        "wechat", "weixin", "微信", "qq", "tim", "wxwork", "企业微信", "dingtalk", "钉钉",
        "feishu", "lark", "飞书", "discord", "slack", "telegram", "whatsapp", "zoom",
        "teams", "tencent meeting", "腾讯会议", "kook", "yy", "skype"
    };
    if (ContainsAny(combined, kSocial)) return "社交";

    static const std::vector<std::string> kCreative = {
        "photoshop", "illustrator", "premiere", "after effects", "lightroom", "adobe",
        "figma", "blender", "obs studio", "obs64", "obs32", "jianying", "剪映", "capcut", "davinci", "krita",
        "gimp", "inkscape", "audacity", "sketch", "canva", "pixpin", "snipaste",
        "wallpaper engine", "壁纸引擎", "video2x"
    };
    if (ContainsAny(combined, kCreative)) return "创意";

    static const std::vector<std::string> kGame = {
        "steam", "epic", "ubisoft", "origin", "ea app", "battle.net", "riot",
        "mihoyo", "hoyoverse", "米哈游", "genshin", "原神", "starrail", "星穹铁道",
        "崩坏", "绝区零", "uu加速器", "虎娃云",
        "wegame", "xbox", "minecraft", "roblox", "league of legends", "英雄联盟",
        "valorant", "cs2", "dota", "wuwa", "鸣潮", "game"
    };
    if (ContainsAny(combined, kGame)) return "游戏";

    static const std::vector<std::string> kEntertainment = {
        "spotify", "netease", "cloudmusic", "网易云", "qqmusic", "qq音乐", "kugou", "酷狗",
        "vlc", "potplayer", "mpv", "bilibili", "哔哩哔哩", "iqiyi", "爱奇艺",
        "youku", "优酷", "douyin", "抖音", "netflix", "youtube", "动漫", "video", "music", "player"
    };
    if (ContainsAny(combined, kEntertainment)) return "娱乐";

    static const std::vector<std::string> kProductivity = {
        "word", "excel", "powerpoint", "onenote", "outlook", "wps", "office",
        "notion", "obsidian", "zotero", "xmind", "typora", "logseq", "evernote", "印象笔记",
        "acrobat", "foxit", "福昕", "cajviewer", "todo", "calendar", "日历", "mail", "邮件",
        "edge", "chrome", "firefox", "brave", "opera", "browser", "浏览器", "doubao", "豆包",
        "gemini", "chatgpt", "openai", "google flow", "sedance"
    };
    if (ContainsAny(combined, kProductivity)) return "效率";

    static const std::vector<std::string> kTools = {
        "7-zip", "7z", "winrar", "bandizip", "everything", "clash", "v2ray", "mihomo",
        "todesk", "rustdesk", "sunlogin", "向日葵", "teamviewer", "cpuz", "gpuz",
        "hwinfo", "rufus", "dism", "geek", "ccleaner", "idm", "motrix", "qbittorrent",
        "迅雷", "thunder", "百度网盘", "baidunetdisk", "aliyun", "夸克", "calculator",
        "计算器", "notepad", "记事本", "snipping", "截图", "画图", "mspaint", "control",
        "设置", "taskmgr", "资源管理器", "explorer", "hub", "driver", "驱动", "snap-lite"
    };
    if (ContainsAny(combined, kTools)) return "工具";

    return "其他";
}

bool IsExplorerAppEntry(const AppEntry& app) {
    std::string targetLow = ToLowerUtf8(app.targetPath);
    if (!app.arguments.empty()) return false; // 带参数的 explorer 快捷方式（如打开特定文件夹）不视为本体
    const std::string suffix = "\\explorer.exe";
    return targetLow.size() >= suffix.size() &&
           targetLow.compare(targetLow.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::vector<std::string> BuildPresetPinnedIds(const std::vector<AppEntry>& apps, size_t maxCount) {
    // 对齐 macOS 默认 Dock：最左侧常驻文件资源管理器（Finder），再接 14-18 项常用应用（终端/AI -> IDE/开发 -> 笔记/工具 -> 浏览器 -> 社交/办公）
    static const std::vector<std::vector<std::string>> kPreferredBuckets = {
        {"文件资源管理器", "\\windows\\explorer.exe"},
        {"pwsh", "powershell 7", "windows terminal"},
        {"chatgpt", "openai.codex"},
        {"gemini"},
        {"antigravity"},
        {"intellij idea", "idea64"},
        {"pycharm"},
        {"visual studio code", "vscode", "\\code.exe"},
        {"obsidian"},
        {"docker desktop", "docker"},
        {"navicat", "github desktop"},
        {"google chrome", "chrome.exe"},
        {"microsoft edge", "msedge.exe"},
        {"微信", "wechat", "weixin"},
        {"qq", "wps office", "clash verge"},
        {"wps office", "word"},
        {"clash verge"},
        {"github desktop"},
        {"qq"}
    };

    std::vector<std::string> pinned;
    std::unordered_set<std::string> picked;
    for (const auto& bucket : kPreferredBuckets) {
        if (pinned.size() >= maxCount) break;
        bool matchedBucket = false;
        // 按关键词优先级顺序匹配，并优先匹配完整名称且跳过 PWA/代理包装项（例如 Bilibili）
        for (const auto& kw : bucket) {
            for (int pass = 0; pass < 2 && !matchedBucket; ++pass) {
                for (const auto& app : apps) {
                    if (picked.count(app.id)) continue;
                    if (IsIsolatedShortcutEntry(app)) continue;
                    std::string nameLow = ToLowerUtf8(app.name);
                    std::string low = nameLow + " " + ToLowerUtf8(app.targetPath);
                    bool hit = (pass == 0) ? (nameLow == kw) : (low.find(kw) != std::string::npos);
                    if (hit) {
                        pinned.push_back(app.id);
                        picked.insert(app.id);
                        matchedBucket = true;
                        break;
                    }
                }
            }
            if (matchedBucket) break;
        }
    }
    for (const auto& app : apps) {
        if (pinned.size() >= maxCount) break;
        if (!picked.count(app.id) && !IsIsolatedShortcutEntry(app)) {
            pinned.push_back(app.id);
            picked.insert(app.id);
        }
    }
    return pinned;
}

int ScanAndMergeApps(AppConfig& config) {
    // 先索引已有应用数据（同时兼容新组合键与旧 targetPath/id），保留用户统计与手动调整
    std::unordered_map<std::wstring, AppEntry> existingByKey;
    std::unordered_map<std::string, AppEntry> existingById;
    for (const auto& e : config.apps) {
        std::wstring key = MakeEntryUniqueKey(NormalizePath(Utf8ToWide(e.targetPath)), Utf8ToWide(e.arguments));
        existingByKey[key] = e;
        existingById[e.id] = e;
    }

    std::unordered_set<std::wstring> seenKeys;
    std::vector<AppEntry> scanned;

    auto addScannedEntry = [&](const std::wstring& nameW,
                               const std::wstring& targetW,
                               const std::wstring& argsW,
                               const std::wstring& workDirW,
                               const std::wstring& lnkPathW,
                               const std::filesystem::path& fileForTime,
                               const char* forcedCategory = nullptr) {
        std::wstring normTarget = NormalizePath(targetW);
        std::wstring uniqKey = MakeEntryUniqueKey(normTarget, argsW);
        if (uniqKey.empty() || !seenKeys.insert(uniqKey).second) return;

        AppEntry entry;
        std::string newId = HashIdHex(uniqKey);
        auto oldKeyIt = existingByKey.find(uniqKey);
        if (oldKeyIt != existingByKey.end()) {
            entry = oldKeyIt->second;
        } else {
            auto oldIdIt = existingById.find(newId);
            if (oldIdIt != existingById.end()) {
                entry = oldIdIt->second;
            }
        }

        std::wstring cleanNameW = CleanDisplayName(nameW);
        entry.id = newId;
        entry.name = WideToUtf8(cleanNameW);
        entry.targetPath = WideToUtf8(targetW);
        entry.arguments = WideToUtf8(argsW);
        entry.workingDir = WideToUtf8(workDirW);
        entry.lnkPath = WideToUtf8(lnkPathW);

        if (!entry.categoryLocked || entry.category.empty()) {
            entry.category = forcedCategory ? std::string(forcedCategory) : ClassifyApp(entry.name, entry.targetPath);
        }

        if (entry.createdTime == 0 && !fileForTime.empty()) {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            if (GetFileAttributesExW(fileForTime.c_str(), GetFileExInfoStandard, &fad)) {
                entry.createdTime = FileTimeToUnixSeconds(fad.ftCreationTime);
            }
        }
        if (entry.createdTime == 0) {
            entry.createdTime = NowUnixSeconds();
        }

        entry.iconCachePath = WideToUtf8((GetIconCacheDir() / (Utf8ToWide(entry.id) + L".png")).wstring());
        scanned.push_back(std::move(entry));
    };

    auto processFileEntry = [&](const std::filesystem::path& p) {
        std::wstring ext = ToLowerWide(p.extension().wstring());
        std::wstring nameW = p.stem().wstring();
        if (ext == L".lnk") {
            std::wstring targetW, argsW, workDirW;
            if (!ResolveShortcut(p, targetW, argsW, workDirW)) return;
            if (IsIgnoredShortcut(nameW, targetW, argsW)) return;
            addScannedEntry(nameW, targetW, argsW, workDirW, p.wstring(), p);
        } else if (ext == L".url") {
            std::string nameLow = ToLowerUtf8(WideToUtf8(nameW));
            static const std::vector<std::string> kIgnoreUrlWords = {
                "uninstall", "卸载", "help", "readme", "website", "官网", "帮助", "说明"
            };
            if (ContainsAny(nameLow, kIgnoreUrlWords)) return;
            addScannedEntry(nameW, p.wstring(), L"", p.parent_path().wstring(), p.wstring(), p);
        } else if (ext == L".exe") {
            std::string nameLow = ToLowerUtf8(WideToUtf8(nameW));
            if (nameLow.find("unins") != std::string::npos || nameLow.find("卸载") != std::string::npos) return;
            addScannedEntry(nameW, p.wstring(), L"", p.parent_path().wstring(), L"", p);
        }
    };

    if (config.desktopOnlyApps) {
        // 仅扫描用户桌面与公共桌面顶层应用快捷方式，不扫描桌面杂项文档和子目录
        for (const auto& root : GetDesktopRoots()) {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(
                     root, std::filesystem::directory_options::skip_permission_denied, ec);
                 it != std::filesystem::directory_iterator();
                 it.increment(ec)) {
                if (ec) continue;
                if (!it->is_regular_file(ec)) continue;
                processFileEntry(it->path());
            }
        }
    } else {
        for (const auto& root : GetStartMenuRoots()) {
            std::error_code ec;
            for (std::filesystem::recursive_directory_iterator it(
                     root, std::filesystem::directory_options::skip_permission_denied, ec);
                 it != std::filesystem::recursive_directory_iterator();
                 it.increment(ec)) {
                if (ec) continue;
                if (!it->is_regular_file(ec)) continue;
                if (ToLowerWide(it->path().extension().wstring()) != L".lnk") continue;
                processFileEntry(it->path());
            }
        }

        // 全量模式下补充内置资源管理器与记事本
        auto addBuiltinIfMissing = [&](const wchar_t* nameW, const wchar_t* exePathW, const char* category) {
            if (GetFileAttributesW(exePathW) == INVALID_FILE_ATTRIBUTES) return;
            addScannedEntry(nameW, exePathW, L"",
                            std::filesystem::path(exePathW).parent_path().wstring(),
                            L"", std::filesystem::path(), category);
        };
        wchar_t winDir[MAX_PATH] = {};
        if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
            addBuiltinIfMissing(L"记事本", (std::filesystem::path(winDir) / L"System32" / L"notepad.exe").c_str(), "工具");
        }
    }

    // 文件资源管理器类似 macOS Finder，无论是否「仅桌面应用」模式都始终纳入，便于常驻 Dock
    {
        wchar_t winDir[MAX_PATH] = {};
        if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
            std::filesystem::path explorerPath = std::filesystem::path(winDir) / L"explorer.exe";
            if (GetFileAttributesW(explorerPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                addScannedEntry(L"文件资源管理器", explorerPath.wstring(), L"",
                                explorerPath.parent_path().wstring(), L"", std::filesystem::path(), "工具");
            }
        }
    }

    // 探测本机 Store 版 ChatGPT (OpenAI.Codex_2p2nqsd0c76g0!App)，若已安装则自动纳入
    {
        const wchar_t* kChatGptAppUri = L"shell:AppsFolder\\OpenAI.Codex_2p2nqsd0c76g0!App";
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(kChatGptAppUri, nullptr, IID_PPV_ARGS(item.GetAddressOf()))) && item) {
            addScannedEntry(L"ChatGPT", kChatGptAppUri, L"", L"", L"", std::filesystem::path(), "效率");
        }
    }

    // 保留已被用户固定、且可执行文件仍在磁盘上的运行时自定义条目（如未建桌面快捷方式的第三方应用）
    std::unordered_set<std::string> oldPinnedSet(config.pinnedIds.begin(), config.pinnedIds.end());
    for (const auto& oldApp : config.apps) {
        if (oldPinnedSet.count(oldApp.id) == 0) continue;
        std::wstring uniqKey = MakeEntryUniqueKey(
            NormalizePath(Utf8ToWide(oldApp.targetPath)),
            Utf8ToWide(oldApp.arguments));
        if (uniqKey.empty() || seenKeys.count(uniqKey) > 0) continue;
        std::string targetLow = ToLowerUtf8(oldApp.targetPath);
        bool stillExists = (targetLow.rfind("shell:appsfolder\\", 0) == 0) ||
                           (GetFileAttributesW(Utf8ToWide(oldApp.targetPath).c_str()) != INVALID_FILE_ATTRIBUTES);
        if (stillExists) {
            seenKeys.insert(uniqKey);
            scanned.push_back(oldApp);
        }
    }

    std::sort(scanned.begin(), scanned.end(), [](const AppEntry& a, const AppEntry& b) {
        return ToLowerUtf8(a.name) < ToLowerUtf8(b.name);
    });

    config.apps = std::move(scanned);

    // 清洗 pinnedIds，移除不在当前列表中的条目
    std::unordered_set<std::string> validIds;
    for (const auto& a : config.apps) validIds.insert(a.id);

    std::vector<std::string> cleanedPinned;
    for (const auto& pid : config.pinnedIds) {
        if (validIds.count(pid)) cleanedPinned.push_back(pid);
    }
    config.pinnedIds = std::move(cleanedPinned);

    // 首次初始化（或切换来源导致固定区全空）时按优先开发/常用桶自动填充左侧固定区（14 项）
    if (!config.initialized || config.pinnedIds.empty()) {
        config.pinnedIds = BuildPresetPinnedIds(config.apps, 14);
        config.initialized = true;
    }

    // 一次性迁移：老用户默认在 Dock 最左侧常驻「文件资源管理器」；之后用户移除则尊重其选择
    if (!config.explorerPinSeeded) {
        for (const auto& a : config.apps) {
            if (IsExplorerAppEntry(a)) {
                if (std::find(config.pinnedIds.begin(), config.pinnedIds.end(), a.id) == config.pinnedIds.end()) {
                    config.pinnedIds.insert(config.pinnedIds.begin(), a.id);
                }
                break;
            }
        }
        config.explorerPinSeeded = true;
    }

    return static_cast<int>(config.apps.size());
}

bool SupportsMultipleInstances(const AppEntry& app) {
    if (IsIsolatedShortcutEntry(app)) return false;
    std::string targetLow = ToLowerUtf8(app.targetPath);
    if (targetLow.rfind("shell:appsfolder\\", 0) == 0) {
        return false;
    }

    std::wstring exeW = std::filesystem::path(Utf8ToWide(app.targetPath)).filename().wstring();
    std::string exeLow = ToLowerUtf8(WideToUtf8(exeW));

    static const std::unordered_set<std::string> kMultiInstanceExes = {
        // 浏览器
        "chrome.exe", "msedge.exe", "firefox.exe", "brave.exe", "opera.exe", "vivaldi.exe", "arc.exe",
        // 终端与脚本
        "pwsh.exe", "powershell.exe", "powershell_ise.exe", "cmd.exe", "wt.exe", "windowsterminal.exe",
        "git-bash.exe", "git-cmd.exe", "mintty.exe", "alacritty.exe", "wezterm-gui.exe", "tabby.exe",
        // 编辑器与 IDE
        "code.exe", "idea64.exe", "pycharm64.exe", "clion64.exe", "goland64.exe", "webstorm64.exe",
        "rider64.exe", "datagrip64.exe", "devenv.exe", "notepad.exe", "notepad++.exe", "sublime_text.exe",
        "cursor.exe", "antigravity.exe", "kimi code.exe", "minimax code.exe", "obsidian.exe", "lceda-pro.exe",
        // 文件管理与办公
        "explorer.exe", "winword.exe", "excel.exe", "powerpnt.exe", "wps.exe", "ksolaunch.exe",
        "et.exe", "wpp.exe", "onenote.exe"
    };
    return kMultiInstanceExes.count(exeLow) > 0;
}

bool IsAppProcessRunning(const AppEntry& app, bool* outAnyElevated, bool allowOwnProcessForTest) {
    if (outAnyElevated) *outAnyElevated = false;
    if (IsIsolatedShortcutEntry(app)) return false;
    if (IsExplorerAppEntry(app)) return false; // explorer.exe 同时承载系统外壳，进程存在不代表有文件窗口

    std::string targetLow = ToLowerUtf8(app.targetPath);
    if (targetLow.empty() || targetLow.ends_with(".url")) return false;

    bool isCodexStore = (targetLow.rfind("shell:appsfolder\\", 0) == 0 &&
                         targetLow.find("openai.codex") != std::string::npos);
    if (targetLow.rfind("shell:appsfolder\\", 0) == 0 && !isCodexStore) {
        return false;
    }

    std::wstring targetNorm = isCodexStore ? L"" : NormalizePath(Utf8ToWide(app.targetPath));
    std::wstring targetExe = isCodexStore
        ? L"chatgpt.exe"
        : ToLowerWide(std::filesystem::path(targetNorm).filename().wstring());
    std::wstring appDirPrefix = isCodexStore
        ? L""
        : ExtractInstallDirPrefix(targetNorm, IsIsolatedShortcutEntry(app));
    bool allowExeMatch = isCodexStore || (!targetExe.empty() && !IsGenericExeName(targetExe));

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    DWORD selfPid = GetCurrentProcessId();
    DWORD mySession = 0;
    bool hasMySession = (ProcessIdToSessionId(selfPid, &mySession) != FALSE);
    bool foundNonElevated = false;
    bool foundElevated = false;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0 || (!allowOwnProcessForTest && pe.th32ProcessID == selfPid)) continue;
            if (hasMySession) {
                DWORD procSession = 0;
                if (ProcessIdToSessionId(pe.th32ProcessID, &procSession) && procSession != mySession) {
                    continue; // 严格跳过 Session 0 系统服务进程及其他登录会话
                }
            }
            std::wstring fnLow = ToLowerWide(pe.szExeFile);
            if (IsIgnoredBackgroundServiceExe(fnLow)) continue;

            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hProc) {
                if (GetLastError() == ERROR_ACCESS_DENIED && allowExeMatch && fnLow == targetExe) {
                    foundElevated = true;
                }
                continue;
            }

            std::wstring fullNorm;
            wchar_t pathBuf[MAX_PATH * 2] = {};
            DWORD pathSz = MAX_PATH * 2;
            if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &pathSz) && pathBuf[0] != L'\0') {
                fullNorm = NormalizePath(pathBuf);
            }

            bool match = false;
            std::wstring actualFn = fullNorm.empty() ? fnLow : ToLowerWide(std::filesystem::path(fullNorm).filename().wstring());
            if (!IsIgnoredBackgroundServiceExe(actualFn)) {
                if (isCodexStore) {
                    if (actualFn == L"chatgpt.exe" ||
                        (actualFn == L"codex.exe" && fullNorm.find(L"\\windowsapps\\openai.codex_") != std::wstring::npos)) {
                        match = true;
                    }
                } else {
                    if (!targetNorm.empty() && !fullNorm.empty() && fullNorm == targetNorm) {
                        match = true;
                    } else if (allowExeMatch && actualFn == targetExe) {
                        match = true;
                    } else if (!appDirPrefix.empty() && !fullNorm.empty() &&
                               fullNorm.rfind(appDirPrefix + L"\\", 0) == 0) {
                        match = true;
                    }
                }
            }

            if (match) {
                bool isElev = false;
                HANDLE hTok = nullptr;
                if (OpenProcessToken(hProc, TOKEN_QUERY, &hTok)) {
                    TOKEN_ELEVATION te{};
                    DWORD retLen = 0;
                    if (GetTokenInformation(hTok, TokenElevation, &te, sizeof(te), &retLen) &&
                        te.TokenIsElevated != 0) {
                        isElev = true;
                    }
                    CloseHandle(hTok);
                } else if (GetLastError() == ERROR_ACCESS_DENIED) {
                    isElev = true;
                }
                if (isElev) {
                    foundElevated = true;
                } else {
                    foundNonElevated = true;
                }
            }
            CloseHandle(hProc);
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    bool found = (foundNonElevated || foundElevated);
    if (outAnyElevated) *outAnyElevated = (foundElevated && !foundNonElevated);
    return found;
}

std::vector<AppWindowInfo> FindAppWindows(const std::string& targetPathUtf8) {
    std::wstring targetW = Utf8ToWide(targetPathUtf8);
    if (targetW.empty()) return {};

    std::wstring norm = NormalizePath(targetW);
    std::wstring exeName = ToLowerWide(std::filesystem::path(norm).filename().wstring());

    EnumAllMatchCtx ctx;
    ctx.targetNorm = norm;
    ctx.targetExeName = exeName;
    ctx.appDirPrefix = ExtractInstallDirPrefix(norm, false);
    ctx.allowExeFallback = !IsGenericExeName(exeName);
    ctx.fgHwnd = GetForegroundWindow();

    EnumWindows(EnumAllAppWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.exactMatches.empty()) {
        return std::move(ctx.exactMatches);
    }
    if (!ctx.nameMatches.empty()) {
        return std::move(ctx.nameMatches);
    }
    return std::move(ctx.dirMatches);
}

std::vector<AppWindowInfo> FindConsoleHostWindows(const std::wstring& shellExeLower, HWND fgHwnd) {
    struct ProcMeta {
        DWORD parentPid = 0;
        std::wstring exeLower;
    };
    std::unordered_map<DWORD, ProcMeta> procMap;
    bool hasRunningShell = false;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::wstring fn = ToLowerWide(pe.szExeFile);
                if (fn == shellExeLower) hasRunningShell = true;
                procMap[pe.th32ProcessID] = {pe.th32ParentProcessID, std::move(fn)};
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    struct ConsoleEnumCtx {
        std::wstring shellExeLower;
        bool isPwshFamily = false;
        bool hasRunningShell = false;
        HWND fgHwnd = nullptr;
        const std::unordered_map<DWORD, ProcMeta>* procMap = nullptr;
        std::vector<AppWindowInfo> out;
    } ctx{
        shellExeLower,
        (shellExeLower == L"pwsh.exe" || shellExeLower == L"powershell.exe"),
        hasRunningShell,
        fgHwnd,
        &procMap,
        {}
    };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<ConsoleEnumCtx*>(lp);
        if (!IsRealTaskbarAppWindow(hwnd, false)) return TRUE;
        bool iconic = (IsIconic(hwnd) != FALSE);

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;

        auto pit = c->procMap->find(pid);
        if (pit == c->procMap->end()) return TRUE;
        const std::wstring& winExe = pit->second.exeLower;

        wchar_t cls[128] = {};
        GetClassNameW(hwnd, cls, 128);
        wchar_t titleBuf[256] = {};
        GetWindowTextW(hwnd, titleBuf, 256);

        bool matched = false;
        if (_wcsicmp(cls, L"ConsoleWindowClass") == 0) {
            if (winExe == c->shellExeLower) {
                matched = true;
            } else if (winExe == L"conhost.exe" || winExe == L"openconsole.exe") {
                auto parentIt = c->procMap->find(pit->second.parentPid);
                if (parentIt != c->procMap->end() && parentIt->second.exeLower == c->shellExeLower) {
                    matched = true;
                }
            }
        } else if (c->isPwshFamily &&
                   (_wcsicmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") == 0 || winExe == L"windowsterminal.exe")) {
            std::string tLow = ToLowerUtf8(WideToUtf8(titleBuf));
            bool looksLikeCmd = (tLow.find("command prompt") != std::string::npos ||
                                 tLow.find("命令提示符") != std::string::npos ||
                                 tLow.find("cmd.exe") != std::string::npos);
            bool looksLikePwsh = (tLow.find("powershell") != std::string::npos ||
                                  tLow.find("pwsh") != std::string::npos);
            if (!looksLikeCmd && (c->hasRunningShell || looksLikePwsh)) {
                matched = true;
            }
        }

        if (!matched) return TRUE;

        AppWindowInfo info;
        info.hwnd = hwnd;
        info.pid = pid;
        info.title = (titleBuf[0] != L'\0') ? titleBuf : std::filesystem::path(c->shellExeLower).stem().wstring();
        info.isMinimized = iconic;
        info.isForeground = (hwnd == c->fgHwnd);
        c->out.push_back(std::move(info));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.out;
}

std::vector<AppWindowInfo> FindAppWindowsForEntry(const AppEntry& app) {
    std::string targetLow = ToLowerUtf8(app.targetPath);
    std::string argsLow = ToLowerUtf8(app.arguments);

    // 浏览器 PWA 快捷方式（如 Bilibili / GitHub / Gemini Notebook / Google Flow）按对应浏览器窗口标题匹配
    bool isBrowserPwa = (targetLow.find("chrome_proxy.exe") != std::string::npos ||
                         targetLow.find("msedge_proxy.exe") != std::string::npos ||
                         ((targetLow.find("chrome.exe") != std::string::npos ||
                           targetLow.find("msedge.exe") != std::string::npos) &&
                          (argsLow.find("--pin-url=") != std::string::npos ||
                           argsLow.find("--app=") != std::string::npos ||
                           argsLow.find("--app-id=") != std::string::npos)));
    if (isBrowserPwa) {
        std::string nameLow = ToLowerUtf8(app.name);
        if (nameLow.empty()) return {};
        struct PwaCtx {
            bool matchChrome = false;
            bool matchEdge = false;
            std::string nameLow;
            bool isBilibili = false;
            HWND fgHwnd = nullptr;
            std::vector<AppWindowInfo> out;
        } pctx{
            targetLow.find("chrome") != std::string::npos,
            targetLow.find("msedge") != std::string::npos,
            nameLow,
            nameLow.find("bilibili") != std::string::npos,
            GetForegroundWindow(),
            {}
        };
        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<PwaCtx*>(lp);
            if (!IsRealTaskbarAppWindow(hwnd, false)) return TRUE;
            bool iconic = (IsIconic(hwnd) != FALSE);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!hProc) return TRUE;
            wchar_t pathBuf[MAX_PATH * 2] = {};
            DWORD sz = MAX_PATH * 2;
            BOOL ok = QueryFullProcessImageNameW(hProc, 0, pathBuf, &sz);
            CloseHandle(hProc);
            if (!ok || pathBuf[0] == L'\0') return TRUE;
            std::wstring fnLow = ToLowerWide(std::filesystem::path(pathBuf).filename().wstring());
            bool browserHit = (c->matchChrome && (fnLow == L"chrome.exe" || fnLow == L"chrome_proxy.exe")) ||
                              (c->matchEdge && (fnLow == L"msedge.exe" || fnLow == L"msedge_proxy.exe"));
            if (!browserHit) return TRUE;

            wchar_t titleBuf[256] = {};
            GetWindowTextW(hwnd, titleBuf, 256);
            if (titleBuf[0] == L'\0') return TRUE;
            std::string tLow = ToLowerUtf8(WideToUtf8(titleBuf));
            bool titleHit = (tLow.find(c->nameLow) != std::string::npos) ||
                            (c->isBilibili && tLow.find("哔哩哔哩") != std::string::npos);
            if (!titleHit) return TRUE;

            AppWindowInfo info;
            info.hwnd = hwnd;
            info.pid = pid;
            info.title = titleBuf;
            info.isMinimized = iconic;
            info.isForeground = (hwnd == c->fgHwnd);
            c->out.push_back(std::move(info));
            return TRUE;
        }, reinterpret_cast<LPARAM>(&pctx));
        return pctx.out;
    }

    if (IsIsolatedShortcutEntry(app)) {
        return {};
    }

    if (targetLow.rfind("shell:appsfolder\\", 0) == 0) {
        // 对 Store 版 ChatGPT，尝试按 ChatGPT 进程或窗口标题匹配已存在窗口
        if (targetLow.find("openai.codex") != std::string::npos) {
            auto wins = FindAppWindows("ChatGPT.exe");
            if (!wins.empty()) return wins;
            struct CodexCtx {
                HWND fgHwnd = nullptr;
                std::vector<AppWindowInfo> out;
            } cctx{GetForegroundWindow(), {}};
            EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<CodexCtx*>(lp);
                if (!IsRealTaskbarAppWindow(hwnd, false)) return TRUE;
                wchar_t title[256] = {};
                GetWindowTextW(hwnd, title, 256);
                std::string tLow = ToLowerUtf8(WideToUtf8(title));
                if (tLow.find("chatgpt") != std::string::npos) {
                    DWORD pid = 0;
                    GetWindowThreadProcessId(hwnd, &pid);
                    AppWindowInfo info;
                    info.hwnd = hwnd;
                    info.pid = pid;
                    info.title = title;
                    info.isMinimized = (IsIconic(hwnd) != FALSE);
                    info.isForeground = (hwnd == c->fgHwnd);
                    c->out.push_back(std::move(info));
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&cctx));
            return cctx.out;
        }
        return {};
    }

    // 终端/控制台应用（pwsh / powershell / cmd）：穿透匹配 conhost / OpenConsole / WindowsTerminal 宿主窗口
    std::wstring exeNameLower = ToLowerWide(std::filesystem::path(Utf8ToWide(app.targetPath)).filename().wstring());
    if (exeNameLower == L"pwsh.exe" || exeNameLower == L"powershell.exe" || exeNameLower == L"cmd.exe") {
        return FindConsoleHostWindows(exeNameLower, GetForegroundWindow());
    }

    return FindAppWindows(app.targetPath);
}

std::vector<AppWindowInfo> FindHiddenAppWindowsForEntry(const AppEntry& app, bool allowOwnProcessForTest) {
    if (IsIsolatedShortcutEntry(app)) return {};
    std::string low = ToLowerUtf8(app.targetPath);
    if (low.empty() || low.ends_with(".url")) return {};

    bool isCodexStore = (low.rfind("shell:appsfolder\\", 0) == 0 &&
                         low.find("openai.codex") != std::string::npos);
    if (low.rfind("shell:appsfolder\\", 0) == 0 && !isCodexStore) {
        return {};
    }

    std::wstring targetNorm = isCodexStore ? L"" : NormalizePath(Utf8ToWide(app.targetPath));
    std::wstring targetExe = isCodexStore
        ? L"chatgpt.exe"
        : ToLowerWide(std::filesystem::path(targetNorm).filename().wstring());
    std::wstring appDirPrefix = isCodexStore ? L"" : ExtractInstallDirPrefix(targetNorm, false);
    bool allowExeFallback = isCodexStore || (!targetExe.empty() && !IsGenericExeName(targetExe));

    struct HiddenCandidate {
        AppWindowInfo info;
        int score = 0;
        long long area = 0;
    };
    struct HiddenCtx {
        std::wstring targetNorm;
        std::wstring targetExe;
        std::wstring appDirPrefix;
        std::string appNameLower;
        bool allowExeFallback = false;
        DWORD selfPid = 0;
        std::vector<HiddenCandidate> candidates;
    } hctx{
        std::move(targetNorm),
        std::move(targetExe),
        std::move(appDirPrefix),
        ToLowerUtf8(app.name),
        allowExeFallback,
        allowOwnProcessForTest ? 0u : GetCurrentProcessId(),
        {}
    };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* ctx = reinterpret_cast<HiddenCtx*>(lp);
        if (IsWindowVisible(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || (ctx->selfPid != 0 && pid == ctx->selfPid)) return TRUE;

        wchar_t cls[128] = {};
        if (GetClassNameW(hwnd, cls, 128) > 0) {
            std::string clsLow = ToLowerUtf8(WideToUtf8(cls));
            if (clsLow == "ime" || clsLow == "default ime" || clsLow == "msctfime ui" ||
                clsLow == "gdi+ hook window class" || clsLow == "olemainthreadwndclass" ||
                clsLow == "cicmarshalwndclass" || clsLow == "chrome_systemmessagewindow" ||
                clsLow == "taskhostwindow" || clsLow == "traynotifywnd" ||
                clsLow == "workerw" || clsLow == "tooltips_class32" ||
                clsLow.find("trayicon") != std::string::npos ||
                clsLow.find("notifyicon") != std::string::npos) {
                return TRUE;
            }
        }

        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) return TRUE;
        wchar_t exePath[MAX_PATH * 2] = {};
        DWORD sz = MAX_PATH * 2;
        BOOL ok = QueryFullProcessImageNameW(hProc, 0, exePath, &sz);
        CloseHandle(hProc);
        if (!ok || exePath[0] == L'\0') return TRUE;

        std::wstring norm = NormalizePath(exePath);
        if (norm.find(L"\\applicationframehost.exe") != std::wstring::npos) {
            struct UwpFind {
                DWORD hostPid = 0;
                std::wstring realNorm;
            } u{pid, {}};
            EnumChildWindows(hwnd, [](HWND child, LPARAM clp) -> BOOL {
                auto* uf = reinterpret_cast<UwpFind*>(clp);
                DWORD cpid = 0;
                GetWindowThreadProcessId(child, &cpid);
                if (cpid != 0 && cpid != uf->hostPid) {
                    HANDLE hc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, cpid);
                    if (hc) {
                        wchar_t buf[MAX_PATH * 2] = {};
                        DWORD csz = MAX_PATH * 2;
                        if (QueryFullProcessImageNameW(hc, 0, buf, &csz)) {
                            std::wstring cn = NormalizePath(buf);
                            if (cn.find(L"\\applicationframehost.exe") == std::wstring::npos) {
                                uf->realNorm = std::move(cn);
                                CloseHandle(hc);
                                return FALSE;
                            }
                        }
                        CloseHandle(hc);
                    }
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&u));
            if (u.realNorm.empty()) return TRUE;
            norm = std::move(u.realNorm);
        }

        std::wstring fn = ToLowerWide(std::filesystem::path(norm).filename().wstring());
        if (IsIgnoredBackgroundServiceExe(fn)) return TRUE;

        bool match = false;
        if (!ctx->targetNorm.empty() && norm == ctx->targetNorm) {
            match = true;
        } else if (ctx->allowExeFallback && !ctx->targetExe.empty() && fn == ctx->targetExe) {
            match = true;
        } else if (!ctx->appDirPrefix.empty() && norm.rfind(ctx->appDirPrefix + L"\\", 0) == 0) {
            match = true;
        }
        if (!match) return TRUE;

        LONG style = GetWindowLongW(hwnd, GWL_STYLE);
        int score = 0;
        if (style & (WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU)) {
            score += 100;
        }

        wchar_t titleBuf[256] = {};
        GetWindowTextW(hwnd, titleBuf, 256);
        if (titleBuf[0] != L'\0') {
            score += 60;
            std::string titleLow = ToLowerUtf8(WideToUtf8(titleBuf));
            if ((!ctx->appNameLower.empty() && titleLow.find(ctx->appNameLower) != std::string::npos) ||
                titleLow.find("clash") != std::string::npos ||
                titleLow.find("chatgpt") != std::string::npos ||
                titleLow.find("weixin") != std::string::npos ||
                titleLow.find("微信") != std::string::npos) {
                score += 40;
            }
        }

        RECT wr{};
        long long area = 0;
        if (GetWindowRect(hwnd, &wr)) {
            long long w = std::max<long long>(0, wr.right - wr.left);
            long long h = std::max<long long>(0, wr.bottom - wr.top);
            area = w * h;
            if (w >= 240 && h >= 160) {
                score += 40;
            }
        }
        if (GetWindow(hwnd, GW_OWNER) == nullptr) {
            score += 30;
        }

        if (score < 80) return TRUE;

        HiddenCandidate cand;
        cand.info.hwnd = hwnd;
        cand.info.pid = pid;
        cand.info.title = titleBuf[0] != L'\0' ? titleBuf : std::filesystem::path(norm).stem().wstring();
        cand.info.isMinimized = (IsIconic(hwnd) != FALSE);
        cand.info.isForeground = false;
        cand.score = score;
        cand.area = area;
        ctx->candidates.push_back(std::move(cand));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&hctx));

    std::sort(hctx.candidates.begin(), hctx.candidates.end(), [](const HiddenCandidate& a, const HiddenCandidate& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.area > b.area;
    });

    std::vector<AppWindowInfo> out;
    out.reserve(hctx.candidates.size());
    for (auto& c : hctx.candidates) {
        out.push_back(std::move(c.info));
    }
    return out;
}

bool ActivateSpecificWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    DWORD targetPid = 0;
    DWORD targetTid = GetWindowThreadProcessId(hwnd, &targetPid);
    if (targetPid != 0) {
        AllowSetForegroundWindow(targetPid);
    }

    HWND fg = GetForegroundWindow();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD curTid = GetCurrentThreadId();
    bool attFg = (fgTid != 0 && fgTid != curTid) ? (AttachThreadInput(curTid, fgTid, TRUE) != FALSE) : false;
    bool attTgt = (targetTid != 0 && targetTid != curTid && targetTid != fgTid)
        ? (AttachThreadInput(curTid, targetTid, TRUE) != FALSE)
        : false;

    if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    } else if (!IsWindowVisible(hwnd)) {
        ShowWindow(hwnd, SW_SHOW);
    }

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() != hwnd) {
        SwitchToThisWindow(hwnd, TRUE);
    }
    if (GetForegroundWindow() != hwnd) {
        bool wasTopmost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (!wasTopmost) {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        }
        SetForegroundWindow(hwnd);
    }

    if (attTgt) AttachThreadInput(curTid, targetTid, FALSE);
    if (attFg) AttachThreadInput(curTid, fgTid, FALSE);

    return IsWindowVisible(hwnd) != FALSE;
}

bool LaunchNewAppInstance(AppEntry& app, bool forceNewWindow) {
    std::wstring targetW = Utf8ToWide(app.targetPath);
    if (targetW.empty()) return false;

    std::string targetLow = ToLowerUtf8(app.targetPath);
    if (targetLow.rfind("shell:appsfolder\\", 0) == 0) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.lpVerb = L"open";
        sei.lpFile = L"explorer.exe";
        sei.lpParameters = targetW.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) return false;
        app.launchCount += 1;
        app.lastLaunchTime = NowUnixSeconds();
        return true;
    }

    // 显式「新建窗口」时对浏览器/编辑器附加 --new-window，确保真实弹出独立新窗而非静默切换旧窗
    if (forceNewWindow && !IsIsolatedShortcutEntry(app)) {
        std::wstring exeLow = ToLowerWide(std::filesystem::path(targetW).filename().wstring());
        bool useNewWinFlag =
            (exeLow == L"chrome.exe" || exeLow == L"msedge.exe" ||
             exeLow == L"firefox.exe" || exeLow == L"brave.exe" ||
             exeLow == L"code.exe" || exeLow == L"cursor.exe" || exeLow == L"antigravity.exe");
        if (useNewWinFlag) {
            std::wstring dirW = Utf8ToWide(app.workingDir);
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.lpVerb = L"open";
            sei.lpFile = targetW.c_str();
            sei.lpParameters = L"--new-window";
            sei.lpDirectory = dirW.empty() ? nullptr : dirW.c_str();
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei)) {
                app.launchCount += 1;
                app.lastLaunchTime = NowUnixSeconds();
                return true;
            }
        }
    }

    // 优先直接执行桌面原始 .lnk / .url（完整保留参数、工作目录、单实例 IPC 与权限属性）
    if (!app.lnkPath.empty()) {
        std::wstring lnkW = Utf8ToWide(app.lnkPath);
        if (!lnkW.empty() && GetFileAttributesW(lnkW.c_str()) != INVALID_FILE_ATTRIBUTES) {
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.lpVerb = L"open";
            sei.lpFile = lnkW.c_str();
            sei.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei)) {
                app.launchCount += 1;
                app.lastLaunchTime = NowUnixSeconds();
                return true;
            }
        }
    }

    std::wstring argsW = Utf8ToWide(app.arguments);
    std::wstring dirW = Utf8ToWide(app.workingDir);

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"open";
    sei.lpFile = targetW.c_str();
    sei.lpParameters = argsW.empty() ? nullptr : argsW.c_str();
    sei.lpDirectory = dirW.empty() ? nullptr : dirW.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        return false;
    }

    app.launchCount += 1;
    app.lastLaunchTime = NowUnixSeconds();
    return true;
}

bool LaunchApp(AppEntry& app) {
    AppActivateResult res = ActivateOrToggleAppEx(app, false);
    return res == AppActivateResult::Activated ||
           res == AppActivateResult::Minimized ||
           res == AppActivateResult::LaunchedNew;
}

AppActivateResult ActivateOrToggleAppEx(AppEntry& app, bool allowMinimizeIfActive) {
    // 第一层：查找当前可见的真实任务栏应用窗口
    auto windows = FindAppWindowsForEntry(app);
    if (!windows.empty()) {
        HWND fg = GetForegroundWindow();
        HWND targetHwnd = nullptr;
        for (const auto& w : windows) {
            bool isTargetFg = (fg == w.hwnd) || (fg && GetAncestor(fg, GA_ROOTOWNER) == w.hwnd);
            if (isTargetFg) {
                if (allowMinimizeIfActive && !IsIconic(w.hwnd)) {
                    ShowWindow(w.hwnd, SW_MINIMIZE);
                    return AppActivateResult::Minimized;
                }
                targetHwnd = w.hwnd;
                break;
            }
        }
        if (!targetHwnd) {
            for (const auto& w : windows) {
                if (!w.isMinimized) {
                    targetHwnd = w.hwnd;
                    break;
                }
            }
            if (!targetHwnd) targetHwnd = windows[0].hwnd;
        }
        if (ActivateSpecificWindow(targetHwnd)) {
            app.launchCount += 1;
            app.lastLaunchTime = NowUnixSeconds();
            return AppActivateResult::Activated;
        }
    }

    // 第二层：后台托盘 / 单实例应用原生态唤醒
    // 对普通权限运行中的单实例应用（如 QQ / 微信 / Clash Verge / Steam / Electron / Qt），直接触发原快捷方式
    // 让应用官方单实例 IPC 完整唤醒重绘主窗口，避免强行外部 SW_SHOW 显示未就绪空白辅助窗
    bool allElevatedInSession = false;
    if (!SupportsMultipleInstances(app) && IsAppProcessRunning(app, &allElevatedInSession)) {
        if (allElevatedInSession) {
            auto hiddenWindows = FindHiddenAppWindowsForEntry(app);
            for (const auto& hw : hiddenWindows) {
                if (ActivateSpecificWindow(hw.hwnd)) {
                    app.launchCount += 1;
                    app.lastLaunchTime = NowUnixSeconds();
                    return AppActivateResult::Activated;
                }
            }
            return AppActivateResult::ElevatedTrayBlocked;
        }
        if (LaunchNewAppInstance(app, false)) {
            return AppActivateResult::Activated;
        }
        auto hiddenWindows = FindHiddenAppWindowsForEntry(app);
        for (const auto& hw : hiddenWindows) {
            if (ActivateSpecificWindow(hw.hwnd)) {
                app.launchCount += 1;
                app.lastLaunchTime = NowUnixSeconds();
                return AppActivateResult::Activated;
            }
        }
        return AppActivateResult::Failed;
    }

    // 第三层：应用尚未运行，或本身支持多实例（点击空白未开窗的多实例应用启动新实例）
    return LaunchNewAppInstance(app, false) ? AppActivateResult::LaunchedNew : AppActivateResult::Failed;
}

bool ActivateOrToggleApp(AppEntry& app, bool allowMinimizeIfActive) {
    AppActivateResult res = ActivateOrToggleAppEx(app, allowMinimizeIfActive);
    return res == AppActivateResult::Activated ||
           res == AppActivateResult::Minimized ||
           res == AppActivateResult::LaunchedNew;
}

bool MinimizeOrRestoreAppEntry(const AppEntry& app) {
    auto windows = FindAppWindowsForEntry(app);
    if (!windows.empty()) {
        HWND hwnd = windows[0].hwnd;
        if (IsIconic(hwnd)) {
            ActivateSpecificWindow(hwnd);
        } else {
            ShowWindow(hwnd, SW_MINIMIZE);
        }
        return true;
    }
    if (IsExplorerAppEntry(app)) return false; // 不唤醒外壳内部隐藏窗口
    auto hidden = FindHiddenAppWindowsForEntry(app);
    for (const auto& hw : hidden) {
        if (ActivateSpecificWindow(hw.hwnd)) {
            return true;
        }
    }
    return false;
}

bool CloseAppEntry(const AppEntry& app) {
    auto windows = FindAppWindowsForEntry(app);
    if (windows.empty()) return false;
    PostMessageW(windows[0].hwnd, WM_CLOSE, 0, 0);
    return true;
}

bool MinimizeOrRestoreAppWindow(const std::string& targetPathUtf8) {
    auto windows = FindAppWindows(targetPathUtf8);
    if (windows.empty()) return false;
    HWND hwnd = windows[0].hwnd;
    if (IsIconic(hwnd)) {
        ActivateSpecificWindow(hwnd);
    } else {
        ShowWindow(hwnd, SW_MINIMIZE);
    }
    return true;
}

bool CloseAppWindow(const std::string& targetPathUtf8) {
    auto windows = FindAppWindows(targetPathUtf8);
    if (windows.empty()) return false;
    PostMessageW(windows[0].hwnd, WM_CLOSE, 0, 0);
    return true;
}

void OpenAppFileLocation(const AppEntry& app) {
    std::wstring targetW = Utf8ToWide(app.targetPath);
    if (!app.lnkPath.empty() && ToLowerUtf8(app.targetPath).rfind("shell:appsfolder\\", 0) != 0) {
        // 对普通快捷方式或 .url 优先定位目标文件；若目标本身不存在或为 .url 则定位桌面快捷方式
        std::wstring lnkW = Utf8ToWide(app.lnkPath);
        if (ToLowerWide(std::filesystem::path(lnkW).extension().wstring()) == L".url") {
            targetW = lnkW;
        }
    }
    if (targetW.empty()) return;
    if (ToLowerWide(targetW).rfind(L"shell:appsfolder\\", 0) == 0) {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", L"shell:AppsFolder", nullptr, SW_SHOWNORMAL);
        return;
    }
    std::wstring param = L"/select,\"" + targetW + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
}

} // namespace gd
