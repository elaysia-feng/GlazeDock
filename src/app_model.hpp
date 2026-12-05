#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace gd {

// 资源库顶层展示分类顺序（其中“建议”和“最近添加”为动态聚合分组，其余为持久归属分类）
inline const std::vector<std::string>& GetLibraryCategoryOrder() {
    static const std::vector<std::string> cats = {
        "建议",
        "最近添加",
        "工具",
        "开发",
        "社交",
        "效率",
        "创意",
        "游戏",
        "娱乐",
        "其他"
    };
    return cats;
}

// 用户可手动移动归属的固定分类列表
inline const std::vector<std::string>& GetMutableCategories() {
    static const std::vector<std::string> cats = {
        "工具",
        "开发",
        "社交",
        "效率",
        "创意",
        "游戏",
        "娱乐",
        "其他"
    };
    return cats;
}

struct AppEntry {
    std::string id;
    std::string name;
    std::string targetPath;     // UTF-8 目标可执行文件路径
    std::string arguments;      // UTF-8 启动参数
    std::string workingDir;     // UTF-8 工作目录
    std::string lnkPath;        // UTF-8 来源 .lnk 路径
    std::string category = "其他";
    std::string iconCachePath;  // UTF-8 本地 256x256 PNG 缓存路径
    int64_t launchCount = 0;
    int64_t lastLaunchTime = 0; // Unix 秒
    int64_t createdTime = 0;    // Unix 秒
    bool hidden = false;
    bool categoryLocked = false;
    bool needsBackingPlate = false; // 是否为异形/透明图标，需要柔和圆角背板衬底
};

struct HotkeyConfig {
    UINT modifiers = MOD_ALT;
    UINT vk = VK_SPACE;
    std::string displayText = "Alt+Space";
};

struct AppConfig {
    bool initialized = false;
    bool immersiveMode = true;
    bool showTaskbarWidgets = true;
    bool desktopOnlyApps = true;
    bool foldRunningIntoStack = true;
    bool explorerPinSeeded = false; // 是否已执行过「默认常驻文件资源管理器」一次性迁移（用户移除后不再强塞）
    HotkeyConfig hotkey;
    std::vector<std::string> pinnedIds;
    std::vector<AppEntry> apps;
};

} // namespace gd
