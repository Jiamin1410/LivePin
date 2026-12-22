# LivePin — Windows 原生极致性能动态屏幕效率工具

**LivePin** 是一款使用纯原生 **C11 / C++17 + Win32 / DWM / Direct2D / DXGI / ONNX Runtime** 打造的超轻量级 Windows 桌面效率工具（绿色便携单文件主程序仅 **~500 KB**，常驻托盘空闲内存 **< 2 MB**，空闲 CPU **0.0%**，全面支持 `PerMonitorV2` 高分屏多显示器）。

---

## 核心功能一览

### 1. 任意窗口「局部画中画」置顶 (`Live PiP` · 默认快捷键 `Alt+2`)
- 基于 Windows 底层 **DWM Thumbnail API**（零 CPU 帧拷贝、自动跟随 60/120/165Hz 刷新率），即使源窗口被其他全屏应用遮挡，画中画内容依然实时更新；针对特殊窗口自动回退屏幕区域采样模式。
- **操作方式**：
  - **左键拖动**：自由移动，自动磁吸屏幕边缘。
  - **鼠标滚轮**：25% ～ 400% 无级流畅缩放（`WM_WINDOWPOSCHANGED` 同帧无闪烁同步）。
  - **`Ctrl + 滚轮`**：调节窗口透明度（30% ～ 100%）。
  - **右键菜单 / 点击穿透**：支持开启鼠标穿透（不挡底层操作），随时从托盘一键恢复；支持多画中画同时运行。
  - **左键双击**：立即唤醒并切回源窗口；按 `Esc` 关闭当前画中画。

### 2. 极速「框选录 GIF + 自动进剪贴板」(`Instant GIF` · 默认快捷键 `Alt+3`)
- **DXGI Desktop Duplication** 硬件桌面采集（含高速 GDI `BitBlt` 自动回退）+ 纯 C11 增量 GIF89a 编码核（全等帧合并、帧间脏矩形透明差分、精确调色板 / RGB555 中位切分量化、LZW 编码）。
- **严格体积封顶保障**：默认上限 **25 MB**（可在设置中心自定义 `5 ~ 100 MB`），采用事务式帧提交与自动回滚机制，确保生成文件绝不超出体积阈值。
- **停止即粘贴**：录制结束自动将动图以 `CF_HDROP` + `HTML Format` + `image/gif` 多格式并发写入剪贴板，在微信、飞书、QQ、浏览器中直接 **`Ctrl+V`** 即可发送。
- 支持自隐身呼吸虚线框（`WDA_EXCLUDEFROMCAPTURE`，录不到边框自身）、录制光标与鼠标点击波纹、以及最近 20 个临时动图自动轮转清理。

### 3. 「活贴纸」截图 (`Live Sticky` · 默认快捷键 `Alt+1`)
集 **高清置顶贴纸 + 离线高精度识字 + 表格一键还原 + 原地覆盖翻译** 于一体：
- **双引擎离线 OCR（默认 0 MB 常驻内存）**：
  - **首选 `PP-OCRv4` 深度学习引擎**（按需动态加载 `onnxruntime.dll`，关闭全部贴纸即自动卸载，18 类真实桌面场景实测平均准确率 **98.7%**，涵盖细宋体、深色代码、黄色高亮表单、12px 状态栏、发票税号等）。
  - **内置 Windows 离线 OCR 双语引擎回退**：即使未安装模型包，也能开箱即用，自动完成深色反色、无振铃超分与中英双语融合。
- **底部悬浮工具条（窄图自动折叠为 `⋯` 菜单）**：
  - **文字**：开启实况文本划选，像网页一样直接在截图上拖动选字并 `Ctrl+C` 复制（`Ctrl+A` 全选）。
  - **全文**：智能按段落合并换行并复制全部文字。
  - **Excel / MD**：自动识别有框线与无框线表格拓扑，一键复制为 Excel/飞书原生对齐表格（`HTML <table>` + `TSV`）或标准 Markdown 表格。
  - **翻译 (`T`)**：异步 `WinHTTP` 对接 OpenAI 兼容 / DeepSeek / 本地免 Key Ollama，自动取样底色遮罩并在原文位置自适应字号覆盖译文；**按住空格键 (`Space`)** 可随时透视对比原文。
  - **对照**：展开/收起右侧双语原文对照抽屉。
  - **原图**：复制高清原图到剪贴板。

---

## 快速上手

1. 双击运行 `LivePin.exe`，程序静默常驻右下角系统托盘。
2. 默认全局快捷键（均可在托盘右键 → **「设置中心...」** 自由修改并即时生效）：
   - `Ctrl+Shift+A`：统一智能框选（支持窗口 Z-Order 自动吸附、11×11 放大镜取色、选后一键选功能）
   - `Alt+1`：活贴纸截图（OCR / 表格 / 翻译）
   - `Alt+2`：局部画中画置顶
   - `Alt+3`：极速框选录 GIF
3. **启用 `PP-OCRv4` 高精度离线识别（推荐）**：
   - 若使用的是完整离线版压缩包（含 `models\` 目录），开箱即用无需额外操作。
   - 若使用的是极简便携版，只需执行一次内置脚本自动拉取官方模型（约 26 MB，保存至 `%LOCALAPPDATA%\LivePin\models`）：
     ```powershell
     powershell -ExecutionPolicy Bypass -File .\tools\download_ocr_models.ps1
     ```
4. **配置原地翻译**：
   - 右键托盘图标 → **「设置中心...」** → 在翻译栏一键点击 `OpenAI` / `DeepSeek` / `本地 Ollama` 预设，填入 API Key（本地 Ollama 留空即可），点击 **「保存并应用」** 即刻生效。

---

## 配置文件、日志与崩溃转储

- 配置文件：`%LOCALAPPDATA%\LivePin\config.json`（原子写入，支持图形化设置中心热更新）
- 运行日志：`%LOCALAPPDATA%\LivePin\logs\livepin.log`
- 异常转储：`%LOCALAPPDATA%\LivePin\crashes\LivePin_*.dmp`（动态加载 `dbghelp.dll`，仅在极端异常时生成标准 `MiniDump`）

---

## 从源码构建与测试（开发者）

环境要求：Windows 10/11 x64、CMake 3.24+、MinGW-w64 GCC（C11 / C++17）。

```powershell
# 编译 Debug + Release（-Wall -Wextra -Wpedantic -Werror 零警告）并运行全部 14 项 CTest
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1 -Config All

# 打包绿色便携发布包（dist\LivePin-v1.0.0-win64-portable.zip + SHA256SUMS.txt）
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1 -Version 1.0.0

# 打包内含 PP-OCRv4 模型的一体离线版
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1 -Version 1.0.0 -IncludeOcrModels
```
