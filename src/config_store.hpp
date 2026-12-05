#pragma once

#include "app_model.hpp"
#include <filesystem>
#include <string>

namespace gd {

// 从本地 config.json 读取配置；若文件不存在或损坏则返回默认值并标记 initialized=false
bool LoadConfig(AppConfig& outConfig, const std::filesystem::path& path);

// 原子写入 config.json（UTF-8 无 BOM）
bool SaveConfig(const AppConfig& config, const std::filesystem::path& path);

// 解析快捷键字符串（如 "Alt+Space", "Ctrl+Alt+L", "Win+Space"）
HotkeyConfig ParseHotkeyString(const std::string& text);

// 获取当前用户 Windows 启动文件夹下的 GlazeDock.lnk 快捷方式路径（零注册表、免管理员权限）
std::filesystem::path GetAutoStartShortcutPath();

// 创建 .lnk 快捷方式到指定路径
bool CreateShortcutAtPath(const std::filesystem::path& lnkPath,
                          const std::wstring& targetExe,
                          const std::wstring& arguments,
                          const std::wstring& workDir,
                          const std::wstring& description);

// 检测及切换「开机自动启动」开关状态
bool IsAutoStartEnabled();
bool SetAutoStartEnabled(bool enable);

} // namespace gd
