# MyRDP 构建约定

- 只维护、编译、交付一个 MyRDP 版本，所有功能合入同一程序。不要增加版本、变体包或根目录下的 build_* 目录。
- 统一使用项目根目录的 build/ 编译和测试。依赖运行库放在 build/runtime/，其他中间文件也放在 build/ 内。
- 按 README.md 构建，运行 ctest --test-dir build --output-on-failure，打包使用 cmake --build build --target package_upx。最终程序统一输出 dist/MyRDP.exe。
- 每次功能迭代或修复都必须递增版本号：只改唯一版本源 `src/AppVersion.h`（同时驱动界面「关于」页和 `app.rc` EXE 文件属性版本），并在 `CHANGELOG.md` 新增对应版本条目；交付前核对 `dist/MyRDP.exe` 的 FileVersion 已更新。
