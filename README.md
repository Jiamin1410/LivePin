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

### 3. 「截图识字」悬浮贴纸 (`Live Sticky` · 默认快捷键 `Alt+1`)
纯粹、极简、专注做好一件事——**高清置顶贴纸 + 离线高精度划选提取文字**：
- **双引擎离线 OCR（默认 0 MB 常驻内存）**：
  - **首选 `PP-OCRv4` 深度学习引擎**（按需动态加载 `onnxruntime.dll`，关闭全部贴纸即自动卸载，18 类真实桌面场景实测平均准确率 **98.7%**，涵盖细宋体、深色代码、黄色高亮表单、12px 状态栏、发票税号等）。
  - **内置 Windows 离线 OCR 双语引擎回退**：即使未安装模型包，也能开箱即用。
- **极简底部工具条**：
  - **提取文字**：一键离线识字，鼠标移到文字上自动变为光标，像网页一样直接拖动划选文字，按 `Ctrl+C`（或点击选中后出现的 **复制选中** 按钮）即可复制粘贴到任意软件；支持 `Ctrl+A` 全选；再次点击 **退出选字** 恢复拖动。
  - **画框 / 箭头 / 画笔 / 打字**：Snipaste 风格矢量标注工具，激活后自动展开 6 色调色板与 `细 / 中 / 粗` 笔触选择；支持 `Ctrl+Z` / `Ctrl+Y` 撤销与重做，打字标注原生支持中文输入法（`Enter` 确认、`Esc` 取消）。
  - **复制截图**：标注完成后一键将**原图 + 矢量标注**按 1:1 高清分辨率合成写入剪贴板（`Ctrl+C` 亦可），直接粘贴到微信/飞书/文档。
  - **✕**：关闭当前贴纸（也支持双击贴纸或按 `Esc` 快速关闭）。

---

## 快速上手

1. 双击运行 `LivePin.exe`，程序静默常驻右下角系统托盘。
2. 默认全局快捷键（均可在托盘右键 → **「设置中心...」** 自由修改并即时生效）：
   - `Ctrl+Shift+A`：统一智能框选（支持窗口 Z-Order 自动吸附、11×11 放大镜取色、选后一键选功能）
   - `Alt+1`：截图识字（贴纸提取文字）
   - `Alt+2`：局部画中画置顶
   - `Alt+3`：极速框选录 GIF
3. **启用 `PP-OCRv4` 高精度离线识别（推荐）**：
   - 若使用的是完整离线版压缩包（含 `models\` 目录），开箱即用无需额外操作。
   - 若使用的是极简便携版，只需执行一次内置脚本自动拉取官方模型（约 26 MB，保存至 `%LOCALAPPDATA%\LivePin\models`）：
     ```powershell
     powershell -ExecutionPolicy Bypass -File .\tools\download_ocr_models.ps1
     ```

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
