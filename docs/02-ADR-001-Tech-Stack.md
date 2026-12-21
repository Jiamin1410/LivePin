# ADR-001：核心技术栈选型与性能架构评估

- **状态**：Accepted（已采纳）
- **日期**：2026-12-21
- **决策范围**：Project 001 (`LivePin`) 客户端语言、GUI 渲染管线、系统级多媒体/合成接口、离线 AI 推理与构建工具链

---

## 1. 背景与决策约束

Project 001 定位为**高频常驻后台的 Windows 系统级屏幕效率工具**（对标并超越 Snipaste 的动态化与智能化能力），需同时满足：
1. **极低驻留开销与瞬时响应**：7×24 小时驻留后台，内存占用极小、空闲零功耗、按下快捷键需在 10~15ms 内冻结并呈现选区画布。
2. **深度 Windows 底层能力调用**：需直接操控 DWM 桌面窗口管理器缩略图管道、DXGI 显卡桌面复制帧缓冲、Win32 多格式剪贴板内存句柄及 Per-Monitor DPI v2。
3. **离线 AI 与网络扩展能力**：需在本地高效运行离线 OCR 与表格结构模型，并支持异步 HTTPS 调用大模型/翻译接口。
4. **开发者契合度与本机工具链现状**：开发者具备 C 语言基础，认同底层原生架构对性能与功耗的决定性优势；经实测本机环境已具备 `MinGW-w64 (GCC/G++)`、`CMake 4.1.0`、`Git 2.44.0` 及完整的 Windows SDK / DirectX 导入库（`dwmapi`, `d2d1`, `dwrite`, `d3d11`, `dxgi`, `windowscodecs`, `winhttp`）。

---

## 2. 候选技术栈多维对比评估

我们对当前桌面开发领域的四大主流方案进行了客观量化对比：

| 评估维度 | 方案 A：原生 C11/C++17 + Win32/Direct2D (入选 ⭐) | 方案 B：Rust + Tauri / WebView2 | 方案 C：C# (.NET WPF / WinForms) | 方案 D：Electron / Node.js + Python 后端 |
| :--- | :--- | :--- | :--- | :--- |
| **空闲驻留内存** | **8 ~ 15 MB** | 60 ~ 120 MB (含 WebView2 进程) | 45 ~ 85 MB (CLR + WPF 托管堆) | 180 ~ 350 MB (Chromium 多进程) |
| **热键唤起延迟** | **< 10 ms (瞬时)** | 30 ~ 80 ms (IPC + DOM 渲染) | 20 ~ 45 ms (受 GC / JIT 影响) | 80 ~ 250 ms |
| **空闲功耗 / CPU** | **0.0% (纯内核消息挂起)** | 低，但多进程存在IPC开销 | 低，偶发后台 GC 唤醒 | 偏高 (事件循环与渲染进程常驻) |
| **DWM / DXGI 调用** | **零开销直接调用原生 C API / COM** | 需通过 `windows-rs` FFI 桥接 | 需编写大量 `P/Invoke` 与 COM 封送 | 极困难，需额外编译 C++ Addon |
| **GIF 像素级编码速度** | **极致（指针直操 + SIMD 优化）** | 极快 | 中等（需 `unsafe` 指针绕过边界检查） | 慢（需起外部 FFmpeg 子进程） |
| **离线 OCR 集成** | **ONNX Runtime 纯 C API 直连** | `ort` crate 封装 | `Microsoft.ML.OnnxRuntime` NuGet | Python `RapidOCR` 打包体积达数百 MB |
| **安装包体量 (主程序)** | **< 2 MB 单 EXE** | 8 ~ 15 MB (依赖系统 WebView2) | 单文件自包含约 65 ~ 150 MB | 150 ~ 400 MB |
| **本机环境就绪度** | **100% 现成可用 (CMake + MinGW-w64)** | 未安装 `rustc` / `cargo` | 仅装了旧运行时，未安装 .NET SDK | 未安装 Python，Node 难以直接控 DWM |

---

## 3. 核心架构决策

正式决定采用 **方案 A：原生 C++17（采用 C 语言风格的清晰模块边界 + 现代 RAII 资源安全管理）+ Win32 + Direct2D/DirectWrite + DWM/DXGI + ONNX Runtime C API**。

### 3.1 为什么不全部用纯 C89/C99，而是“C 风格架构的精简 C++17”？
1. **COM 接口亲和度**：Windows 底层的 `Direct2D`、`DirectWrite`、`D3D11`、`DXGI`、`WIC` 全部基于微软 COM 接口设计。在精简 C++17 中，使用轻量智能指针（如 `ComPtr`）可自动在作用域结束时调用 `Release()`，彻底杜绝纯 C 手写 `lpVtbl->Release(ptr)` 极易出现的内存/显存句柄泄漏，同时**零运行时性能损耗**（编译为完全相同的机器码）。
2. **对 C 语言背景极度友好**：我们在工程规范中**严禁使用重度模板元编程、异常满天飞或庞杂第三方库**（如 Boost/Qt）。算法核心（如 GIF 色彩量化器、帧间脏矩形计算、LZW 压缩编码、图像缓冲区处理）完全采用**高可读性的纯 C 数据结构与函数实现**；外层仅用精简的类封装窗口生命周期与 RAII 句柄。

### 3.2 各核心模块具体技术选型

1. **构建与质量门禁系统**：
   - **CMake 4.1 + CTest**：标准化跨环境构建，所有核心非 GUI 算法模块（GIF 编码核、表格行列拓扑重建算法、剪贴板报文拼装、配置解析、坐标 DPI 换算）全部剥离为独立静态库，由 `CTest` 进行自动化单元测试验证。

2. **UI 与高分屏绘图层（告别臃肿 GUI 框架）**：
   - **Win32 原生窗口 + Direct2D / DirectWrite 硬件加速绘制**。
   - 行业标杆 **Everything** 与 **Snipaste** 之所以能做到秒开且丝滑，核心就在于不套壳浏览器。Direct2D 直接在显卡上抗锯齿绘制圆角工具栏、呼吸边框、放大镜网格、OCR 选中高亮选区和原地翻译文字图层，体积为 0（Windows 系统自带 DLL），帧率跑满显示器刷新率。

3. **功能一（Live PiP）底层管线**：
   - 首选 **DWM Thumbnail API (`dwmapi.dll`)**：操作系统窗口合成器级纹理映射，真正实现“零 CPU 截图拷贝、60/120Hz 原生同步、后台被遮挡照常刷新”。
   - 辅选 **GDI `PrintWindow` / DXGI 局部采样**：用于应对极少数自定义渲染窗口或“固定屏幕坐标跨窗口监控”模式。

4. **功能二（极速 GIF + 剪贴板直通）底层管线**：
   - 采集层：**DXGI Desktop Duplication (`IDXGIOutputDuplication`)** 显卡帧缓冲直读（并在双显卡笔记本跨 GPU 等边缘场景自动无缝降级至高速 GDI `BitBlt`）。
   - 编码层：**自研纯 C 轻量 GIF 编码引擎**（基于八叉树/Wu 氏高速色彩量化 + 帧间像素差分脏矩形裁剪 + LZW 位流编码），无任何外部重型 FFmpeg 进程依赖。
   - 剪贴板层：单次 `OpenClipboard` 事务同时注入 `CF_HDROP` + `HTML Format` + `image/gif`，打通微信/飞书/QQ/浏览器全生态粘贴。

5. **功能三（活贴纸 OCR + 表格 + 翻译）底层管线**：
   - 离线推理层：**ONNX Runtime C API (`onnxruntime.dll` 动态按需加载)** + **PP-OCRv4 (Det + Rec) & 轻量表格结构识别 ONNX 模型**。
     - **动态懒加载机制 (`LoadLibrary`)**：用户平时只用画中画、普通贴图或录 GIF 时，甚至完全不加载 `onnxruntime.dll` 和模型文件，主程序内存始终保持在 ~10 MB！仅当用户触发 OCR / 表格识别时才毫秒级按需挂载推理会话，空闲超时后可自动卸载回收内存。
   - 网络翻译层：**Windows 原生 `WinHTTP` (`winhttp.dll`)** 异步线程池请求，原生支持系统代理与 TLS 1.2/1.3，无需打包几十 MB 的 OpenSSL/libcurl，对接任意 OpenAI 兼容大模型 API（DeepSeek / GPT / Gemini / 本地 Ollama）或翻译接口。

---

## 4. 潜在风险与缓解策略

| 风险点 | 缓解方案 |
| :--- | :--- |
| **混合显卡笔记本上 DXGI Desktop Duplication 报 `DXGI_ERROR_UNSUPPORTED`** | 架构层抽象统一的 `IScreenCapturer` 接口：启动录制时优先探测 DXGI，若遇到跨显卡受限立即在 < 5ms 内透明回退至内存池复用的 GDI `BitBlt` 采集器，保证 100% 机器可用。 |
| **被监控源窗口最小化 (`IsIconic`) 时 DWM 停止更新窗口表面** | 监听源窗口状态：当检测到源窗口被最小化时，在画中画上优雅保留最后一帧快照并显示半透明微标“源窗口已最小化（双击恢复）”，防止黑屏困惑。 |
| **多显示器不同 DPI 缩放（如主屏 150%、副屏 100%）导致选区坐标偏移** | 应用清单 (`manifest`) 强制声明 `PerMonitorV2` DPI 感知，所有屏幕采集与窗口定位统一使用物理像素坐标系 (`PhysicalPx`)，仅在 Direct2D 控件排版时乘以当前显示器 DPI 缩放因子。 |
