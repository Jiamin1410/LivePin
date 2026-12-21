# 系统架构与模块设计说明书 — Project 001 (`LivePin`)

- **文档版本**：v1.0.0
- **关联决策**：[ADR-001 核心技术栈选型](02-ADR-001-Tech-Stack.md)

---

## 1. 总体分层架构

系统严格遵循**高内聚、低耦合、单向依赖**的四层架构，所有核心算法与业务逻辑与 Win32 窗口句柄解耦，确保核心逻辑可独立进行自动化单元测试：

```mermaid
flowchart TD
    subgraph UI["表现与交互层 (Presentation & Overlay Layer)"]
        Tray["TrayController\n(系统托盘与全局热键)"]
        Selector["RegionSelectorOverlay\n(全屏跨屏智能框选器 + 放大镜)"]
        PipWin["LivePipWindow\n(无边框画中画悬浮窗)"]
        GifHud["GifRecorderHud\n(非侵入录制边框与控制胶囊)"]
        StickyWin["LiveStickyWindow\n(活贴纸 Direct2D 交互卡片)"]
    end

    subgraph App["应用编排与服务层 (Application Service Layer)"]
        SessionMgr["PinSessionManager\n(多实例画中画/贴纸生命周期管理)"]
        GifPipeline["GifRecordingPipeline\n(采集-差分量化-剪贴板异步流水线)"]
        VisionSvc["StickyVisionService\n(按需加载 OCR / 表格重建 / 原地翻译编排)"]
        ConfigSvc["ConfigManager\n(JSON/INI 轻量配置与热键绑定)"]
    end

    subgraph Core["纯算法与核心引擎层 (Pure C/C++ Core — 零 GUI 依赖，100% 可单测)"]
        GifCore["gif_encoder_core (纯 C)\n(帧间脏矩形裁剪 + 八叉树/Wu量化 + LZW)"]
        TableCore["table_reconstructor\n(OCR 文本框行列聚类 + HTML/TSV/MD 生成)"]
        DpiMath["dpi_geometry\n(多显示器虚拟桌面物理/逻辑坐标变换)"]
        ColorSampler["inpaint_sampler\n(文本块周边底色采样与对比度前景色计算)"]
    end

    subgraph Hal["系统平台抽象层 (Windows Platform HAL)"]
        DwmHal["DwmThumbnailAdapter\n(dwmapi.dll 合成器绑定)"]
        CaptureHal["IScreenCapturer\n(DXGI Desktop Duplication + GDI 回退)"]
        ClipHal["MultiFormatClipboard\n(CF_HDROP + HTML Format + DIB + Text)"]
        OrtHal["OnnxRuntimeDynamicLoader\n(LoadLibrary 按需挂载 onnxruntime.dll)"]
        HttpHal["WinHttpAsyncClient\n(原生 TLS 异步大模型/翻译客户端)"]
    end

    UI --> App
    App --> Core
    App --> Hal
    Hal --> Core
```

---

## 2. 线程与并发模型 (Threading Model)

为保证 UI 永远保持 60/120fps 丝滑且绝不出现“未响应”，系统严格划分线程职责：

1. **主线程 (UI & Win32 Message Loop Thread)**：
   - 唯一允许创建/销毁 `HWND`、处理全局热键 (`WM_HOTKEY`)、响应鼠标滚轮/拖拽与发起 Direct2D 绘制的线程。
   - **铁律**：主线程单次消息处理耗时严禁超过 **4 ms**；严禁在主线程执行磁盘文件写入、图像量化编码、ONNX 模型推理或网络请求。
2. **屏幕采集与 GIF 增量编码线程 (Capture & Encode Worker)**：
   - 仅在录制 GIF 期间激活。通过高精度多媒体时钟 (`QueryPerformanceCounter` + 可等待定时器) 按目标帧率采样屏幕区域。
   - 采集到的 BGRA 帧通过**无锁环形帧缓冲队列 (SPSC Ring Buffer，预分配内存池，零动态 `malloc` 抖动)** 交给编码子任务实时完成帧间脏矩形计算与 LZW 写入，因此点击“停止”瞬间仅需写入 GIF 尾字节 (`0x3B`) 并置入剪贴板。
3. **后台智能任务线程池 (Vision & Network Async Pool)**：
   - 基于轻量任务队列处理“活贴纸”的离线 OCR 推理、表格拓扑解析及 `WinHTTP` 异步翻译请求。
   - 任务完成后将不可变结果结构体通过自定义消息 (`WM_APP_VISION_READY`) 投递回对应 `LiveStickyWindow` 触发局部重绘。

---

## 3. 三大核心子系统关键技术设计

### 3.1 `pip` 模块 — DWM 局部画中画引擎
- **窗口探测阶段**：框选器激活前，预先枚举当前桌面 `Z-Order` 可见顶层窗口（排除自身遮罩、隐藏工具窗及 DWM 伪窗口 `DWMWA_CLOAKED`），缓存窗口物理矩形树，使鼠标移动时的窗口高亮吸附达到 `O(1)` / 微秒级响应。
- **DWM 投影绑定**：
  - 调用 `DwmRegisterThumbnail(hwndPip, hwndTarget, &hThumb)`。
  - 计算用户框选物理矩形相对于 `hwndTarget` 窗口原点（注意通过 `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)` 修正 Windows 10/11 隐形阴影边框误差！）的精确 `rcSource`。
  - 设置 `DWM_THUMBNAIL_PROPERTIES`（`rcSource`, `rcDestination`, `opacity`, `fSourceClientAreaOnly = FALSE`, `fVisible = TRUE`）。
- **源窗口联动**：通过轻量 `SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE / EVENT_OBJECT_DESTROY)` 监听源窗口关闭或最小化事件，优雅提示而不轮询。

### 3.2 `gif` 模块 — 极速差分 GIF 编码与全兼容剪贴板
- **录制框自隐身**：录制悬浮提示框调用 Windows 10 2004+ 原生 `SetWindowDisplayAffinity(hwndHud, WDA_EXCLUDEFROMCAPTURE)`，并将虚线框向选区外侧偏移 `2px`，从根源上保证录制框本身绝不会污染 GIF 画面。
- **纯 C 差分编码核 (`src/gif/gif_encoder.c`)**：
  1. **帧间全等检测**：使用 64 位步进快速比对当前帧与参考帧像素，若画面未变，直接累加前一帧 `Graphic Control Extension` 的延迟时间（`1/100s` 单位），零字节新增！
  2. **脏矩形裁剪 (Dirty Bounding Box)**：计算出本帧实际发生像素变化的最小包围盒 `(x, y, w, h)`，仅对该局部子图进行色彩量化与 LZW 压缩（例如在静态界面上移动光标或打字时，每帧只需编码几十像素的小方块，体积骤降 70%+）。
  3. **色彩量化**：结合感知加权 RGB 距离的高速中位切分 / Wu 氏量化算法，为 UI 文字边缘保留高对比度调色板槽位，彻底消除模糊毛刺。
- **全生态剪贴板写入 (`MultiFormatClipboard::WriteAnimatedGif`)**：
  - 单次打开剪贴板同时注册并写入：
    - `CF_HDROP` (`DROPFILES` 双空结尾宽字符路径，兼容微信 / 飞书 / QQ / 钉钉 / Explorer)；
    - `RegisterClipboardFormatW(L"HTML Format")`（标准 UTF-8 CF_HTML 头部包裹 `<img src="file:///..." />`）；
    - `RegisterClipboardFormatW(L"image/gif")`（原始 GIF 内存字节流）；
    - 可选首帧 `CF_DIB` 兼容仅支持静态位图的传统画图工具。

### 3.3 `sticky` 模块 — 活贴纸 (OCR + 表格提取 + 原地翻译)
- **按需动态挂载 ONNX Runtime**：
  - 定义 `OrtApi` 函数指针封装层，首次执行 OCR 时通过 `LoadLibraryW(L"onnxruntime.dll")` 加载推理运行时与 `PP-OCRv4` (`det.onnx` + `rec.onnx`) 模型；空闲超过配置时间（如 10 分钟无活贴纸活动）可释放模型会话归还内存。
- **实况文本交互层**：
  - 每个 OCR 识别出的文本框保存归一化旋转矩形、行序索引及字符级宽度估算。
  - 在 Direct2D 渲染管线中：底层绘制原始高清位图 → 中层绘制用户鼠标拖拽命中的半透明蓝色文本选区高亮 → 顶层响应 `Ctrl+C` 拼接选中文本写入剪贴板。
- **表格结构重建算法 (`table_reconstructor`)**：
  - 结合图像水平/垂直形态学投影线检测（有线表）与 OCR 文本框 Y/X 坐标区间层次聚类（无线表），构建二维单元格矩阵 `Cell[row][col]`（支持跨列 `colspan` / 跨行 `rowspan` 推断）。
  - 同时生成标准 `CF_HTML` 表格片段、Tab 分隔 `TSV` 与对齐的 `Markdown` 表格文本。
- **原地覆盖翻译渲染**：
  - **段落智能合并**：先将同一视觉段落内相邻的同行/上下行碎片文本框聚合为完整语义句子再送去翻译，避免逐行破碎机翻导致语序错乱。
  - **背景融合与重排**：对原段落包围盒边缘环形像素求中值底色与文字反差色，用 Direct2D 圆角柔和填充覆盖原外文，调用 `IDWriteTextLayout` 自动二分匹配最佳字号将译文精准排版在原框内。
