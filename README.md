# GlazeDock

一款使用 **C++20 + Win32 + Direct3D 11 / Direct2D 1.1 / DirectComposition** 原生打造的 Windows 10/11 **macOS 液态玻璃风格浮动 Dock**，具备极轻量、硬件合成、高分屏自适应与静止 **0% CPU/GPU 占用**特性。

## 核心特性

- **液态玻璃胶囊 Dock**：基于 Direct2D 1.1 离屏背景模糊、折射高光、噪点纹理与 DirectComposition 硬件合成，支持自适应亮/暗壁纸主题与光标流光跟随，启动时呈弹性上浮与波浪入场动效。
- **macOS 物理交互与自适应尺寸**：余弦钟形磁吸放大曲线、临界阻尼弹簧平滑插值、体积守恒挤压拉伸、三段重力衰减启动弹跳、拖出移出与动态区拖入固定，以及随主屏宽度自动等比缩放。
- **全屏「App 资源库」与「正在运行」叠层**：支持壁纸景深模糊展开、`Ctrl`/`Alt+Space` 全局呼出、汉字拼音/首字母实时搜索（含中文 IME 跟随）、3×N 分类大卡片、居中大文件夹，以及专属「正在运行」2×2 叠层切换窗口与多窗口选择器。
- **原生液态玻璃控制中心**：实时读取 `wlanapi` Wi-Fi、蓝牙设备、电源/电池百分比、WMI/DDC 屏幕亮度及 `IAudioEndpointVolume` 系统主音量，支持鼠标拖滑、滚轮微调与静音联动。
- **全屏与截图置顶智能避让**：利用 WinEventHook 与全屏检测，在全屏游戏、全屏视频或系统/第三方置顶截图工具启动时自动隐藏或瞬时让出 Z 序。
- **零注册表「开机自动启动」**：右键菜单与系统托盘均内置「开机自动启动」勾选项，通过用户启动目录 `.lnk` 快捷方式实现，无需管理员权限、不写入系统注册表。
- **光学液态玻璃与内置一键更新**：升级曲面折射边缘、内凹玻璃槽与临界阻尼弹簧动效；支持每日自动检测 GitHub Releases、WinHTTP 下载与 Windows BCrypt `SHA256SUMS.txt` 校验并原子替换自启。

## 安装与更新

- **安装包安装（推荐）**：从 [GitHub Releases](https://github.com/elaysia-feng/GlazeDock/releases/latest) 下载并运行 **`GlazeDockSetup.exe`**，默认免 UAC 安装到用户目录，可选创建桌面快捷方式与开机自启动，安装后可在应用内直接一键检查并更新。
- **便携单文件**：也可下载 `GlazeDock.exe` 或 `GlazeDock-v*-win64.zip` 解压即用。

## 快捷键与右键逻辑

| 操作 | 效果 |
| --- | --- |
| `Alt + Space` | 打开 / 关闭全屏「App 资源库」（若被占用自动回退 `Alt + Shift + Space`） |
| 左键点击应用图标 | 未启动则启动；单窗口已激活可切换/置顶；多窗口弹出原生窗口选择器 |
| `Shift + 左键` / 中键 | 为支持多开的应用新建窗口/实例 |
| 右键点击图标 / 胶囊 | 开关应用、新建窗口、固定/取消固定、「常驻栏」自定义 Dock 固定应用（默认常驻文件资源管理器）、开启「开机自动启动」、沉浸模式、恢复 14 项默认预设等 |
| 滚轮悬停右侧微区 | 快速微调系统音量；点击打开「控制中心」 |

## 命令行参数

- `--replace`：优雅通知已运行的旧实例退出后接管启动
- `--quit`：优雅关闭正在运行的 `GlazeDock.exe` 实例
- `--sync-desktop-preset`：无界面同步桌面与默认 14 项预设并修复图标缓存
- `--self-test`：运行完整本地自检（配置、应用扫描、图标修复、全屏遮挡、控制中心、D2D/DComp 离屏渲染及 Z 序退让）

## 从源码构建（Windows / MinGW-w64）

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

构建完成后可运行自检并启动：

```powershell
.\build\GlazeDock.exe --self-test
.\build\GlazeDock.exe
```
