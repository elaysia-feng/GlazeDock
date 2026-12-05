#pragma once

#include "app_model.hpp"
#include <windows.h>
#include <string>
#include <unordered_set>
#include <vector>

namespace gd {

// 前台窗口对 Dock 的遮挡/全屏状态
enum class WindowOcclusionState {
    None = 0,               // 无遮挡，Dock 正常显示
    OverlapOrMaximized = 1, // 最大化、F11 无边框全屏或窗口覆盖 Dock 区域（自动收起，底边贴边可唤出）
    ExclusiveFullscreen = 2 // D3D 独占全屏游戏（彻底隐藏，不启用底边触发条）
};

// 对指定窗口评估是否对 Dock 产生全屏/最大化/重叠遮挡（支持单元测试通过 allowOwnProcessForTest=true 直接校验真实窗口）
WindowOcclusionState EvaluateWindowOcclusion(HWND fg,
                                             const RECT& dockMonitorRect,
                                             const RECT& dockCapsuleScreenRect,
                                             bool allowOwnProcessForTest = false);

// 综合 SHQueryUserNotificationState 与前台窗口矩形评估当前遮挡状态
WindowOcclusionState GetForegroundOcclusionState(const RECT& dockMonitorRect,
                                                 const RECT& dockCapsuleScreenRect);

// 按 Z 序查找当前覆盖主屏的外部全屏置顶浮层（含 WS_EX_TOOLWINDOW 截图/取色覆盖层）
HWND FindFullscreenTopmostOverlay(const RECT& dockMonitorRect, bool allowOwnProcessForTest = false);

// 兼容旧布尔语义：任意全屏或遮挡状态均返回 true
bool IsForegroundFullscreenApp();

// 枚举当前正在运行的全部桌面应用窗口：
// - outRunningIds: 所有正在运行的应用 ID 集合（含已扫描与临时动态发现的应用）
// - outActiveAppId: 当前前台激活窗口对应的应用 ID（可能为空）
// - outRuntimeExtraApps: 未在 config.apps 中的临时动态运行应用（供 IconCache 按需提图与 Dock 展示）
void CollectRunningDesktopApps(const AppConfig& config,
                               std::unordered_set<std::string>& outRunningIds,
                               std::string& outActiveAppId,
                               std::vector<AppEntry>& outRuntimeExtraApps);

// 枚举当前正在运行的全部未固定可见应用（最多 10 个），并按 macOS 规则附加最多 maxCount（默认 3 个）最近使用/托盘运行应用 ID
std::vector<std::string> GetDynamicRecentOrRunningAppIds(
    const AppConfig& config,
    size_t maxCount = 3,
    std::unordered_set<std::string>* outRunningIds = nullptr,
    std::string* outActiveAppId = nullptr,
    std::vector<AppEntry>* outRuntimeExtraApps = nullptr,
    std::unordered_set<std::string>* outVisibleRunningIds = nullptr);

} // namespace gd
