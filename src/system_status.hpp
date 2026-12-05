#pragma once

#include <windows.h>
#include <string>

namespace gd {

// 控制中心实时系统状态快照（打开控制中心时按需读取，零后台轮询）
struct ControlCenterState {
    bool wifiConnected = false;
    std::wstring wifiSsid;
    bool bluetoothEnabled = false;
    bool bluetoothConnected = false;
    std::wstring bluetoothDevice;
    bool hasBattery = false;
    int batteryPercent = 100;
    bool batteryCharging = false;
    bool batterySaver = false;
    bool brightnessSupported = false;
    float brightness01 = 0.7f;
    float volume01 = 0.5f;
    bool muted = false;
};

// 读取控制中心全部实时状态（Wi-Fi/蓝牙/电量/亮度/音量）
void QueryControlCenterState(ControlCenterState& outState);

// 读取主音频输出设备当前音量（0.0~1.0）与静音状态
bool GetSystemAudioState(float& outLevel01, bool& outMuted);

// 按增量调节系统主音量（如 +0.04f / -0.04f）并返回更新后状态
bool AdjustSystemVolume(float delta, float& outLevel01, bool& outMuted);

// 直接设置系统主音量绝对值（0.0~1.0）并返回更新后状态
bool SetSystemVolume(float level01, float& outLevel01, bool& outMuted);

// 切换系统主音量静音状态并返回更新后状态
bool ToggleSystemMute(float& outLevel01, bool& outMuted);

// 设置屏幕亮度（0.0~1.0，优先笔记本 WMI，失败回退台式机 DDC/CI）
bool SetSystemBrightness(float level01);

// 获取格式化本地时钟文本（如 "16:25"、"12/5 周六" 及完整日期提示）
void GetFormattedClock(std::wstring& outTimeHHMM,
                       std::wstring& outDateStr,
                       std::wstring& outFullTooltip);

// 触发 Windows 原生快捷键（如 Win+A 快速设置、Win+N 通知与日历、Win+D 显示桌面）
void TriggerWinHotkey(WORD vk);

// 打开 Windows 系统设置 URI（如 ms-settings:network-wifi）或声音设置
void OpenWindowsSettingsUri(const wchar_t* uri);
void OpenSystemSoundSettings();

} // namespace gd
