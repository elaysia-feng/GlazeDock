#pragma once

#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace gd {

// UTF-8 字符串转 UTF-16 宽字符串
inline std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

// UTF-16 宽字符串转 UTF-8 字符串
inline std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

// 宽字符串转小写
inline std::wstring ToLowerWide(std::wstring_view s) {
    std::wstring res(s);
    for (wchar_t& ch : res) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return res;
}

// ASCII/UTF-8 英文字符转小写（中文保持原样）
inline std::string ToLowerUtf8(std::string_view s) {
    std::wstring w = Utf8ToWide(s);
    return WideToUtf8(ToLowerWide(w));
}

// 规范化路径用于去重与比较（转小写、统一反斜杠、去除末尾分隔符）
inline std::wstring NormalizePath(std::wstring_view path) {
    if (path.empty()) return {};
    std::wstring expanded(32768, L'\0');
    DWORD n = ExpandEnvironmentStringsW(std::wstring(path).c_str(), expanded.data(), static_cast<DWORD>(expanded.size()));
    if (n > 0 && n < expanded.size()) {
        expanded.resize(n - 1);
    } else {
        expanded = std::wstring(path);
    }
    std::error_code ec;
    std::filesystem::path p(expanded);
    std::filesystem::path lex = p.lexically_normal();
    std::wstring s = lex.wstring();
    for (wchar_t& ch : s) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    return s;
}

// FNV-1a 64 位哈希并输出 16 位十六进制字符串，用于生成稳定应用 ID
inline std::string HashIdHex(std::wstring_view text) {
    uint64_t hash = 14695981039346656037ULL;
    for (wchar_t ch : text) {
        uint16_t u = static_cast<uint16_t>(ch);
        hash ^= (u & 0xFF);
        hash *= 1099511628211ULL;
        hash ^= ((u >> 8) & 0xFF);
        hash *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << hash;
    return oss.str();
}

// 获取应用数据目录 (%LocalAppData%\GlazeDock)，不存在时自动创建
inline std::filesystem::path GetDataDir() {
    wchar_t* localAppData = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        base = std::filesystem::path(localAppData) / L"GlazeDock";
        CoTaskMemFree(localAppData);
    } else {
        wchar_t buf[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        base = std::filesystem::path(buf).parent_path() / L"GlazeDockData";
    }
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    std::filesystem::create_directories(base / L"cache" / L"icons", ec);
    return base;
}

inline std::filesystem::path GetConfigPath() {
    return GetDataDir() / L"config.json";
}

inline std::filesystem::path GetIconCacheDir() {
    return GetDataDir() / L"cache" / L"icons";
}

} // namespace gd
