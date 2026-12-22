# M3 技术设计 — 功能二：极速“框选录 GIF + 自动进剪贴板” (`Instant GIF`)

> 状态：开发中 · 前置里程碑：`v0.3.7-m2`（Live PiP 已验收）

## 1. 用户流程

1. `Alt+3`（或统一框选 `Ctrl+Shift+A` → 动作栏 `[极速录 GIF]`）框选区域，松手即开始录制。
2. 选区外侧出现 2px 呼吸虚线边框，选区下方出现迷你控制胶囊（`● 00:04.2  ■ 停止  ✕`）；二者均 `WDA_EXCLUDEFROMCAPTURE`，绝不会被录进画面，且不抢焦点。
3. 结束方式：再次按 `Alt+3` / `Ctrl+Shift+A`、点击胶囊 `■ 停止`、托盘菜单“停止 GIF 录制”，或达到 120 秒上限自动停止；`✕` 取消录制不产出文件。
4. 停止后胶囊原地变为完成提示 `✓ GIF 已存入剪贴板 (642 KB · 4.8s)`，1.8 秒后自动消失；用户直接 `Ctrl+V` 粘贴。

## 2. 模块与接口契约

| 层 | 文件 | 职责 |
| --- | --- | --- |
| 纯 C 编码核 | `include/livepin/gif/gif_encoder.h`、`src/gif/gif_encoder.c`、`gif_quantize.c`、`gif_lzw.c` | 全等帧合并、帧间脏矩形裁剪、未变化像素透明化、精确调色板/中位切分 256 色量化、GIF LZW 编码 |
| 无锁队列 | `include/livepin/gif/frame_ring.h` | 预分配 SPSC 环形帧缓冲（采集线程 → 编码线程，零动态分配） |
| 剪贴板报文（纯逻辑） | `include/livepin/core/clip_payload.h`、`src/gif/clip_payload.cpp` | `DROPFILES`、`CF_HTML`、`file:///` URL、缓存文件命名与滚动淘汰 |
| 采集 HAL | `include/livepin/gif/screen_capturer.h`、`src/gif/screen_capturer.cpp` | `IScreenCapturer`：DXGI Desktop Duplication（单输出内区域）+ GDI `BitBlt` 回退；光标与点击波纹合成 |
| 录制会话 | `include/livepin/gif/gif_recording_session.h`、`src/gif/gif_recording_session.cpp` | 采集线程（高精度可等待定时器）+ 编码线程，停止后封包写文件 |
| 录制 HUD | `include/livepin/gif/gif_recorder_hud.h`、`src/gif/gif_recorder_hud.cpp` | 呼吸边框（逐像素 Alpha 分层窗，中心完全穿透）+ 控制/完成胶囊 |
| 控制器 | `include/livepin/gif/gif_recorder_controller.h`、`src/gif/gif_recorder_controller.cpp`、`src/gif/gif_clipboard.cpp` | 生命周期编排、多格式剪贴板单事务写入、缓存轮转 |

## 3. 关键算法

- **全等帧合并**：新帧与“源画布”（上一帧原始像素）逐像素比较，包围盒为空则不输出，仅延长上一帧显示时长。
- **脏矩形 + 透明化**：仅编码变化包围盒；包围盒内未变化像素写为透明索引（`disposal = 1` 保留上一帧），LZW 对长串相同索引压缩极高。
- **量化**：包围盒内不同颜色 ≤ 255/256 时使用**精确调色板**（界面截图零色差）；否则对 RGB555 直方图做中位切分得到 ≤ 255 色，按箱映射。
- **时间轴**：编码器接收毫秒时间戳，按累计余数换算为 1/100 秒延时，杜绝长录制的时间漂移；最小延时 2cs。
- **LZW**：GIF 变长码（最小码长 ≥ 2），4096 码表满即发 `Clear`；8192 槽线性探测哈希字典。

## 4. 线程模型

```mermaid
flowchart LR
    T["采集线程 (高精度定时器, 15fps)"] -->|"BGRA 帧 + 时间戳"| R["SPSC 环形队列 (6 槽)"]
    R --> E["编码线程 (差分/量化/LZW 增量写入)"]
    E -->|"停止: 写尾字节 + 落盘"| U["UI 线程: 多格式剪贴板 + 完成提示"]
```

队列满时丢弃新帧并计数（不阻塞采集）；停止时编码线程排空队列后封包，通过 `PostMessage` 通知 UI 线程。

## 5. 剪贴板单事务格式

`CF_HDROP`（文件，资源管理器/微信/飞书/QQ）+ `Preferred DropEffect = COPY` + `HTML Format`（`<img src="file:///...">`）+ `image/gif` 与 `GIF`（原始字节流）。缓存目录 `%TEMP%\LivePin\Clips\LivePin_YYYYMMDD_HHMMSS.gif`，仅保留最新 `gif.max_cached_clips` 个。

## 6. 质量门禁 (DoD)

- `test_gif_encoder`：自研测试解码器回放校验——精确色多帧无损往返、全等帧合并与延时累加、脏矩形边界、LZW 码表多次重置无损、>256 色量化误差上限、时间轴无漂移。
- `test_gif_pipeline`：SPSC 队列单/双线程压力、`CF_HTML` 偏移量、`DROPFILES` 布局、文件 URL 编码、缓存淘汰、GDI 采集像素校验。
- Debug/Release `-Werror` 零警告；`CTest` 100% 通过；800×600 区域 6 秒操作停止后 < 300 ms 进入剪贴板。
