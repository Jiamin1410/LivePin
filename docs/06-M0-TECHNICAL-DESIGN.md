# M0 技术设计说明：工程底座、工具链适配与系统托盘架构

- **所属里程碑**：M0 (`Engineering Foundation`)
- **关联文档**：[02-ADR-001](02-ADR-001-Tech-Stack.md) · [03-ARCHITECTURE](03-ARCHITECTURE.md) · [04-ENGINEERING-STANDARDS](04-ENGINEERING-STANDARDS.md)

---

## 1. 模块划分与静态库解耦策略

为确保核心逻辑 **零 GUI 句柄耦合、100% 可由 `CTest` 独立验证**，CMake 构建目标拆分为三层：

1. **`livepin_core`（纯核心静态库，零窗口/GDI 依赖）**
   - `status`：统一 `ErrorCode`、`Status` 与 `Result<T>` 返回值契约，跨边界零异常。
   - `utf8`：严格遵循 RFC 3629 的 UTF-8 ↔ UTF-16LE（含代理对 `U+10000..U+10FFFF`、拒绝超长编码与孤立代理项）双向无损转换及容错转换。
   - `dpi_geometry`：多显示器虚拟桌面物理像素（`PhysicalPx`）与 Direct2D 逻辑坐标（`LogicalDip`）双向换算、跨负坐标副屏边界计算、最大相交面积显示器命中与边缘磁吸计算。
   - `json_config`：零外部依赖的 RFC 8259 JSON DOM 解析/格式化器、人类可读热键弦（如 `Ctrl+Shift+A`、`Alt+1`）解析器、以及基于临时文件 + `MoveFileExW(MOVEFILE_REPLACE_EXISTING)` 的原子配置持久化。
2. **`livepin_platform`（Windows 平台抽象静态库）**
   - `raii_handles`：`UniqueWinHandle`（覆盖 Kernel / GDI / MemoryDC / Icon / Menu / HWND / HMODULE）、`ScopedWindowDc`、`ComPtr<T>` 与原生 `SrwLock`。
   - `logger`：基于 `SRWLOCK` 保护的栈缓冲结构化日志器，支持毫秒级本地时间戳、线程号、`GetLastError()` / `HRESULT` 十六进制诊断码与日志文件大小阈值保护。
   - `win32_dpi`：动态挂载 `PerMonitorV2` 感知与多显示器物理矩形/DPI 实时枚举。
3. **`LivePin`（Win32 原生常驻主程序 `-mwindows`）**
   - `HotkeyManager`：集中管理全局快捷键（强制叠加 `MOD_NOREPEAT` 防止长按消息洪泛），记录键位冲突状态并在析构时确定性 `UnregisterHotKey`。
   - `TrayController`：隐藏宿主消息窗 + `Shell_NotifyIconW`，监听 `TaskbarCreated` 系统广播以在 `explorer.exe` 重启后自动恢复托盘图标，并遵循 KB135788 规范处理右键原生弹出菜单焦点。
   - `Application`：命名互斥量（`Local\LivePin_SingleInstance_Mutex_v1`）单实例保护 + 纯阻塞 `GetMessageW` 消息循环（空闲零定时器、0.0% CPU）。

---

## 2. 本机工具链关键技术适配决策

经对本机 `MinGW-w64 GCC 8.1.0 (x86_64-win32-seh-rev0, rt_v6)` 与 `CMake 4.1.0` 实测探测，锁定以下三项关键底层适配方案：

1. **Win32 原生线程模型锁机制（规避 `win32` 线程模型无 `std::mutex` 限制）**
   - 本机 MinGW 采用 `Thread model: win32`（而非 `posix`），标准库未启用基于 `libwinpthread` 的 `<mutex>`。
   - 架构直接采用 Windows 内核原生轻量读写锁 **`SRWLOCK` (`SrwLock` / `ScopedSrwLock`)**：体积仅 1 个指针（8 字节）、零动态内存分配、无需携带 `libwinpthread-1.dll`。
2. **动态符号解析高分屏 API（兼容 `rt_v6` SDK 头文件与严格 `-Wpedantic`）**
   - `rt_v6` 头文件中未静态声明 Windows 10 1703+ 新增的 `SetProcessDpiAwarenessContext`、`GetDpiForWindow` 及 `shcore.dll!GetDpiForMonitor`。
   - `win32_dpi.cpp` 通过 `GetModuleHandleW(L"user32.dll")` / `LoadLibraryW(L"shcore.dll")` + `GetProcAddress` 动态获取入口，并使用 `std::memcpy` 转换函数指针以完全符合 ISO C++17 与 GCC `-Wall -Wextra -Wpedantic -Werror`（避免 `-Wcast-function-type` 告警）。
3. **静态链接 C/C++ 运行时与段级死代码裁剪**
   - 链接阶段统一启用 `-static-libgcc -static-libstdc++`，并在 Release 模式开启 `-Os -ffunction-sections -fdata-sections -Wl,--gc-sections -s`，确保交付单文件 `LivePin.exe` 不依赖任何外部 MinGW 运行时 DLL，体积控制在 `< 500 KB`，空闲 Working Set `< 10 MB`。
4. **GNU `windres` 空格路径预处理器兼容加固**
   - GNU `windres 2.30` 安装于含空格目录（`C:\Program Files\mingw64\bin`）时，内部 `popen` 调用预处理器未加引号会导致编译 `.rc` 失败。`CMakeLists.txt` 与 `tools/build.ps1` 自动提取编译器 8.3 短路径并注入 `--use-temp-file --preprocessor=<short_gcc>`，确保任意环境一键编译零故障。

