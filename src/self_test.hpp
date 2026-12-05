#pragma once

#include <windows.h>

namespace gd {

// 运行无界面自动化自检（--self-test）：
// 1. 真实应用扫描、分类与 config.json 读写校验
// 2. 高清 256x256 PNG 图标提取与至少 3 个文件抽查校验
// 3. D3D11 + Direct2D 1.1 + DirectComposition + 高斯模糊 + DirectWrite 离屏渲染与释放校验
int RunSelfTest(HINSTANCE hInst);

} // namespace gd
