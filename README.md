# LivePin

[中文](README.md) | [English](README.en.md)

**LivePin** 是一款面向 Windows 10/11 的轻量级屏幕效率工具，使用原生 C/C++ 与系统底层接口（Win32、Direct2D、DWM、DXGI）编写。Release 主程序体积 **539 KB**（便携压缩包 **267.5 KB**），常驻系统托盘空闲私有内存 **1.96 MB**（工作集 **11.66 MB**），空闲 CPU **0.0%**，不依赖 Electron 或浏览器内核。

它把日常高频的三个屏幕动作整合在一起：**截图（带标注与离线识字）**、**框选录 GIF 并自动进剪贴板**、**局部窗口画中画置顶**。

![LivePin Overview](docs/images/hero-overview.png)

---

## 核心功能与典型场景

### 1. 截图：置顶贴纸、标注与离线提取文字（`Alt + 1`）

框选区域后会生成一个无边框置顶贴纸窗，方便一边对照一边操作。

![Screenshot, Annotation and Offline OCR](docs/images/feature-screenshot.png)

- **常用标注与隐私打码**：支持画框、箭头、画笔、打字（支持中文输入法）、**马赛克**与**纯色遮挡**，提供 6 种常用颜色与 3 档粗细/块度，支持 `Ctrl + Z` / `Ctrl + Y` 撤销与重做；打码后自动同步脱敏至内存历史与离线 OCR 输入，复制或保存时不可逆烘焙进图像（合成异常时严格取消导出，绝不回退泄露原图）。
- **离线提取文字**：点击工具栏第一个识字图标，即可像网页一样直接在截图上划选并复制文字。默认优先加载本地 `PP-OCRv4` 离线模型（仅在点击识字时按需加载，关闭贴纸自动释放内存），未安装模型时自动回退至 Windows 系统自带离线 OCR，**全程本地运行，不上传图片**。
- **便捷交互**：框选界面可直接按 `Ctrl + C` 复制选区或 `Ctrl + S` 保存 PNG，也可置顶为贴纸；贴纸支持滚轮无闪烁缩放、`Ctrl + 滚轮` 调透明度、边缘自动吸附与鼠标移出工具栏自动淡化。`Ctrl + C` 在选中文字时复制文字，未选文字时复制合成标注后的截图；`Ctrl + S` 导出带标注 PNG。
- **纯内存最近截图恢复**：自动在内存中保留最近 10 张截图（默认内存预算 `32 MB`，超大截图至少保留最新一张；**绝不落盘，退出即清空**，可在设置中心一键关闭），右键托盘即可一键恢复刚关闭的贴纸或打开轻量缩略图浮窗重新复制/置顶/保存。

**典型场景**：
- 截下报错日志、银行卡号、收件信息或 PDF 段落，直接划选复制文字粘贴到别处。
- 给同事指出界面问题：截完图画框、拉箭头、写上说明，按 `Ctrl + C` 直接发到微信或飞书。
- 把参考图、设计稿或验证码贴在屏幕一角，边看边写文档。

---

### 2. 框选录 GIF：停止即进剪贴板（`Alt + 3`）

框选任意屏幕区域即可录制动图，录制结束后自动写入剪贴板，无需手动找文件上传。

![Instant GIF to Clipboard](docs/images/feature-gif.png)

- **即录即贴**：停止录制后同时以文件与图像格式写入剪贴板，在微信、飞书、QQ、浏览器或文档中直接 `Ctrl + V` 即可发送。
- **干净无干扰**：录制虚线框开启了防捕获属性，不会出现在最终动图中；可选录制光标与点击波纹。
- **体积可控**：内置纯 C 帧间差分压缩编码器，默认限制单文件不超过 `25 MB`（可在设置中心调整为 `5 ~ 100 MB`），并自动轮转清理本地临时缓存。

**典型场景**：
- 提 Bug 或写操作教程时，录一段 5～10 秒的操作演示，直接 `Ctrl + V` 贴进工单或聊天窗口。
- 在群里快速展示动画效果或交互流程，省去录屏、转码、找文件再发送的步骤。

---

### 3. 局部画中画置顶（`Alt + 2`）

把某个窗口的局部区域实时投影为一个置顶小窗，即使源窗口被其他全屏应用遮挡，画面依然实时刷新。

![Live PiP Window](docs/images/feature-pip.png)

- **低占用实时同步**：基于 Windows DWM 硬件缩略图投影，几乎不占用 CPU。
- **灵活悬浮与防遮挡**：支持滚轮缩放、`Ctrl + 滚轮` 调透明度、**悬停恢复不透明（平时 35% 不挡代码，悬停秒变清晰）**、鼠标穿透、双击唤醒源窗口，以及全局 **`Alt + 4`** 一键临时隐藏/恢复全部画中画与贴纸。
- **冻结与直出**：聚焦画中画按 **`P`** 一键冻结/恢复实时画面，按 **`Ctrl + C`** 复制当前帧，按 **`E`** 一键转为可标注/打码/离线识字的静态贴纸。
- **区域变化提醒（Smart Watch）**：右键可开启「画面变化时提醒（盯串口/日志/告警）」或「滚动停止后提醒（盯编译/下载完成）」，采用独立后台线程降采样与无响应窗口超时隔离（不阻塞 UI），触发时边框琥珀金脉冲闪烁并弹出托盘轻提示，绝不抢占当前键盘焦点。
- **说明**：画中画跟踪的是目标**窗口**而非浏览器后台标签页；如需盯浏览器内的某个网页或视频，将该标签页拖成独立窗口（不要最小化）再用其他窗口覆盖即可持续刷新。

**典型场景**：
- 盯终端编译输出、模型训练日志或大文件下载进度条，同时全屏处理其他工作。
- 只裁切监控仪表盘、股票/汇率数字或倒计时的一小块置顶，裁掉周围无关界面。
- 会议共享屏幕或网课窗口局部置顶，方便边看边记笔记。

---

## 下载与使用

### 方式一：下载绿色便携版（推荐）

前往本仓库的 [Releases](https://github.com/YH10086/LivePin/releases) 页面（或使用本地打包产物），提供两种压缩包，解压即可直接运行，无需安装：

- `LivePin-vX.Y.Z-win64-full-ocr.zip`（约 18 MB）：已包含 `PP-OCRv4` 离线模型与 `onnxruntime.dll`，解压双击 `LivePin.exe` 即可获得完整的高精度离线识字体验。
- `LivePin-vX.Y.Z-win64-portable.zip`（约 268 KB）：仅含主程序，默认使用 Windows 自带离线 OCR；如需升级至 `PP-OCRv4`，在解压目录运行一次随包附带的下载脚本即可：
  ```powershell
  powershell -ExecutionPolicy Bypass -File .\tools\download_ocr_models.ps1
  ```

### 默认快捷键

双击运行 `LivePin.exe` 后，程序静默常驻在右下角系统托盘。右键托盘图标可打开 **「设置中心」** 自定义快捷键、GIF 帧率/体积上限、开机自启与画中画默认参数，保存后立即生效。

| 默认快捷键 | 功能 | 说明 |
| :--- | :--- | :--- |
| `Ctrl + Shift + A` | 智能框选 | 悬停自动吸附窗口，框选后一键选择「画中画 / 录 GIF / 置顶 / 保存 / 复制」（`Ctrl+C` 复制、`Ctrl+S` 保存、`C` 取色） |
| `Alt + 1` | 截图 | 框选后直接生成置顶贴纸，支持标注与离线提取文字 |
| `Alt + 2` | 局部画中画 | 框选窗口局部并实时置顶显示 |
| `Alt + 3` | 录 GIF | 框选区域录制动图，停止后自动写入剪贴板 |
| `Alt + 4` | 隐藏 / 恢复置顶窗 | 一键临时隐藏或原位恢复全部画中画与贴纸（防挡视线） |
| `Esc` | 退出 / 关闭 | 取消框选、退出标注模式或关闭当前置顶窗 |

### 数据与日志位置

- 配置文件：`%LOCALAPPDATA%\LivePin\config.json`
- 离线 OCR 模型：`%LOCALAPPDATA%\LivePin\models\`（便携版优先读取程序同级 `models\` 目录）
- 运行日志与崩溃转储：`%LOCALAPPDATA%\LivePin\logs\` 与 `%LOCALAPPDATA%\LivePin\crashes\`

---

## 从源码构建（开发者）

构建环境：Windows 10/11 x64、CMake 3.24+、MinGW-w64 GCC（C11 / C++17）。

```powershell
# 编译 Debug 与 Release（零警告门禁）并运行全部 14 项 CTest 自动化测试
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1 -Config All

# 打包极简便携版（自动读取 CMakeLists.txt 版本号，输出至 dist\）
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1

# 打包内置 PP-OCRv4 离线模型的完整版
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1 -IncludeOcrModels

# 在本机一键复现实测性能基准（内存 / CPU / 唤起延迟 / OCR 准确率）
powershell -ExecutionPolicy Bypass -File .\tools\benchmark.ps1
```

---

## 实测性能指标（可通过 `tools/benchmark.ps1` 复现）

| 指标 | 实测结果（Windows 11 x64 Release） |
| :--- | :--- |
| 主程序体积 | `539 KB`（便携 ZIP `267.5 KB`） |
| 托盘空闲内存 | 私有提交 `1.96 MB` / 工作集 `11.66 MB` |
| 托盘空闲 CPU | `0.0%`（纯阻塞内核事件循环，零轮询） |
| 自动化测试门禁 | `14 / 14` CTest 套件全通过，`-Wall -Wextra -Wpedantic -Werror` 零警告 |
| 离线 OCR（PP-OCRv4 18 场景） | 平均准确率 `98.6%`（单次约 `101 ms`，关闭贴纸自动释放内存） |

---

## 开源许可与更新记录

- 许可证：**MIT + NO CLAUDE License ([MITNC-1.0](LICENSE))**（`SPDX-License-Identifier: LicenseRef-MITNC-1.0`）
- 更新记录详见 [CHANGELOG.md](CHANGELOG.md)。
