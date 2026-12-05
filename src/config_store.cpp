#include "config_store.hpp"
#include "com_ptr.hpp"
#include "json_lite.hpp"
#include "utf_util.hpp"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <sstream>
#include <vector>

namespace gd {

namespace {

std::string TrimAscii(std::string s) {
    auto isWs = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && isWs(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && isWs(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

bool ReadFileUtf8(const std::filesystem::path& path, std::string& out) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart < 0 || sz.QuadPart > 32 * 1024 * 1024) {
        CloseHandle(hFile);
        return false;
    }

    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD readBytes = 0;
    BOOL ok = TRUE;
    if (sz.QuadPart > 0) {
        ok = ReadFile(hFile, out.data(), static_cast<DWORD>(sz.QuadPart), &readBytes, nullptr);
        out.resize(readBytes);
    }
    CloseHandle(hFile);
    return ok == TRUE;
}

bool WriteFileUtf8Atomic(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    std::filesystem::path tmpPath = path;
    tmpPath += L".tmp";

    HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    BOOL ok = TRUE;
    if (!content.empty()) {
        ok = WriteFile(hFile, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
        if (ok && written != content.size()) ok = FALSE;
    }
    FlushFileBuffers(hFile);
    CloseHandle(hFile);

    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

} // namespace

HotkeyConfig ParseHotkeyString(const std::string& text) {
    HotkeyConfig cfg;
    std::string cleaned = TrimAscii(text);
    if (cleaned.empty()) return cfg;

    std::istringstream iss(cleaned);
    std::string token;
    UINT mods = 0;
    UINT vk = 0;
    std::vector<std::string> modNames;
    std::string keyName;

    while (std::getline(iss, token, '+')) {
        std::string t = ToLowerUtf8(TrimAscii(token));
        if (t.empty()) continue;
        if (t == "alt") {
            if ((mods & MOD_ALT) == 0) { mods |= MOD_ALT; modNames.push_back("Alt"); }
        } else if (t == "ctrl" || t == "control") {
            if ((mods & MOD_CONTROL) == 0) { mods |= MOD_CONTROL; modNames.push_back("Ctrl"); }
        } else if (t == "shift") {
            if ((mods & MOD_SHIFT) == 0) { mods |= MOD_SHIFT; modNames.push_back("Shift"); }
        } else if (t == "win" || t == "super") {
            if ((mods & MOD_WIN) == 0) { mods |= MOD_WIN; modNames.push_back("Win"); }
        } else if (t == "space") {
            vk = VK_SPACE;
            keyName = "Space";
        } else if (t == "tab") {
            vk = VK_TAB;
            keyName = "Tab";
        } else if (t.size() == 1 && ((t[0] >= 'a' && t[0] <= 'z') || (t[0] >= '0' && t[0] <= '9'))) {
            char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
            vk = static_cast<UINT>(upper);
            keyName = std::string(1, upper);
        } else if (t.size() >= 2 && t[0] == 'f') {
            int fnum = std::atoi(t.c_str() + 1);
            if (fnum >= 1 && fnum <= 12) {
                vk = static_cast<UINT>(VK_F1 + (fnum - 1));
                keyName = "F" + std::to_string(fnum);
            }
        }
    }

    if (mods != 0 && vk != 0) {
        cfg.modifiers = mods;
        cfg.vk = vk;
        std::string disp;
        for (const auto& m : modNames) {
            if (!disp.empty()) disp += "+";
            disp += m;
        }
        disp += "+" + keyName;
        cfg.displayText = disp;
    }
    return cfg;
}

bool LoadConfig(AppConfig& outConfig, const std::filesystem::path& path) {
    outConfig = AppConfig{};
    std::string raw;
    if (!ReadFileUtf8(path, raw)) return false;

    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return false;

    if (const auto* initVal = root.Get("initialized")) {
        outConfig.initialized = initVal->AsBool(false);
    }
    if (const auto* immVal = root.Get("immersiveMode")) {
        outConfig.immersiveMode = immVal->AsBool(true);
    }
    if (const auto* tbVal = root.Get("showTaskbarWidgets")) {
        outConfig.showTaskbarWidgets = tbVal->AsBool(true);
    }
    if (const auto* deskVal = root.Get("desktopOnlyApps")) {
        outConfig.desktopOnlyApps = deskVal->AsBool(true);
    }
    if (const auto* foldVal = root.Get("foldRunningIntoStack")) {
        outConfig.foldRunningIntoStack = foldVal->AsBool(true);
    }
    if (const auto* seedVal = root.Get("explorerPinSeeded")) {
        outConfig.explorerPinSeeded = seedVal->AsBool(false);
    }
    if (const auto* hkVal = root.Get("hotkey")) {
        if (hkVal->IsString()) {
            outConfig.hotkey = ParseHotkeyString(hkVal->AsString("Alt+Space"));
        }
    }
    if (const auto* pinnedVal = root.Get("pinnedIds")) {
        if (pinnedVal->IsArray()) {
            for (const auto& item : pinnedVal->arrVal) {
                if (item.IsString() && !item.strVal.empty()) {
                    outConfig.pinnedIds.push_back(item.strVal);
                }
            }
        }
    }
    if (const auto* appsVal = root.Get("apps")) {
        if (appsVal->IsArray()) {
            for (const auto& item : appsVal->arrVal) {
                if (!item.IsObject()) continue;
                AppEntry e;
                if (const auto* v = item.Get("id")) e.id = v->AsString();
                if (const auto* v = item.Get("name")) e.name = v->AsString();
                if (const auto* v = item.Get("targetPath")) e.targetPath = v->AsString();
                if (const auto* v = item.Get("arguments")) e.arguments = v->AsString();
                if (const auto* v = item.Get("workingDir")) e.workingDir = v->AsString();
                if (const auto* v = item.Get("lnkPath")) e.lnkPath = v->AsString();
                if (const auto* v = item.Get("category")) e.category = v->AsString("其他");
                if (const auto* v = item.Get("iconCachePath")) e.iconCachePath = v->AsString();
                if (const auto* v = item.Get("launchCount")) e.launchCount = v->AsInt64(0);
                if (const auto* v = item.Get("lastLaunchTime")) e.lastLaunchTime = v->AsInt64(0);
                if (const auto* v = item.Get("createdTime")) e.createdTime = v->AsInt64(0);
                if (const auto* v = item.Get("hidden")) e.hidden = v->AsBool(false);
                if (const auto* v = item.Get("categoryLocked")) e.categoryLocked = v->AsBool(false);
                if (const auto* v = item.Get("needsBackingPlate")) e.needsBackingPlate = v->AsBool(false);

                if (!e.id.empty() && !e.targetPath.empty()) {
                    outConfig.apps.push_back(std::move(e));
                }
            }
        }
    }

    return true;
}

bool SaveConfig(const AppConfig& config, const std::filesystem::path& path) {
    JsonValue root = JsonValue::MakeObject();
    root.Set("version", 1);
    root.Set("initialized", config.initialized);
    root.Set("immersiveMode", config.immersiveMode);
    root.Set("showTaskbarWidgets", config.showTaskbarWidgets);
    root.Set("desktopOnlyApps", config.desktopOnlyApps);
    root.Set("foldRunningIntoStack", config.foldRunningIntoStack);
    root.Set("explorerPinSeeded", config.explorerPinSeeded);
    root.Set("hotkey", config.hotkey.displayText);

    JsonValue pinnedArr = JsonValue::MakeArray();
    for (const auto& id : config.pinnedIds) {
        pinnedArr.PushBack(id);
    }
    root.Set("pinnedIds", std::move(pinnedArr));

    JsonValue appsArr = JsonValue::MakeArray();
    for (const auto& e : config.apps) {
        JsonValue obj = JsonValue::MakeObject();
        obj.Set("id", e.id);
        obj.Set("name", e.name);
        obj.Set("targetPath", e.targetPath);
        obj.Set("arguments", e.arguments);
        obj.Set("workingDir", e.workingDir);
        obj.Set("lnkPath", e.lnkPath);
        obj.Set("category", e.category);
        obj.Set("iconCachePath", e.iconCachePath);
        obj.Set("launchCount", e.launchCount);
        obj.Set("lastLaunchTime", e.lastLaunchTime);
        obj.Set("createdTime", e.createdTime);
        obj.Set("hidden", e.hidden);
        obj.Set("categoryLocked", e.categoryLocked);
        obj.Set("needsBackingPlate", e.needsBackingPlate);
        appsArr.PushBack(std::move(obj));
    }
    root.Set("apps", std::move(appsArr));

    return WriteFileUtf8Atomic(path, SerializeJson(root));
}

std::filesystem::path GetAutoStartShortcutPath() {
    wchar_t* startupDir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &startupDir)) && startupDir) {
        std::filesystem::path res = std::filesystem::path(startupDir) / L"GlazeDock.lnk";
        CoTaskMemFree(startupDir);
        return res;
    }
    return {};
}

bool CreateShortcutAtPath(const std::filesystem::path& lnkPath,
                          const std::wstring& targetExe,
                          const std::wstring& arguments,
                          const std::wstring& workDir,
                          const std::wstring& description) {
    if (lnkPath.empty() || targetExe.empty()) return false;

    std::error_code ec;
    if (lnkPath.has_parent_path()) {
        std::filesystem::create_directories(lnkPath.parent_path(), ec);
    }

    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,
        reinterpret_cast<void**>(shellLink.GetAddressOf()));
    if (FAILED(hr) || !shellLink) return false;

    shellLink->SetPath(targetExe.c_str());
    if (!arguments.empty()) {
        shellLink->SetArguments(arguments.c_str());
    }
    if (!workDir.empty()) {
        shellLink->SetWorkingDirectory(workDir.c_str());
    }
    if (!description.empty()) {
        shellLink->SetDescription(description.c_str());
    }
    shellLink->SetIconLocation(targetExe.c_str(), 0);

    ComPtr<IPersistFile> persistFile;
    hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(persistFile.GetAddressOf()));
    if (FAILED(hr) || !persistFile) return false;

    hr = persistFile->Save(lnkPath.c_str(), TRUE);
    return SUCCEEDED(hr);
}

bool IsAutoStartEnabled() {
    std::filesystem::path lnk = GetAutoStartShortcutPath();
    if (lnk.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(lnk, ec);
}

bool SetAutoStartEnabled(bool enable) {
    std::filesystem::path lnk = GetAutoStartShortcutPath();
    if (lnk.empty()) return false;

    if (!enable) {
        std::error_code ec;
        if (!std::filesystem::exists(lnk, ec)) return true;
        return std::filesystem::remove(lnk, ec) || !std::filesystem::exists(lnk, ec);
    }

    std::wstring exeBuf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, exeBuf.data(), static_cast<DWORD>(exeBuf.size()));
    if (len == 0 || len >= exeBuf.size()) return false;
    exeBuf.resize(len);

    std::filesystem::path exePath(exeBuf);
    std::wstring workDir = exePath.parent_path().wstring();
    return CreateShortcutAtPath(
        lnk,
        exePath.wstring(),
        L"",
        workDir,
        L"GlazeDock - 液态玻璃浮动 Dock");
}

} // namespace gd
