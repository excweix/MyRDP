#include "ExduiShell.h"
#include "FreeRdpRuntime.h"
#include "RdpCrashLog.h"
#include <cwchar>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    if (args && std::wcscmp(args, L"--check-runtime") == 0) return EnsureFreeRdpLoaded() ? 0 : 1;
    remote::InstallCrashLog();
    // 界面基于 ExDUIR（D3D11/D2D）绘制，图标使用 SVG 资源。
    return remote::ExduiShell{}.Run();
}
