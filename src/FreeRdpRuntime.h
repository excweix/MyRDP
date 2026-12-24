#pragma once

// 首次调用时释放内嵌的 FreeRDP 运行库并解析函数表；成功后进程内常驻。
bool EnsureFreeRdpLoaded();
