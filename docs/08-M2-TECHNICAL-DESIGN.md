# M2 技术设计说明：任意窗口“局部画中画”置顶 (`Live PiP`) 与框选黑屏根因修复

- **所属里程碑**：M2 (`Live PiP`)
- **关联文档**：[01-PRD](01-PRD.md) · [03-ARCHITECTURE](03-ARCHITECTURE.md) · [05-ROADMAP](05-ROADMAP.md)

---

## 1. M1 框选黑屏缺陷根因与双重加固记录

### 1.1 根因定位
1. **DXGI 静止帧与光标元数据帧陷阱**：首次调用 `IDXGIOutputDuplication::DuplicateOutput` 后若屏幕处于静止状态，Windows 在仅有鼠标移动时会使 `AcquireNextFrame` 返回 `S_OK` 但 `frame_info.LastPresentTime.QuadPart == 0`（MSDN 规范指出此时 `ppDesktopResource` 不含桌面图像，纹理全为 `0x00000000`）；原逻辑未校验 `LastPresentTime != 0`，误将全零黑帧拷入缓存。
2. **隐藏态 `ID2D1HwndRenderTarget` 交换链剔除**：窗口在 `SW_HIDE` 状态下先执行 `EndDraw()` 再以 `SWP_SHOWWINDOW | SWP_NOREDRAW` 显示时，DWM 合成器会因窗口尚处于不可见态而跳过首帧重定向表面提交。

### 1.2 永久修复措施
- 严格校验 `frame_info.LastPresentTime.QuadPart != 0`，并在映射纹理后执行 `8 × 8`（64 采样点）非全黑像素快速校验（`< 0.1 μs`）；一旦处于首次静止桌面或双显卡跨卡黑帧，当帧即刻无缝切换至无 `CAPTUREBLT` 阻塞的 GDI `BitBlt(SRCCOPY)` 兜底。
- 先执行 `SetWindowPos(..., SWP_SHOWWINDOW)` 挂载可见表面，紧接着同步执行 `RenderFrame()` 直出首帧，并在 `CTest` 中新增真实桌面非黑像素断言。

---

## 2. DWM 局部画中画引擎 (`Live PiP`) 核心架构

### 2.1 Windows 10/11 隐形阴影边零误差坐标映射
- Windows 10/11 顶层窗口的 `DwmQueryThumbnailSourceSize` 纹理原点对齐于 **`GetWindowRect(hwndSource)`**（包含左右及底部 ~7px 隐形缩放阴影区），而非 `DWMWA_EXTENDED_FRAME_BOUNDS` 可见框原点。
- `ComputeNormalizedWindowCrop` 以用户框选的物理屏幕矩形相对于 `GetWindowRect(hwndSource)` 计算归一化比例 `(x_ratio, y_ratio, w_ratio, h_ratio)`，再由 `ResolveDwmSourceRectFromNormalized` 乘以实时 `DwmQueryThumbnailSourceSize` 得到精确 `rcSource`：
  - **源窗口平移或被其他全屏窗口完全遮挡**：DWM GPU 合成器自动 `60/120fps` 实时重投，本进程 **0.0% CPU 拷贝**；
  - **源窗口缩放大小**：`WinEventHook` 捕获 `EVENT_OBJECT_LOCATIONCHANGE` 按归一化比例实时自适应更新 `rcSource`。

### 2.2 固定屏幕坐标实时采样回退模式 (`kFixedScreenCapture`)
- 当框选纯桌面无绑定窗口、DWM 缩略图不可用、或用户在右键菜单主动切换至**“固定屏幕坐标监控模式”**时：
  - 窗口自动标记 `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`（即使把画中画拖到被监控区域正上方也绝不会产生“镜中镜”自套娃重影）；
  - 通过轻量 `30 FPS` 按需定时器与 `HALFTONE` 高质量缩放采样指定屏幕物理矩形（切回 DWM 模式或关闭窗口即销毁定时器，恢复 `0.0%` CPU）。

### 2.3 零轮询源窗口生命周期联动与穿透恢复体系
- `PipSessionManager` 仅在存在活跃画中画实例时挂载 `SetWinEventHook`（监听 `EVENT_OBJECT_DESTROY`、`EVENT_SYSTEM_MINIMIZESTART/END`、`EVENT_OBJECT_LOCATIONCHANGE`；关闭全部画中画后立即卸载钩子）：
  - 源窗口最小化：自动隐藏失效缩略图并呈现清晰微标 **“源窗口已最小化（双击恢复）”**；
  - 源窗口关闭：优雅提示 **“源窗口已关闭（Esc/右键关闭）”**；
- 开启 `WS_EX_TRANSPARENT` 鼠标点击穿透后，系统托盘右键菜单动态浮现 **`[解除所有画中画鼠标穿透]`** 与 **`[关闭所有画中画置顶]`**，形成完整闭环交互。
- **逐像素透明桌面宠物与 GPU OSD 悬浮层过滤**：针对桌面宠物（如 WPF `AllowsTransparency` 驱动的 `UpdateLayeredWindow` 全屏透明画布，`WS_EX_LAYERED` 且 `GetLayeredWindowAttributes` 返回 `FALSE`）及 `alpha < 32` 的显卡全屏 OSD（如 `NVIDIA GeForce Overlay`），在 `WindowEnumerator` 预扫描阶段精准剔除，防止其劫持下方真实应用窗口导致画中画投影出全透明灰底；跨多窗口框选（单窗重合度 `< 80%`）则自动无缝降级为固定屏幕坐标监控模式。

