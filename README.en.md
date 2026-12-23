# LivePin

[中文](README.md) | [English](README.en.md)

**LivePin** is a lightweight native Windows 10/11 screen productivity utility written in C/C++ on top of Win32, Direct2D, DWM, and DXGI. The Release executable is **539 KB** (**267.5 KB** portable ZIP), consumes **1.96 MB** private memory (**11.66 MB** working set) and **0.0%** CPU while idle in the system tray, with zero Electron or browser runtime dependencies.

It brings three everyday screen workflows into one small tool: **Screenshot (with annotations & offline OCR)**, **Region GIF Recording straight to clipboard**, and **Live Picture-in-Picture (PiP) region pinning**.

Press `Alt + 2` to select the training progress bar in your terminal. Switch back to your editor and watch the pinned progress bar keep moving.

![Training progress updates over the editor as the pinned window is resized](docs/images/demo-pip.gif)

---

## Features & Use Cases

### 1. Screenshot: Pin, Annotate & Offline OCR (`Alt + 1`)

Selecting a region creates a borderless always-on-top sticky window so you can reference, annotate, or copy text from it while working elsewhere.

![Pin an API diagnostic panel, mark an error code and use offline OCR on the screenshot](docs/images/demo-sticky-ocr.gif)

- **Annotations & Privacy Redaction**: Rectangle, tapered arrow, freehand brush, inline text (with native IME support), **mosaic pixelation**, and **opaque redaction bars**, paired with 6 colors, 3 stroke/block presets, `Ctrl + Z` / `Ctrl + Y` undo/redo, automatic redaction sync to in-memory history and OCR input, and fail-closed irreversible pixel baking on copy/save (never falls back to unredacted raw pixels).
- **Offline Text Extraction**: Click the OCR icon to highlight and copy text directly on the screenshot. Uses lazy-loaded local `PP-OCRv4` models via ONNX Runtime when installed (unloaded automatically when sticky windows close), and falls back to built-in Windows Offline OCR otherwise. **No images are ever uploaded.**
- **Clean Interaction**: Press `Ctrl + C` to copy or `Ctrl + S` to save PNG directly from selection, or pin as a sticky card with flicker-free scroll-wheel zoom, `Ctrl + wheel` opacity, edge snapping, and auto-dimming toolbar on mouse leave. `Ctrl + C` copies selected text or the baked annotated image; `Ctrl + S` saves annotated PNG.
- **In-Memory Recent Captures**: Keeps up to 10 recent captures (`32 MB` default memory budget, always retaining at least the latest capture) strictly in RAM (**never written to disk, wiped on exit**, toggleable in Settings) with a lightweight on-demand thumbnail window and 1-click tray restore.

**Common use cases**:
- Grabbing error messages, account numbers, shipping details, or PDF snippets and copying text straight out of the image.
- Marking up UI bugs with boxes, arrows, and short notes, then pressing `Ctrl + C` to paste directly into Slack, Teams, WeChat, or Feishu.
- Pinning a reference chart or verification code on screen while typing in another window.

---

### 2. Instant GIF to Clipboard (`Alt + 3`)

Select any area on screen to record a short GIF; when you stop, it is written directly to the clipboard so you can paste without hunting for files.

![Record a settings toggle and a Deploy button click, then stop to create a GIF](docs/images/demo-gif.gif)

- **Stop & Paste**: Copies both file (`CF_HDROP`) and image formats to the clipboard so `Ctrl + V` works directly in chat apps, browsers, and issue trackers.
- **Clean Capture**: The dashed recording border excludes itself from capture (`WDA_EXCLUDEFROMCAPTURE`); cursor and click ripples are optional.
- **Size Safety**: Built-in pure C dirty-rectangle GIF encoder enforces a configurable file size cap (default `25 MB`, adjustable from `5` to `100 MB` in Settings) and rotates temporary clips automatically.

**Common use cases**:
- Recording a 5–10 second bug reproduction clip and pasting it straight into a GitHub issue or team chat.
- Showing a quick UI workflow or animation without recording a full video and converting it manually.

---

### 3. Live Region PiP (`Alt + 2`)

Pin a live region of any window on top of your desktop. Even when other fullscreen applications cover the source window, the pinned region continues updating smoothly.

- **Low-Overhead Hardware Projection**: Powered by the Windows DWM Thumbnail API with near-zero CPU usage.
- **Clean Floating Workflow**: Drag with edge snapping, scroll wheel to resize, `Ctrl + wheel` for opacity, double-click / `Enter` / `Space` to raise the source window, `Ctrl + C` to copy the current frame, `E` to convert into an interactive sticky card (annotations & offline OCR), `Esc` to close, and global **`Alt + 4`** to hide/restore all pinned windows.
- **Smart Watch Alerts**: Right-click to enable **Alert on Change** (serial output, logs, dashboard spikes) or **Alert on Idle** (build/download completion); runs on a non-blocking background worker with downsampled diffing and hung-window isolation, notifying via amber border pulses and tray toast without stealing focus.
- **Note**: Live PiP tracks a target **window**, not a hidden background browser tab. To keep a browser page or video updating underneath other apps, drag that tab into its own window (without minimizing it).

**Common use cases**:
- Watching a terminal build log, model training output, or download progress bar in the corner while working fullscreen.
- Cropping a live dashboard metric, stock ticker, or countdown timer without the surrounding browser chrome.
- Pinning a shared meeting slide or tutorial section while taking notes or coding.

---

### 4. Recover a Recent Screenshot

Closed a sticky window too soon? Right-click the LivePin tray icon and open **Recent Captures**. Click a thumbnail to preview it, then copy, pin or save the image.

![Browse recent captures, open a larger preview and copy a screenshot](docs/images/demo-history.gif)

---

## Download & Getting Started

### Option 1: Portable Release (Recommended)

Download a portable archive from the [Releases](https://github.com/YH10086/LivePin/releases) page, extract it anywhere, and run `LivePin.exe` — no installer required:

- `LivePin-vX.Y.Z-win64-full-ocr.zip` (~18 MB): Bundles `PP-OCRv4` offline models and `onnxruntime.dll` for high-accuracy offline OCR out of the box.
- `LivePin-vX.Y.Z-win64-portable.zip` (~268 KB): Main executable only; uses Windows built-in Offline OCR by default. To add `PP-OCRv4` later, run the included script once:
  ```powershell
  powershell -ExecutionPolicy Bypass -File .\tools\download_ocr_models.ps1
  ```

### Default Shortcuts

After launching `LivePin.exe`, it sits quietly in the system tray. Right-click the tray icon and open **Settings** to customize hotkeys, GIF FPS/size limit, launch at Windows startup, and PiP defaults — changes apply immediately.

| Shortcut | Action | Description |
| :--- | :--- | :--- |
| `Ctrl + Shift + A` | Region Selector | Auto-snaps to visible windows; 1-click PiP, GIF, Pin, Save (`Ctrl+S`), Copy (`Ctrl+C`), or press `C` to pick pixel HEX |
| `Alt + 1` | Screenshot | Pin the selected region for annotation and offline text extraction |
| `Alt + 2` | Live PiP | Pin a live region of a window on top |
| `Alt + 3` | Record GIF | Record a region and copy the resulting GIF to the clipboard |
| `Alt + 4` | Hide / Restore Pinned | Temporarily hide or restore all active PiP and sticky windows |
| `Esc` | Cancel / Close | Exit selection, leave annotation mode, or close the active pinned window |

### Data & Logs

- Config: `%LOCALAPPDATA%\LivePin\config.json`
- Offline OCR models: `%LOCALAPPDATA%\LivePin\models\` (or `models\` next to `LivePin.exe` for portable deployments)
- Logs & crash dumps: `%LOCALAPPDATA%\LivePin\logs\` and `%LOCALAPPDATA%\LivePin\crashes\`

---

## Building from Source (Developers)

Requirements: Windows 10/11 x64, CMake 3.24+, MinGW-w64 GCC (C11 / C++17).

```powershell
# Build Debug & Release (zero-warning gate) and run all 14 CTest suites
powershell -ExecutionPolicy Bypass -File .\tools\build.ps1 -Config All

# Create portable ZIP (auto-reads version from CMakeLists.txt, output in dist\)
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1

# Create full offline ZIP with bundled PP-OCRv4 models
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1 -IncludeOcrModels

# Run reproducible local performance benchmark (memory / CPU / wakeup / OCR)
powershell -ExecutionPolicy Bypass -File .\tools\benchmark.ps1
```

---

## Measured Performance (Reproducible via `tools/benchmark.ps1`)

| Metric | Measured (Windows 11 x64 Release) |
| :--- | :--- |
| Release Executable | `539 KB` (`267.5 KB` portable ZIP) |
| Tray Idle Memory | `1.96 MB` Private / `11.66 MB` Working Set |
| Tray Idle CPU | `0.0%` (blocking kernel event loop, zero polling) |
| Automated Quality Gate | `14 / 14` CTest suites passing, `-Wall -Wextra -Wpedantic -Werror` zero warnings |
| Offline OCR (18-scenario suite) | `98.6%` avg accuracy (`~101 ms` avg, auto-unloaded when stickies close) |

---

## License & Changelog

- License: **MIT + NO CLAUDE License ([MITNC-1.0](LICENSE))** (`SPDX-License-Identifier: LicenseRef-MITNC-1.0`)
- See [CHANGELOG.md](CHANGELOG.md) for the full release history.
