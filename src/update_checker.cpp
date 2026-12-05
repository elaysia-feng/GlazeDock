#include "update_checker.hpp"
#include "json_lite.hpp"
#include "update_version.hpp"
#include "utf_util.hpp"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <sstream>
#include <string_view>
#include <vector>

namespace gd {

namespace {

constexpr wchar_t kLatestReleaseApiUrl[] =
    L"https://api.github.com/repos/elaysia-feng/GlazeDock/releases/latest";
constexpr size_t kMaxMetadataBytes = 256 * 1024;
constexpr size_t kMaxBinaryBytes = 100 * 1024 * 1024;

class WinHttpHandle {
public:
    explicit WinHttpHandle(HINTERNET h = nullptr) : h_(h) {}
    ~WinHttpHandle() {
        if (h_) WinHttpCloseHandle(h_);
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    HINTERNET get() const { return h_; }

private:
    HINTERNET h_ = nullptr;
};

struct HttpGetResponse {
    DWORD status = 0;
    std::wstring redirectUrl;
    std::vector<BYTE> body;
};

std::filesystem::path GetUpdateStatePath() {
    return GetDataDir() / L"update_state.json";
}

DWORD CurrentLocalDateYmd() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return static_cast<DWORD>(st.wYear) * 10000u +
           static_cast<DWORD>(st.wMonth) * 100u +
           static_cast<DWORD>(st.wDay);
}

bool ReadTextFileUtf8(const std::filesystem::path& path, std::string& outText) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart < 0 || sz.QuadPart > 1024 * 1024) {
        CloseHandle(hFile);
        return false;
    }
    outText.resize(static_cast<size_t>(sz.QuadPart));
    DWORD readBytes = 0;
    BOOL ok = TRUE;
    if (sz.QuadPart > 0) {
        ok = ReadFile(hFile, outText.data(), static_cast<DWORD>(sz.QuadPart), &readBytes, nullptr);
        outText.resize(readBytes);
    }
    CloseHandle(hFile);
    return ok == TRUE;
}

bool WriteTextFileUtf8(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = content.empty()
        ? TRUE
        : (WriteFile(hFile, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
           written == content.size());
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool ReadHeaderString(HINTERNET hRequest, DWORD headerId, std::wstring& out) {
    DWORD bytes = 0;
    WinHttpQueryHeaders(hRequest, headerId, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(wchar_t)) {
        return false;
    }
    std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(hRequest, headerId, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &bytes, WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    out.assign(buf.data());
    return !out.empty();
}

bool HttpGetOnce(const std::wstring& url,
                 size_t maxBytes,
                 bool githubApiHeaders,
                 const UpdateProgressCallback& onProgress,
                 HttpGetResponse& outResp) {
    outResp = HttpGetResponse{};
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return false;

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength > 0) {
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }
    if (path.empty()) path = L"/";

    std::wstring ua = std::wstring(L"GlazeDock/") + GLAZEDOCK_VERSION;
    WinHttpHandle session(WinHttpOpen(
        ua.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.get()) return false;
    WinHttpSetTimeouts(session.get(), 5000, 6000, 10000, 15000);

    WinHttpHandle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    if (!connection.get()) return false;

    DWORD flags = (parts.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle request(WinHttpOpenRequest(
        connection.get(),
        L"GET",
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        flags));
    if (!request.get()) return false;

    if (githubApiHeaders) {
        WinHttpAddRequestHeaders(
            request.get(),
            L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
            static_cast<DWORD>(-1),
            WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        return false;
    }

    DWORD statusSize = sizeof(outResp.status);
    if (!WinHttpQueryHeaders(request.get(),
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX,
                             &outResp.status,
                             &statusSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }

    if (outResp.status >= 300 && outResp.status < 400) {
        std::wstring loc;
        if (!ReadHeaderString(request.get(), WINHTTP_QUERY_LOCATION, loc)) return false;
        outResp.redirectUrl = std::move(loc);
        return true;
    }

    if (outResp.status != 200) {
        return true;
    }

    uint64_t totalBytes = 0;
    std::wstring contentLenW;
    if (ReadHeaderString(request.get(), WINHTTP_QUERY_CONTENT_LENGTH, contentLenW)) {
        totalBytes = static_cast<uint64_t>(_wcstoui64(contentLenW.c_str(), nullptr, 10));
        if (totalBytes > maxBytes) return false;
        outResp.body.reserve(static_cast<size_t>(totalBytes));
    }

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) return false;
        if (available == 0) break;
        if (outResp.body.size() + available > maxBytes) return false;

        const size_t offset = outResp.body.size();
        outResp.body.resize(offset + available);
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.get(), outResp.body.data() + offset, available, &readBytes)) {
            return false;
        }
        outResp.body.resize(offset + readBytes);
        if (onProgress) {
            onProgress(static_cast<uint64_t>(outResp.body.size()), totalBytes);
        }
    }
    return true;
}

bool HttpGetFollowRedirects(const std::wstring& url,
                            size_t maxBytes,
                            bool githubApiHeaders,
                            const UpdateProgressCallback& onProgress,
                            HttpGetResponse& outResp,
                            int depth = 0) {
    if (depth > 5) return false;
    if (!HttpGetOnce(url, maxBytes, githubApiHeaders, onProgress, outResp)) {
        return false;
    }
    if (outResp.redirectUrl.empty()) {
        return true;
    }
    std::wstring nextUrl = outResp.redirectUrl;
    if (nextUrl.find(L"://") == std::wstring::npos) {
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwSchemeLength = static_cast<DWORD>(-1);
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return false;
        std::wstring scheme(parts.lpszScheme, parts.dwSchemeLength);
        std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        if (nextUrl.front() != L'/') nextUrl.insert(nextUrl.begin(), L'/');
        nextUrl = scheme + L"://" + host + nextUrl;
    }
    bool sameHostApi = githubApiHeaders && (nextUrl.find(L"api.github.com") != std::wstring::npos);
    return HttpGetFollowRedirects(nextUrl, maxBytes, sameHostApi, onProgress, outResp, depth + 1);
}

void SaveUpdateState(DWORD lastCheckDate, const std::wstring& cachedVersion) {
    JsonValue root = JsonValue::MakeObject();
    root.Set("lastCheckDate", static_cast<int64_t>(lastCheckDate));
    root.Set("cachedLatestVersion", WideToUtf8(cachedVersion));
    WriteTextFileUtf8(GetUpdateStatePath(), SerializeJson(root));
}

void LoadUpdateState(DWORD& outLastCheckDate, std::wstring& outCachedVersion) {
    outLastCheckDate = 0;
    outCachedVersion.clear();
    std::string raw;
    if (!ReadTextFileUtf8(GetUpdateStatePath(), raw)) return;
    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return;
    if (const auto* d = root.Get("lastCheckDate")) {
        outLastCheckDate = static_cast<DWORD>(std::max<int64_t>(0, d->AsInt64(0)));
    }
    if (const auto* v = root.Get("cachedLatestVersion")) {
        outCachedVersion = Utf8ToWide(v->AsString());
    }
}

std::wstring StripLeadingV(std::wstring ver) {
    if (!ver.empty() && (ver.front() == L'v' || ver.front() == L'V')) {
        ver.erase(ver.begin());
    }
    return ver;
}

} // namespace

bool IsUpdateCheckDueToday() {
    DWORD lastDate = 0;
    std::wstring cached;
    LoadUpdateState(lastDate, cached);
    return lastDate != CurrentLocalDateYmd();
}

void RecordUpdateCheckToday() {
    DWORD oldDate = 0;
    std::wstring cached;
    LoadUpdateState(oldDate, cached);
    SaveUpdateState(CurrentLocalDateYmd(), cached);
}

std::wstring CachedLatestVersion() {
    DWORD lastDate = 0;
    std::wstring cached;
    LoadUpdateState(lastDate, cached);
    return cached;
}

void CacheLatestVersion(const std::wstring& version) {
    DWORD lastDate = 0;
    std::wstring oldCached;
    LoadUpdateState(lastDate, oldCached);
    if (lastDate == 0) lastDate = CurrentLocalDateYmd();
    SaveUpdateState(lastDate, version);
}

std::string ComputeBufferSha256Hex(const std::vector<BYTE>& bytes) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
        return {};
    }

    DWORD objLen = 0;
    DWORD hashLen = 0;
    DWORD ret = 0;
    bool propsOk =
        BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &ret, 0) >= 0 &&
        BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &ret, 0) >= 0;
    if (!propsOk || bytes.size() > std::numeric_limits<ULONG>::max()) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }

    std::vector<UCHAR> obj(objLen);
    std::vector<UCHAR> digest(hashLen);
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok =
        BCryptCreateHash(alg, &hHash, obj.data(), objLen, nullptr, 0, 0) >= 0 &&
        (bytes.empty() ||
         BCryptHashData(hHash, const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), 0) >= 0) &&
        BCryptFinishHash(hHash, digest.data(), hashLen, 0) >= 0;
    if (hHash) BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return {};

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(digest.size() * 2);
    for (UCHAR b : digest) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

std::string ParseSha256SumsForFile(const std::string& sumsText, const std::string& fileName) {
    std::istringstream iss(sumsText);
    std::string line;
    std::string targetLower = ToLowerUtf8(fileName);
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 66) continue;
        std::string hash = line.substr(0, 64);
        bool hexOk = std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
            return std::isxdigit(c) != 0;
        });
        if (!hexOk) continue;

        size_t pos = 64;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t' || line[pos] == '*')) {
            ++pos;
        }
        std::string name = line.substr(pos);
        if (ToLowerUtf8(name) == targetLower) {
            for (char& ch : hash) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return hash;
        }
    }
    return {};
}

UpdateCheckResult CheckLatestRelease() {
    HttpGetResponse resp;
    if (!HttpGetFollowRedirects(kLatestReleaseApiUrl, kMaxMetadataBytes, true, nullptr, resp)) {
        return {false, false, {}, {}, {}, {}, L"无法连接 GitHub，请检查网络或代理设置后重试。"};
    }
    if (resp.status == 404) {
        return {false, false, {}, {}, {}, {}, L"GitHub 仓库尚未发布任何 Release（或 Actions 构建正在进行中）。"};
    }
    if (resp.status != 200) {
        return {false, false, {}, {}, {}, {},
                L"GitHub 返回状态码 HTTP " + std::to_wstring(resp.status) + L"，请稍后再试。"};
    }

    std::string bodyUtf8(reinterpret_cast<const char*>(resp.body.data()), resp.body.size());
    JsonValue root;
    if (!ParseJson(bodyUtf8, root) || !root.IsObject()) {
        return {false, false, {}, {}, {}, {}, L"GitHub 返回的发布 JSON 数据无法解析。"};
    }

    const JsonValue* tagVal = root.Get("tag_name");
    if (!tagVal || !tagVal->IsString()) {
        return {false, false, {}, {}, {}, {}, L"Release 信息缺少 tag_name 字段。"};
    }

    std::wstring tagW = StripLeadingV(Utf8ToWide(tagVal->AsString()));
    auto cmp = CompareReleaseVersions(tagW, GLAZEDOCK_VERSION);
    if (!cmp) {
        return {false, false, {}, {}, {}, {}, L"Release 版本号格式无法识别：" + tagW};
    }

    UpdateCheckResult res;
    res.succeeded = true;
    res.hasUpdate = (*cmp > 0);
    res.latestVersion = tagW;
    if (const JsonValue* notesVal = root.Get("body")) {
        if (notesVal->IsString()) {
            res.releaseNotes = Utf8ToWide(notesVal->AsString());
        }
    }
    if (res.releaseNotes.empty()) {
        res.releaseNotes = L"• 性能优化与视觉动效体验提升。\r\n• 修复若干已知问题，建议更新到最新版本。";
    }

    if (const JsonValue* assetsVal = root.Get("assets")) {
        if (assetsVal->IsArray()) {
            for (const auto& item : assetsVal->arrVal) {
                if (!item.IsObject()) continue;
                const JsonValue* nameV = item.Get("name");
                const JsonValue* urlV = item.Get("browser_download_url");
                if (!nameV || !urlV || !nameV->IsString() || !urlV->IsString()) continue;
                std::string assetNameLow = ToLowerUtf8(nameV->AsString());
                if (assetNameLow == "glazedock.exe") {
                    res.exeUrl = Utf8ToWide(urlV->AsString());
                } else if (assetNameLow == "sha256sums.txt") {
                    res.shaSumsUrl = Utf8ToWide(urlV->AsString());
                }
            }
        }
    }

    if (res.hasUpdate && res.exeUrl.empty()) {
        res.exeUrl = L"https://github.com/elaysia-feng/GlazeDock/releases/download/v" + tagW + L"/GlazeDock.exe";
    }
    return res;
}

UpdateDownloadResult DownloadVerifiedUpdate(const UpdateCheckResult& releaseInfo,
                                            const UpdateProgressCallback& onProgress) {
    auto cmp = CompareReleaseVersions(releaseInfo.latestVersion, GLAZEDOCK_VERSION);
    if (!cmp || *cmp <= 0) {
        return {false, false, {}, releaseInfo.latestVersion, L"当前版本已是最新，无需下载。"};
    }
    if (releaseInfo.exeUrl.empty()) {
        return {false, false, {}, releaseInfo.latestVersion, L"未找到 GlazeDock.exe 下载链接。"};
    }

    std::string expectedHash;
    if (!releaseInfo.shaSumsUrl.empty()) {
        HttpGetResponse sumsResp;
        if (!HttpGetFollowRedirects(releaseInfo.shaSumsUrl, 64 * 1024, false, nullptr, sumsResp) ||
            sumsResp.status != 200) {
            return {false, false, {}, releaseInfo.latestVersion, L"下载 SHA256SUMS.txt 校验文件失败。"};
        }
        std::string sumsText(reinterpret_cast<const char*>(sumsResp.body.data()), sumsResp.body.size());
        expectedHash = ParseSha256SumsForFile(sumsText, "GlazeDock.exe");
        if (expectedHash.empty()) {
            return {false, false, {}, releaseInfo.latestVersion, L"SHA256SUMS.txt 中未包含 GlazeDock.exe 校验值。"};
        }
    }

    HttpGetResponse binResp;
    if (!HttpGetFollowRedirects(releaseInfo.exeUrl, kMaxBinaryBytes, false, onProgress, binResp) ||
        binResp.status != 200 || binResp.body.size() < 4096) {
        return {false, false, {}, releaseInfo.latestVersion, L"下载 GlazeDock.exe 失败，请检查网络连接。"};
    }

    if (binResp.body[0] != 'M' || binResp.body[1] != 'Z') {
        return {false, false, {}, releaseInfo.latestVersion, L"下载文件不是有效的 Windows 可执行程序（PE 头异常）。"};
    }

    bool shaVerified = false;
    if (!expectedHash.empty()) {
        std::string actualHash = ComputeBufferSha256Hex(binResp.body);
        if (actualHash.empty() || _stricmp(actualHash.c_str(), expectedHash.c_str()) != 0) {
            return {false, false, {}, releaseInfo.latestVersion, L"安装包 SHA-256 校验不匹配，已中止更新。"};
        }
        shaVerified = true;
    }

    std::error_code ec;
    std::filesystem::path updateDir = GetDataDir() / L"updates";
    std::filesystem::create_directories(updateDir, ec);

    std::wstring fileName = L"GlazeDock-v" + releaseInfo.latestVersion + L".exe";
    std::filesystem::path partPath = updateDir / (fileName + L".part");
    std::filesystem::path finalPath = updateDir / fileName;

    HANDLE hFile = CreateFileW(partPath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return {false, false, {}, releaseInfo.latestVersion, L"无法创建更新缓存文件。"};
    }
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, binResp.body.data(), static_cast<DWORD>(binResp.body.size()), &written, nullptr);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);

    if (!ok || written != binResp.body.size()) {
        DeleteFileW(partPath.c_str());
        return {false, false, {}, releaseInfo.latestVersion, L"写入下载文件时磁盘出错。"};
    }

    if (!MoveFileExW(partPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(partPath.c_str());
        return {false, false, {}, releaseInfo.latestVersion, L"落盘更新文件失败。"};
    }

    return {true, shaVerified, finalPath, releaseInfo.latestVersion, {}};
}

bool ApplyDownloadedUpdateAndRestart(const std::filesystem::path& downloadedExe,
                                     std::wstring& outError) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(downloadedExe, ec)) {
        outError = L"找不到已下载的更新文件。";
        return false;
    }

    wchar_t selfBuf[MAX_PATH * 2] = {};
    DWORD selfLen = GetModuleFileNameW(nullptr, selfBuf, MAX_PATH * 2);
    if (selfLen == 0 || selfLen >= MAX_PATH * 2) {
        outError = L"无法定位当前运行路径。";
        return false;
    }

    std::filesystem::path curExe(selfBuf);
    std::filesystem::path backupExe = curExe.parent_path() /
        (L"GlazeDock.old." + std::to_wstring(GetCurrentProcessId()) + L".exe");

    if (!MoveFileExW(curExe.c_str(), backupExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        // 如程序位于受 UAC 保护的 Program Files 等只读目录，打开已校验新文件所在目录供手动替换
        std::wstring selParam = L"/select,\"" + downloadedExe.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", selParam.c_str(), nullptr, SW_SHOWNORMAL);
        outError = L"无权写入程序所在目录，已为您打开新版本文件所在文件夹。";
        return false;
    }

    if (!CopyFileW(downloadedExe.c_str(), curExe.c_str(), FALSE)) {
        MoveFileExW(backupExe.c_str(), curExe.c_str(), MOVEFILE_REPLACE_EXISTING);
        outError = L"替换新版 GlazeDock.exe 失败，已恢复原文件。";
        return false;
    }

    std::wstring cmdLine = L"\"" + curExe.wstring() + L"\" --replace --cleanup-old";
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(curExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        0, nullptr, curExe.parent_path().wstring().c_str(), &si, &pi)) {
        MoveFileExW(backupExe.c_str(), curExe.c_str(), MOVEFILE_REPLACE_EXISTING);
        outError = L"启动新版本进程失败。";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void CleanupOldUpdateBinaries() {
    wchar_t selfBuf[MAX_PATH * 2] = {};
    DWORD selfLen = GetModuleFileNameW(nullptr, selfBuf, MAX_PATH * 2);
    if (selfLen == 0 || selfLen >= MAX_PATH * 2) return;

    std::filesystem::path selfPath(selfBuf);
    std::filesystem::path dir = selfPath.parent_path();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::wstring fn = ToLowerWide(entry.path().filename().wstring());
        if (fn.rfind(L"glazedock.old.", 0) == 0 && fn.ends_with(L".exe")) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

} // namespace gd
