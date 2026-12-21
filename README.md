# Project 001 — LivePin (下一代高性能动态屏幕效率工具)

> **极致轻量 · 原生底层驱动 · 零打断交互**  
> 集 **任意窗口局部画中画 (Live PiP)**、**极速框选录 GIF 直达剪贴板**、**活贴纸截图 (离线 OCR + 表格提取 + 原地翻译)** 于一体的 Windows 原生效率工具。

---

## 核心特性 (MVP Scope)

1. **任意窗口“局部画中画”置顶 (`Live PiP`)**
   - 像 Snipaste 一样快捷键一键框选任意窗口局部，松手即生成 60/120fps 实时刷新的无边框置顶悬浮窗。
   - 基于 Windows 底层 **DWM Thumbnail API**（GPU 桌面合成器直投），原窗口被遮挡依然实时渲染，**空闲/运行 CPU 占用趋近 0%**。
   - 支持滚轮无级缩放、`Ctrl + 滚轮` 透明度调节、一键鼠标穿透、双击唤醒源窗口。

2. **极速“框选录 GIF + 自动进剪贴板” (`Instant GIF`)**
   - 基于 **DXGI Desktop Duplication**（含 GDI 兼容回退）高速采集屏幕局部与鼠标点击波纹。
   - 纯 C 实现的**帧间脏矩形裁剪 (Delta-Rect) + 高速色彩量化与 LZW 编码器**，录完毫秒级生成超小体积高清 GIF。
   - **多格式剪贴板并发写入 (`CF_HDROP` + `HTML Format` + `image/gif`)**，录制结束无需保存对话框，直接在微信、飞书、QQ、钉钉、浏览器、资源管理器中 `Ctrl + V` 即可发送动图。

3. **“活贴纸”截图 (`Live Sticky`: OCR + 表格提取 + 翻译一体)**
   - 贴在屏幕上的不再是死图片，而是由 **Direct2D + DirectWrite** 硬件加速渲染的交互式卡片。
   - **离线高精度 OCR**：通过 **ONNX Runtime C API** 驱动轻量级 PP-OCRv4 离线模型，支持直接在贴纸图片上划选复制任意文字（类 macOS 实况文本体验）。
   - **一键表格提取**：自动识别贴纸内表格行列结构，同时向剪贴板写入 Excel/飞书表格原生 `HTML <table>` / TSV 与 Markdown 表格，粘贴即还原。
   - **原地覆盖翻译**：自动采样文字背景色平滑遮罩原文，并将异步 `WinHTTP` 请求返回的译文自适应字号原位渲染，支持一键切换原文/译文对照。

---

## 技术栈概览

| 层级 | 选型 | 核心理由 |
| :--- | :--- | :--- |
| **核心语言** | **C11 / C++17** (C 风格模块化边界 + RAII) | 极致响应速度 (< 10ms 唤起)、超低驻留内存 (< 15MB)、极低功耗 |
| **构建与测试** | **CMake 4.1 + MinGW-w64 + CTest** | 本机原生就绪，严格开启 `-Wall -Wextra -Werror` 与自动化测试门禁 |
| **窗口与渲染** | **Win32 API + Direct2D + DirectWrite** | 原生高分屏 Per-Monitor DPI v2 支持，零第三方 GUI 框架体积膨胀 |
| **实时画中画** | **DWM Thumbnail API (`dwmapi`)** | 系统级 GPU 纹理合成，0% CPU 拷贝开销 |
| **屏幕采集与 GIF** | **DXGI Desktop Duplication + 纯 C GIF 编码核** | 高帧率低延迟采集，帧间差分大幅压缩办公演示 GIF 体积 |
| **智能识别与网络** | **ONNX Runtime C API + 原生 `WinHTTP`** | 纯 C ABI 调用离线 OCR/表格模型；系统原生 HTTPS 免 OpenSSL 依赖 |

---

## 企业级文档索引

本项目严格遵循企业级软件研发流程（需求评审 → 架构决策 → 模块设计 → 编码与单测门禁 → 集成验收）：

- [01 - 产品需求规格说明书 (PRD)](docs/01-PRD.md)
- [02 - 架构决策记录：技术栈选型评估 (ADR-001)](docs/02-ADR-001-Tech-Stack.md)
- [03 - 系统架构与模块设计说明书 (Architecture)](docs/03-ARCHITECTURE.md)
- [04 - 企业级研发流程与工程规范 (Engineering Standards)](docs/04-ENGINEERING-STANDARDS.md)
- [05 - 里程碑路线图与交付标准 (Roadmap)](docs/05-ROADMAP.md)
- [06 - M0 技术设计说明：工程底座与工具链适配 (M0 Technical Design)](docs/06-M0-TECHNICAL-DESIGN.md)
- [07 - M1 技术设计说明：统一极速智能框选器 (M1 Technical Design)](docs/07-M1-TECHNICAL-DESIGN.md)
- [08 - M2 技术设计说明：DWM 局部画中画引擎与黑屏根因修复 (M2 Technical Design)](docs/08-M2-TECHNICAL-DESIGN.md)
- [Agent 协作与工程上下文规范](AGENTS.md)

---

## 快速构建与自动化测试

```powershell
# 一键编译 Debug + Release 双配置（启用 -Wall -Wextra -Wpedantic -Werror）并运行全部 CTest 单测
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1 -Config All

# 单独运行 CTest 单元测试门禁
powershell -ExecutionPolicy Bypass -File .\tools\test.ps1 -Config Release
```

---

## 目录结构规划

```text
D:\001\
├── AGENTS.md                 # Antigravity 工作区工程上下文与研发铁律
├── CMakeLists.txt            # 顶层 CMake 构建定义 (M0 阶段建立)
├── README.md                 # 项目总览
├── assets/                   # 图标、着色器、离线 ONNX 模型目录
├── docs/                     # 企业级全生命周期工程文档 (PRD / ADR / 架构 / 规范)
├── include/                  # 模块对外公开头文件 (清晰的 C/C++ 接口契约)
├── src/                      # 核心源码目录
│   ├── app/                  # 进程生命周期、系统托盘、全局热键、配置管理
│   ├── platform/             # Win32 / DPI / 多格式剪贴板 / WinHTTP 封装
│   ├── overlay/              # 全局框选器 (窗口智能探测、放大镜、Direct2D 画布)
│   ├── pip/                  # 功能一：DWM 局部画中画置顶模块
│   ├── gif/                  # 功能二：DXGI 录屏 + 纯 C 差分量化 GIF 编码器
│   └── sticky/               # 功能三：活贴纸渲染 + ONNX OCR/表格提取 + 原地翻译
├── tests/                    # CTest 单元测试与集成测试套件
├── third_party/              # 轻量单头文件库与 ONNX Runtime C API 头文件
└── tools/                    # 构建脚本、静态检查与打包发布脚本
```
