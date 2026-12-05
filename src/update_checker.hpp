#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace gd {

struct UpdateCheckResult {
    bool succeeded = false;
    bool hasUpdate = false;
    std::wstring latestVersion;
    std::wstring releaseNotes;
    std::wstring exeUrl;
    std::wstring shaSumsUrl;
    std::wstring error;
};

struct UpdateDownloadResult {
    bool succeeded = false;
    bool sha256Verified = false;
    std::filesystem::path downloadedExePath;
    std::wstring version;
    std::wstring error;
};

using UpdateProgressCallback = std::function<void(uint64_t downloadedBytes, uint64_t totalBytes)>;

// 每日更新检查记录与缓存版本号读写（零注册表，保存在 %LocalAppData%\GlazeDock\update_state.json）
bool IsUpdateCheckDueToday();
void RecordUpdateCheckToday();
std::wstring CachedLatestVersion();
void CacheLatestVersion(const std::wstring& version);

// 纯逻辑校验辅助（便于 --self-test 单元测试）
std::string ComputeBufferSha256Hex(const std::vector<BYTE>& bytes);
std::string ParseSha256SumsForFile(const std::string& sumsText, const std::string& fileName);

// 查询 GitHub Releases latest 接口解析最新版本与下载资产
UpdateCheckResult CheckLatestRelease();

// 流式下载新版 GlazeDock.exe 并完成 PE 头与 SHA-256 校验（支持进度回调）
UpdateDownloadResult DownloadVerifiedUpdate(const UpdateCheckResult& releaseInfo,
                                            const UpdateProgressCallback& onProgress = nullptr);

// 原子重命名旧实例可执行文件、写入校验通过的新版本并以 --replace --cleanup-old 拉起重启
bool ApplyDownloadedUpdateAndRestart(const std::filesystem::path& downloadedExe,
                                     std::wstring& outError);

// 清理升级或热编译遗留的 GlazeDock.old.*.exe（忽略仍被系统锁定的文件）
void CleanupOldUpdateBinaries();

} // namespace gd
