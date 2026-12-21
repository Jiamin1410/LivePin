---
description: Project 001 (LivePin) 企业级研发规范、架构契约与跨会话上下文基线
---

# Project 001 (`LivePin`) — Agent Engineering Rules & Context

欢迎进入 **Project 001 (`LivePin`)** 工作区（`D:\001`）。本文件由架构立项阶段自动注入，任何在此工作区启动的对话必须首先阅读并严格遵守本规范。

## 1. 项目定位与已锁定的首期三大核心功能

我们正在打造一款超越 Snipaste 的 **Windows 原生底层高性能动态屏幕效率工具 (`LivePin`)**，首期严格聚焦并交付以下三大核心功能（详见 `docs/01-PRD.md`）：
1. **任意窗口“局部画中画”置顶 (`Live PiP`)**：基于 Windows `DWM Thumbnail API`（辅以固定坐标屏幕采样模式）实现零 CPU 拷贝、60/120fps 实时刷新、遮挡仍可见、支持滚轮缩放/透明度/鼠标穿透/双击唤醒源窗口的无边框局部置顶窗。
2. **极速“框选录 GIF + 自动进剪贴板” (`Instant GIF`)**：基于 `DXGI Desktop Duplication`（含 GDI 兼容回退）+ 纯 C 帧间脏矩形差分色彩量化 LZW 编码器，停止录制即刻以多格式（`CF_HDROP` + `HTML Format` + `image/gif`）写入剪贴板，在微信/飞书/QQ/网页直接 `Ctrl+V` 即可粘贴动图。
3. **“活贴纸”截图 (`Live Sticky`：OCR + 表格提取 + 翻译一体)**：基于 `Direct2D + DirectWrite` 渲染交互式悬浮贴纸，按需懒加载 `ONNX Runtime C API` 运行离线 `PP-OCRv4` 模型，支持在图片上直接鼠标划选复制文字、一键提取表格为 Excel(`HTML/TSV`)/Markdown、以及异步 `WinHTTP` 调用大模型/翻译接口实现原图背景融合的原地覆盖翻译。

## 2. 已锁定的技术栈与本机工具链环境 (详见 `docs/02-ADR-001-Tech-Stack.md`)

- **开发语言**：原生 **C11 / C++17**（核心算法模块如 GIF 编码核采用高可读纯 C 风格；系统层使用精简 C++17 RAII 封装 Win32/COM 句柄，严禁引入臃肿 GUI 框架如 Electron/Qt，严禁滥用复杂模板元编程与跨边界异常）。
- **本机已就绪构建链**：
  - CMake：`C:\Program Files\CMake\bin\cmake.exe` (v4.1.0)
  - 编译器与构建器：`C:\Program Files\mingw64\bin\gcc.exe`、`g++.exe`、`mingw32-make.exe`、`windres.exe`
  - 版本控制：`git` (v2.44.0)
  - 注意：执行构建脚本时，若当前 PowerShell 会话 `PATH` 未包含上述目录，请在脚本内显式探测或前置加入 `C:\Program Files\mingw64\bin` 与 `C:\Program Files\CMake\bin`。
- **性能红线**：常驻托盘空闲内存 **< 15 MB**，空闲 CPU **0.0%**，热键唤起 **< 15 ms**，全面开启 `PerMonitorV2` 高分屏感知。

## 3. 企业级研发流程铁律 (详见 `docs/04-ENGINEERING-STANDARDS.md`)

1. **阶段门禁推进 (Stage-Gate)**：严格按 `docs/05-ROADMAP.md` 中的 **M0 → M1 → M2 → M3 → M4 → M5** 顺序渐进交付。每开始一个里程碑前先明确接口设计（`include/`），每完成一个里程碑必须汇报测试结果与验收指标。
2. **零警告编译 + 自动化测试门禁**：
   - CMake 必须启用 `-Wall -Wextra -Wpedantic`，保持 **0 Error, 0 Warning**。
   - 所有纯算法与核心逻辑（DPI 几何换算、配置读写、GIF 差分量化与 LZW 编码、表格行列聚类重建、剪贴板报文构建等）必须编写 `CTest` 单元测试并 **100% 通过**。
3. **资源零泄漏**：所有 Win32 / GDI / DWM / DirectX COM / WinHTTP 句柄必须具备确定性 RAII 释放保障，严禁任何句柄或内存泄漏。
4. **规范化 Git 提交**：保持原子化、清晰的 Conventional Commits 提交记录，里程碑验收通过后打对应标签。

## 4. 新会话启动指引

当用户在 `D:\001` 开启新对话后，请先快速查阅 `docs/05-ROADMAP.md` 与 `git log` 确认当前所处里程碑进度（初始状态为：**立项与架构文档基线已完成，准备启动 `M0：工程基建、构建管线与单测底座`**），向用户汇报当前状态并按企业级流程推进下一阶段。
