# M4 技术设计 — 功能三：「活贴纸」截图 (`Live Sticky`: OCR + 表格提取 + 原地翻译)

> 状态：开发中 · 前置里程碑：`v0.4.2-m3`（Instant GIF 已验收）

## 1. 用户体验闭环

1. 按 `Alt+1`（或 `Ctrl+Shift+A` → 动作栏 `[活贴纸截图]`）框选任意屏幕区域，松手即刻弹出高清无边框 Direct2D 悬浮贴纸（支持拖拽边缘磁吸、滚轮缩放、`Ctrl+滚轮` 透明度、`Ctrl+C` 复制原图或选中文本、`Esc` 关闭、多贴纸并存）。
2. **实况文本（OCR 划选复制）**：后台懒加载离线 OCR（优先动态挂载 `onnxruntime.dll` + `PP-OCRv4`，未安装模型时自动无缝回退至 Windows 10/11 原生离线 `Windows.Media.Ocr` 中英双语引擎，**开箱即用且空闲 0 MB 模型内存**）。识别完成后，鼠标移至文字上自动变为 `I-Beam`，支持直接拖选单词/单行/多行高亮并 `Ctrl+C` 复制，以及一键按段落合并复制全文。
3. **表格结构重建与双格式提取**：结合图像水平/垂直框线投影（有线表）与 OCR 文本框 Y/X 层次区间聚类（无线表），还原二维单元格矩阵（支持跨列推断），一键写入 `HTML Format (<table>)` + `CF_UNICODETEXT (TSV)` 直贴 Excel/WPS/飞书表格，或一键复制标准 Markdown 表格。
4. **原地覆盖翻译**：先聚合视觉段落，再通过异步 `WinHTTP` 请求可配置的 OpenAI 兼容 / DeepSeek / Gemini / 本地 Ollama 接口（全程 UI 零阻塞）。对每个文本块周边环形像素采样中值底色与高对比度前景色，Direct2D 绘制柔和圆角底色遮罩，DirectWrite 二分匹配自适应字号原位渲染译文；**按住空格键**瞬时透视原文，支持展开侧边双语对照抽屉。

## 2. 模块与接口契约

| 层 | 文件 | 职责 |
| --- | --- | --- |
| 纯算法模型 | `include/livepin/core/sticky_model.h`、`src/sticky/sticky_model.cpp` | OCR 文档结构、字符级命中与跨行划选、智能段落合并、背景色/对比色采样 |
| 表格重建核 | `include/livepin/core/table_reconstructor.h`、`src/sticky/table_reconstructor.cpp` | 有线/无线表格行列拓扑聚类、跨列推断、TSV / CF_HTML `<table>` / Markdown 导出 |
| 翻译协议核 | `include/livepin/core/translation_protocol.h`、`src/sticky/translation_protocol.cpp` | OpenAI / Ollama 请求构造、响应解析、HTTP(S) URL 拆分 |
| OCR 引擎层 | `include/livepin/sticky/ocr_engine.h`、`winrt_ocr_engine.cpp`、`onnx_ocr_engine.cpp` | 动态懒加载 `onnxruntime.dll` (`PP-OCRv4`) + 原生 WinRT 离线 OCR 无缝回退 |
| 翻译网络层 | `include/livepin/sticky/translator.h`、`src/sticky/winhttp_translator.cpp` | 异步 `WinHTTP` 客户端（支持 HTTPS 与本地 Ollama HTTP） |
| 剪贴板层 | `include/livepin/sticky/sticky_clipboard.h`、`src/sticky/sticky_clipboard.cpp` | 原图 `CF_DIB`、纯文本 `CF_UNICODETEXT`、表格 `HTML Format` + `TSV` / Markdown |
| 渲染与交互 | `include/livepin/sticky/live_sticky_window.h`、`live_sticky_window.cpp`、`live_sticky_render.cpp` | Direct2D + DirectWrite 贴纸渲染、文本划选高亮、原地翻译遮罩、空格透视、悬浮工具栏 |
| 多实例管理 | `include/livepin/sticky/sticky_session_manager.h`、`src/sticky/sticky_session_manager.cpp` | 多贴纸生命周期、托盘计数联动、空闲 OCR 资源回收 |

## 3. 质量门禁 (DoD)

- `test_sticky_core`：字符级划选边界、中英文智能段落合并、背景中值与对比度采样、5×4 有线/无线表格重建与 TSV/HTML/Markdown 导出、翻译 JSON 协议与 URL 解析 100% 通过。
- `test_sticky_runtime`：真实渲染中英文位图离线 OCR 端到端识别（< 600 ms）、剪贴板原图/文本/表格写入、多贴纸零句柄泄漏验证 100% 通过。
- Debug / Release `-Wall -Wextra -Wpedantic -Werror` 零警告通过；未触发 OCR 时常驻托盘内存 < 15 MB。
