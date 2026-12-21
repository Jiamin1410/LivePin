# M1 技术设计说明：统一极速智能框选器 (Unified High-Speed Region Selector)

- **所属里程碑**：M1 (`Unified High-Speed Region Selector`)
- **关联文档**：[01-PRD](01-PRD.md) · [02-ADR-001](02-ADR-001-Tech-Stack.md) · [03-ARCHITECTURE](03-ARCHITECTURE.md)

---

## 1. 混合高分屏零像素偏移架构 (`1:1 PhysicalPx` Direct2D 渲染坐标)

跨多显示器不同缩放比（如主屏 `150%` + 副屏 `100%` + 4K 屏 `200%`）框选出现坐标错位，根源在于部分工具混用逻辑 DIP 窗口坐标与物理屏幕采样坐标。M1 从底层建立严格的不变量：

1. **全链路物理像素坐标系**：
   - 进程在 `app.manifest` 开启 `PerMonitorV2` 下，`EnumDisplayMonitors`、`GetCursorPos`、`DWMWA_EXTENDED_FRAME_BOUNDS` 及 `BitBlt` 全部工作于统一的虚拟桌面物理像素空间 `(virtual_x, virtual_y, virtual_w, virtual_h)`。
   - `ID2D1HwndRenderTarget` 创建时显式指定 `dpiX = 96.0f, dpiY = 96.0f`，使 Direct2D 画布内 **`1.0f` 绘图单元严格恒等于 `1` 物理像素**，桌面快照纹理上传与裁剪框完全 `1:1` 对齐，实现 **0.00px 物理偏移**。
2. **UI 控件按活跃显示器动态 DPI 缩放**：
   - 十字准星放大镜（`MagnifierLayout`）、8 方向控制锚点（`ComputeResizeHandleRects`）与底部悬浮快捷动作栏（`FloatingToolbarLayout`）通过 `FindMonitorIndexForPoint(cursor_pt)` 实时查询光标所在显示器的 `DpiScaleFactor(dpi_x)` 等比放大控件字号与内边距，兼顾物理像素精准度与高分屏视觉清晰度。

---

## 2. `< 15 ms` 瞬时唤起与零驻留内存膨胀设计

为同时满足 **热键唤起 `< 15 ms`** 与 **反复唤起/取消 100 次零内存/句柄增长**：

1. **工厂常驻、重型表面按需生命周期**：
   - `D2dSharedResources` 缓存轻量 `ID2D1Factory` 与 `IDWriteFactory`，消除冷启动字体枚举耗时；
   - **空闲驻留期不持有任何全屏 DIB 或 GPU RenderTarget 帧缓冲**；
   - 唤起（`Activate`）时在 `< 10 ms` 内顺序执行：
     1. **可见窗口 `Z-Order` 预扫描**（排除 `DWMWA_CLOAKED` 挂起 UWP 伪窗口、最小化窗、透明工具窗及自身句柄，扣除 Windows 10/11 隐形阴影边并提取可见子面板）；
     2. **虚拟桌面顶向下 32-bit BGRA 快照抓取**（采用 `DXGI_FORMAT_B8G8R8A8_UNORM + D2D1_ALPHA_MODE_IGNORE` 直接硬件上传 GPU，无需 CPU 逐像素改写 Alpha 通道，同时保留内存指针供放大镜 `O(1)` 纳秒级取色）；
     3. **置顶无边框 `WS_POPUP` 呈现并直出首帧 Direct2D 画面**。
   - 会话结束（确认动作或 `Esc`/右键取消）时立即调用 `ReleaseSessionGpuAndCpuSurfaces()` 销毁 `ID2D1Bitmap`、`ID2D1HwndRenderTarget` 与 CPU DIB 位图，句柄与显存即时归零。

---

## 3. 核心交互状态机与纯算法解耦 (`livepin_core`)

`SelectorStateMachine` 与所有几何布局函数完全脱离 `<windows.h>` 与 Direct2D 独立编译并由 `CTest` 覆盖：

- **前台遮挡感知 `Z-Order` 窗口命中 (`HitTestTopmostSnapWindow`)**：按顶层窗口从前向后严格判定首个命中的 `root_window_id`，仅允许该前台窗口内部的可见子控件细化吸附矩形，彻底杜绝后台被遮挡小窗口“穿透高亮”的经典缺陷，并自动计算相对于源窗口的局部区域 `window_relative_rect` 直通 M2 `Live PiP`。
- **双入口直达与微调分流**：
  - 统一框选热键（默认 `Ctrl+Shift+A`）：松开鼠标进入 `kAdjusting` 微调态，支持 8 方向控制点拖拽（含反向翻转自动归一化）、选区内部平移、方向键 `1px` 像素级微调，以及底部四按钮动作栏 `[画中画置顶]`、`[极速录 GIF]`、`[活贴纸截图]`、`[取消]`（支持边缘翻转与全屏选区内嵌避障）；
  - 专用功能热键（`Alt+1` 活贴纸 / `Alt+2` 画中画 / `Alt+3` 录 GIF）：松开鼠标即刻一步直达对应功能（按住 `Shift` 松开亦可留停微调态）。

---

## 4. MinGW-w64 x64 Direct2D / DXGI 工程红线记录

1. **禁止调用按值返回结构体的 Direct2D COM 虚函数**（如 `ID2D1RenderTarget::GetPixelSize()` / `GetSize()` / `GetPixelFormat()`）：在 x64 Windows 下 MSVC COM ABI 将隐式返回值缓冲区指针置于 `RDX`（`this` 在 `RCX`），而 MinGW GCC 对 8 字节聚合返回值的调用约定存在差异会导致野指针写崩溃。全仓统一由宿主类显式维护 `rt_width_px_ / rt_height_px_`，仅调用返回 `HRESULT` / `void` 或指针出参的 COM 方法。
2. **禁用 DWM 窗口过渡动画与自捕获剔除**：全屏框选宿主窗显式设置 `DWMWA_TRANSITIONS_FORCEDISABLED = TRUE`（消除 Windows 10/11 全屏弹窗 ~190ms 淡入阻塞）与 `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`，结合 `IDXGIOutputDuplication` 显卡帧缓冲直读（多屏/跨卡自动降级无 `CAPTUREBLT` 高速 `SRCCOPY`）将端到端首帧唤醒压缩至 `< 15 ms`。

