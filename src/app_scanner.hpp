#pragma once

#include "app_model.hpp"
#include <windows.h>
#include <string>
#include <vector>

namespace gd {

// 某个应用当前打开的单个顶层窗口信息（支持浏览器/编辑器等多窗口选择）
struct AppWindowInfo {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
    bool isMinimized = false;
    bool isForeground = false;
};

// 按本地关键词规则将应用归类到内置分类
std::string ClassifyApp(const std::string& nameUtf8, const std::string& targetPathUtf8);

// 扫描桌面或 Start Menu 中的应用快捷方式，过滤无效/卸载/个人文档并去重，合并入 config
int ScanAndMergeApps(AppConfig& config);

// 根据内置开发/常用应用优先桶生成 macOS 风格默认固定区 ID 列表（默认 14 个）
std::vector<std::string> BuildPresetPinnedIds(const std::vector<AppEntry>& apps, size_t maxCount = 14);

// 判断条目是否为无参数的 Windows 文件资源管理器本体（explorer.exe，类似 macOS Finder 常驻）
bool IsExplorerAppEntry(const AppEntry& app);

// 应用激活/启动结果状态
enum class AppActivateResult {
    Activated,
    Minimized,
    LaunchedNew,
    ElevatedTrayBlocked,
    Failed
};

// 判断应用是否明确支持多开/多窗口（浏览器、终端、编辑器、Office 等）
bool SupportsMultipleInstances(const AppEntry& app);

// 检测应用主进程是否已在后台运行（通过 Toolhelp 枚举，可识别提权管理员进程）
bool IsAppProcessRunning(const AppEntry& app, bool* outAnyElevated = nullptr, bool allowOwnProcessForTest = false);

// 判断窗口是否为 Windows 任务栏级别的真实可交互顶层应用窗口（过滤 0 透明度、屏外、阴影、IME 与内部辅助窗）
bool IsRealTaskbarAppWindow(HWND hwnd, bool allowOwnProcessForTest = false);

// 判断进程镜像文件名是否属于后台守护/崩溃上报/辅助服务程序（两端共用，避免误判运行态）
bool IsIgnoredBackgroundServiceExeName(const std::wstring& exeNameLower);

// 提取支持目录族归属识别的启动器安装目录前缀（如 ksolaunch / update / squirrel / uu_launcher）
std::wstring ExtractAppFamilyDirPrefix(const std::wstring& normPath, bool isolated = false);

// 根据 AppEntry 获取当前打开的可见窗口列表（兼容 PWA/.url/UWP/普通 exe）
std::vector<AppWindowInfo> FindAppWindowsForEntry(const AppEntry& app);

// 查找最小化或隐藏到系统托盘的真实应用主窗口（排除框架/IME 隐藏通信窗）
std::vector<AppWindowInfo> FindHiddenAppWindowsForEntry(const AppEntry& app, bool allowOwnProcessForTest = false);

// 枚举与目标可执行文件匹配的全部可见主窗口（按 Z 序从前到后）
std::vector<AppWindowInfo> FindAppWindows(const std::string& targetPathUtf8);

// 激活并置前指定窗口（若已最小化或隐藏到托盘则先显示还原）
bool ActivateSpecificWindow(HWND hwnd);

// 新建一个窗口/新进程实例（forceNewWindow=true 时对浏览器/编辑器附加 --new-window）
bool LaunchNewAppInstance(AppEntry& app, bool forceNewWindow = false);

// 激活已运行窗口或通过 ShellExecuteExW 启动应用，同时更新 launchCount 与 lastLaunchTime
bool LaunchApp(AppEntry& app);

// 任务栏风格点击切换（含托盘隐藏窗唤醒与提权单实例防误开保护）
AppActivateResult ActivateOrToggleAppEx(AppEntry& app, bool allowMinimizeIfActive = true);

// 任务栏风格点击切换：未运行则启动；运行中但非前台则置前；已在前台则最小化
bool ActivateOrToggleApp(AppEntry& app, bool allowMinimizeIfActive = true);

// 基于 AppEntry 最小化、还原或关闭目标应用窗口（兼容终端、PWA、UWP 与隐藏托盘主窗）
bool MinimizeOrRestoreAppEntry(const AppEntry& app);
bool CloseAppEntry(const AppEntry& app);

// 最小化或还原指定应用的顶层窗口（兼容旧接口）
bool MinimizeOrRestoreAppWindow(const std::string& targetPathUtf8);

// 向指定应用主窗口发送 WM_CLOSE 请求关闭（兼容旧接口）
bool CloseAppWindow(const std::string& targetPathUtf8);

// 在资源管理器中打开应用所在位置（选中目标文件）
void OpenAppFileLocation(const AppEntry& app);

} // namespace gd
