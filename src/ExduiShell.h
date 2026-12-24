#pragma once

#ifdef _WIN32
#include <windows.h>

namespace remote {

// 基于 ExDUIR（D3D11/D2D）的界面壳层。所有 UI 绘制走 ExDUIR Canvas，
// 图标使用 assets/icons 下的 SVG 资源，不使用 GDI 绘制界面。
class ExduiShell final {
public:
    int Run();
};

} // namespace remote

#endif
