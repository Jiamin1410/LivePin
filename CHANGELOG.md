# Changelog — LivePin

All notable changes to **Project 001 (`LivePin`)** are documented in this file.

---

## [1.7.4] — 2026-12-25 (Auto-Hide Sticky Toolbar with Zero-Jump Hover Reveal)

### Changed
- **Auto-Hide Sticky Toolbar (`LiveStickyWindow`)**: newly pinned screenshots now display the toolbar briefly for immediate follow-up actions, then automatically collapse into a pure borderless screenshot card after 2.5 seconds of inactivity (both post-capture and while resting motionless over the image) with zero image-position jump (`ComputeAnchoredStickyPlacement`).
- **Smart Hover Re-Reveal & Edge Flip**: moving the cursor onto or across the pinned image immediately re-expands the toolbar outside the image—automatically flipping above the image when near the bottom taskbar—while pausing auto-hide whenever hovering a toolbar button or actively using annotation / OCR / text-edit modes, and collapsing quickly (180 ms grace delay) on mouse leave with same-pixel post-resize bounce suppression.

---

## [1.7.3] — 2026-12-23 (Windows 10 Cross-Window PiP Anti-Recursion & Zero-Flicker Zoom)

### Fixed
- **Windows 10 Fallback PiP Self-Capture Recursion**: fixed an infinite hall-of-mirrors feedback loop on Windows 10 (including 22H2 / 19045) when a Live PiP selection spans multiple windows and falls back to `kFixedScreenCapture`. Now verifies `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)` before and after `ShowWindow` (and across opacity / Boss Key transitions), runs a 3-tick runtime pixel border self-capture probe (`DetectSelfBorderInCapturedFrame`), automatically downgrades from `UpdateLayeredWindow` to a standard double-buffered `WM_PAINT` surface on OS/driver conflicts, and falls back to non-overlapping placement (`ComputeNonOverlappingPipBounds`) + overlap anti-recursion gating if OS exclusion is unavailable.
- **Flicker-Free Cross-Window PiP Wheel Zoom**: pre-renders scaled fallback frames before `DwmFlush()` for both atomic `UpdateLayeredWindow` commits and inline `WM_WINDOWPOSCHANGED` `BitBlt` commits on non-ULW fallback surfaces.
- **Occlusion-Aware Window Target Matching**: improved custom-drag target window binding (`FindBestWindowForSelectionRect`) to pick the top-level window with the largest unoccluded visible overlap inside the selection rectangle rather than a single center point, preventing unintended fallback when a selection mostly belongs to one window.

---

## [1.7.2] — 2026-12-23 (Frozen Screenshot Capture, Static Portable Runtime & Full-OCR Release Bundle)

### Added
- **Live Chinese / English UI Language Switching**: instant in-place i18n switching across tray, selector overlay, sticky toolbar, PiP, GIF HUD, settings, and recent captures.
- **Crash/Hang Diagnostic Report Writer & UI Hang Watchdog**: automatic crash/freeze diagnostics and one-click tray export.
- **Re-Editable Text Annotations**: double-click existing text annotations on `LiveStickyWindow` to edit in place.
- **Automated Full-OCR Release Packaging in CI**: GitHub Releases now ship both `LivePin-v1.7.2-win64-portable.zip` and `LivePin-v1.7.2-win64-full-ocr.zip` (with bundled PP-OCRv4 models & `onnxruntime.dll`) alongside a unified `SHA256SUMS.txt`.

### Fixed
- **Frozen Screenshot WYSIWYG Parity**: static screenshot actions (`LiveSticky`, `CopyImage`, `SaveImage`) now crop pixels directly from the frozen `DesktopSnapshot` captured at hotkey press rather than re-capturing the live desktop on confirm, preserving transient popups/flashes even if they disappear while dragging.
- **Portable Zero-External-DLL Linkage**: added `-static` to MinGW linker options so `libwinpthread`, `libgcc`, and `libstdc++` are statically linked into `LivePin.exe` (resolving missing `libwinpthread-1.dll` errors on clean Windows systems), enforced by an automated `objdump` import gate in CI and `tools/package.ps1`.

---

## [1.7.1] — 2026-12-22 (Privacy Redaction Hardening, Async Smart Watch & CI Gate Fixes)

### Fixed
- **Privacy Redaction Fail-Closed Export, OCR Masking & History Sync**:
  - `LiveStickyWindow::BakeAnnotatedImageBgra` now fails closed whenever annotations exist and Direct2D baking is unavailable or fails — never falling back to raw unredacted pixels — and shows an explicit cancellation status banner on Copy/Save.
  - Applying, undoing, redoing, or clearing privacy annotations (`kMosaic` / `kRedact`) immediately invalidates cached/in-flight OCR state and synchronizes the masked pixels into `RecentCaptureStore::UpdatePixelsById` so restoring from history never re-exposes redacted content; OCR inference also masks privacy regions before recognizing text.
- **Non-Blocking Async Smart Watch Worker**: moved `LivePipWindow` Smart Watch `PrintWindow` capture off the UI thread onto a detached-safe `std::shared_ptr<WatchWorkerState>` background thread with `IsHungAppWindow` / `SendMessageTimeoutW` hung-window isolation, reusable worker GDI DIB buffers, in-flight pile-up guard, staggered initial timers across multiple watch windows, and 128px downsampled diffing (`DownsampleBgraSubRect`).
- **Modal Save Dialog Lifetime Safety**: `Application::HandleRecentCaptureAction` now snapshots owned image data before invoking modal `GetSaveFileNameW`, preventing dangling vector-element pointers if history mutates during the dialog; `LiveStickyWindow::SaveAnnotatedImageToPngFile` guards post-dialog status updates with a lifetime token.
- **CI Zero-Warning Gate & Benchmark Script**: enabled `-DLIVEPIN_WARNINGS_AS_ERRORS=ON` and CTest label-based `core` verification (`ctest -L core`) in `.github/workflows/ci-release.yml`, fixed the OCR summary regex in `tools/benchmark.ps1` (`=== Summary: ... ===`), and clarified the `32 MB` recent-captures memory budget wording in both READMEs.

---

## [1.7.0] — 2026-12-22 (Open-Source Release Engineering, CI/CD, Benchmark & Lightbox Preview)

### Added
- **MITNC-1.0 License**: added [LICENSE](LICENSE) (`MIT + NO CLAUDE License / LicenseRef-MITNC-1.0`) and bundled it into portable release packages.
- **GitHub Actions CI & Automated Release**: added `.github/workflows/ci-release.yml` for clean Windows x64 zero-warning MinGW builds, headless core CTest verification, portable ZIP packaging, and automated GitHub Releases on `v*` tags.
- **Community Templates**: added GitHub Bug Report, Feature Request, and Pull Request templates under `.github/`.
- **Reproducible Performance Benchmark (`tools/benchmark.ps1`)**: measures real executable size (`529.5 KB`), idle memory (`1.96 MB` private / `11.69 MB` working set), idle CPU (`0.0%`), selector wakeup telemetry, and OCR accuracy; published verified figures in Chinese & English READMEs.
- **Recent Captures Lightbox Zoom**: clicking any thumbnail in `RecentCapturesWindow` opens a dark-slate zoomed preview (up to 2.5× for small captures) with `←`/`→` or scroll-wheel browsing and 1-click Copy / Pin / Save PNG.

---

## [1.6.0] — 2026-12-22 (In-Memory Recent Captures & On-Demand Thumbnail Recovery)

### Added
- **In-Memory `RecentCaptureStore` (`<= 10` items, `<= 32 MiB`)**: automatically records recent region copies, saves, sticky captures, and PiP frame snapshots strictly in RAM (zero disk writes; cleared automatically on app exit or when disabled).
- **On-Demand `RecentCapturesWindow`**: lightweight native Win32 PerMonitorV2 thumbnail history viewer (created on demand, destroyed on close for 0 KB idle memory; verified 0 GDI/USER handle leaks across 10 cycles) with aspect-preserving thumbnails, smooth scroll, 1-click `[复制]` / `[置顶]` / `[保存]` per capture, and `[清空全部]`.
- **Tray Quick Recovery & Privacy Toggle**: added tray menu actions `恢复最近一次截图为贴纸` and `最近截图历史 (N)...`, plus a Settings Center checkbox (`recent_captures_enabled`) that immediately clears in-memory history when disabled.

---

## [1.5.0] — 2026-12-22 (Live PiP Freeze, Instant Sticky/Copy, Anti-Occlusion & Smart Watch)

### Added
- **PiP Freeze / Resume (`P` / Context Menu)**: captures a 1:1 native frame via `PrintWindow(PW_RENDERFULLCONTENT)` (working even when the source window is occluded), switches to an amber-bordered atomic layered surface with a subtle `已冻结` badge, and releases memory / restores zero-CPU DWM projection upon resume.
- **PiP Instant Copy (`Ctrl+C`) & Convert to Sticky (`E`)**: copy the live/frozen PiP frame directly to the clipboard or spawn an interactive `LiveStickyWindow` in-place for annotation, privacy redaction, and offline OCR.
- **Anti-Occlusion Suite**:
  - **Hover-to-Reveal Opacity**: optionally park PiP windows at 35% opacity and smoothly jump to 100% on mouse hover using zero-surface-recreation GPU thumbnail opacity.
  - **Global Hide / Restore All Pinned Windows (`Alt+4`)**: hides/restores all active PiP and Sticky windows in one hotkey or tray click while pausing background timers (configurable in Settings Center).
- **Smart Watch (Region Change & Idle Completion Alerts)**: low-overhead 1 Hz pixel-diff monitoring (`ComputeBgraRegionChangeRatio` + `RegionWatchDetector`) supporting both **Alert on Change** (serial logs, alerts, metrics) and **Alert on Idle** (build/download finished after 3s quiet), signaled via non-focus-stealing amber border pulses + tray toast.

---

## [1.4.0] — 2026-12-22 (Direct Selector Copy/Save, Mosaic & Redaction Privacy Tools)

### Added
- **6-Button Direct Selector Action Bar**: expanded the floating selector bar to `[画中画] [录 GIF] [置顶] [保存] [复制] [取消]`, enabling 1-click copy to clipboard (`Ctrl+C`) or lossless PNG export (`Ctrl+S`) straight from region selection without creating a sticky window first.
- **Privacy Redaction Tools (Mosaic & Opaque Redact)**: added `kMosaic` (block-averaged pixelation with 3 block sizes) and `kRedact` (100% opaque solid redaction bar) to `AnnotationDocument` and `LiveStickyWindow`, complete with `Ctrl+Z`/`Ctrl+Y` undo/redo and irreversible pixel baking on Copy & Save.
- **Sticky Baked PNG Export (`Ctrl+S`)**: added toolbar save icon, context menu action, and `Ctrl+S` shortcut on `LiveStickyWindow` to export annotated/redacted screenshots as lossless PNG files via WIC.
- **Low-Presence Toolbar Auto-Fade**: when the mouse leaves an idle sticky window, its toolbar icons automatically dim to keep the pinned image uncluttered, snapping back to full contrast on hover or tool activation.

---

## [1.3.2] — 2026-12-22 (Stability Hardening, Press-to-Record Hotkeys & Direct Selector Copy/Save)

### Fixed
- **Eliminated OCR & GIF Worker Thread UAF**: decoupled background OCR inference (`OcrJobState`) and GIF capture/encode pipelines (`GifRecordingSession::SharedState`) from window/session `this` pointers via `std::shared_ptr` ownership, with checked `WaitForSingleObject` handling and safe non-blocking detachment on close/cancel.
- **Selector `Ctrl+C` / `Ctrl+S` vs `C` Color Picker**: pressing `Ctrl+C` in the region selector now copies the selected region directly to the clipboard and exits (`Ctrl+S` saves lossless PNG via WIC, `Space` pins as sticky), while bare `C` continues copying the hovered pixel HEX color.
- **Hotkey Conflict Detection & Rollback**: `Application::ApplyAndSaveConfiguration` now checks `HotkeyManager::ApplyConfig()` before persisting; any system-occupied shortcut is reported by name and rolled back cleanly without closing Settings.
- **Single Version Source & `windres` Compatibility**: unified version metadata (`1.3.2`) from `CMakeLists.txt` into generated `livepin/version.h` (consumed by `app.rc`, `SettingsWindow`, `Application`, and `tools/package.ps1`), with fallback `windres` preprocessor handling when MinGW paths contain spaces.

### Added
- **Press-to-Record Hotkey Controls**: replaced text edit fields in `SettingsWindow` with custom `LivePin.HotkeyBox.v1` capture controls (live modifier preview, `Esc` cancel, duplicate check, and automatic global hotkey suspension while Settings is open).
- **Dynamic GIF Ring Memory Budget**: capped SPSC GIF frame ring allocation to ~48 MiB (`3..7` slots) and immediately release ring memory after session completion.

---

## [1.3.1] — 2026-12-22 (Zero-Flicker Atomic Sticky Zoom)

### Fixed
- **Zero-Flicker Sticky Zoom**: migrated `LiveStickyWindow` from legacy `ID2D1HwndRenderTarget` + `SetWindowPos` resize to an atomic `ID2D1DCRenderTarget` + `CreateDIBSection` + `UpdateLayeredWindow` pipeline that commits new position, size, opacity, and rendered pixels in one atomic DWM transaction (completely eliminating 165Hz zoom flicker).

---

## [1.3.0] — 2026-12-22 (Restrained Cobalt-Blue Design System & Selector Icons)

### Changed
- **Unified Restrained Blue Visual Theme**: unified Region Selector, Live Sticky, Live PiP (`DWMWA_BORDER_COLOR`), Instant GIF HUD, Tray Icon, and Settings Center around a disciplined neutral slate + Cobalt/Azure Blue (`#2563EB` / `#3B82F6` / `#93C5FD`) palette.
- **Region Selector Vector Icons & Naming**: added crisp Direct2D vector icons to all floating action bar buttons and unified naming to **`截图`** (replacing `截图识字`), `画中画`, `录 GIF`, and `取消`.
- **Modern Settings Center**: restyled `SettingsWindow` with a cool off-white `#F8FAFC` canvas, `#FFFFFF` bordered cards, subtle 3px Cobalt Blue header accent bar, and owner-drawn Cobalt Blue primary CTA button (verified 0 GDI/USER handle leaks across 10 cycles).

---

## [1.2.1] — 2026-12-22 (Always-Expanded Vector Icon Toolbar)

### Changed
- **Zero-Overflow Vector Icon Toolbar**: replaced text labels and the `⋯` overflow menu on `LiveStickyWindow` with 8 crisp Direct2D vector icons (`提取文字`, `画框`, `箭头`, `画笔`, `打字`, `撤销`, `复制`, `关闭`) that automatically wrap into multiple compact rows on narrow screenshots so every tool is always 1 click away.
- **Hover Tooltips & Dot Style Bar**: added instant hover tooltip pills above the toolbar and compact auto-wrapping color/thickness dots.

---

## [1.2.0] — 2026-12-22 (Snipaste-Style Screenshot Annotation Tools)

### Added
- **Vector Screenshot Annotations on Live Sticky** (`annotation_model.{h,cpp}`, `live_sticky_annotations.cpp`):
  - **画框 (Rectangle)**, **箭头 (Tapered Vector Arrow)**, **画笔 (Freehand Brush)**, and **打字 (Inline IME-ready Text)** rendered via Direct2D/DirectWrite at 1:1 vector crispness across zoom levels.
  - Contextual style sub-bar (only visible while annotating) with 6 classic palette colors and 3 stroke/font sizes (`细 / 中 / 粗`).
  - Full Undo/Redo stack (`撤销` button, `Ctrl+Z` / `Ctrl+Y`), plus 1-click **复制截图** (`Ctrl+C`) that bakes all vector annotations onto the 1:1 original image via `ID2D1DCRenderTarget` into the clipboard (`CF_DIB`).

---

## [1.1.0] — 2026-12-22 (Product Simplification & Focus)

### Changed
- **Focused Live Sticky UX (`截图识字`)**: streamlined the sticky card to do one job exceptionally well — pin the screenshot and extract/copy text via offline `PP-OCRv4`.
- **Action-oriented naming**: replaced ambiguous labels (`文字`, `原图`, `活贴纸截图`) with clear verb-object labels (`提取文字`, `退出选字`, `复制选中`, `截图识字`).
- **Compact Settings Center**: removed unused translation API settings, making the native Settings window cleaner and more compact (`540×342 dip`).

### Removed
- Removed bloated sticky features (`Excel`, `MD`, `全文`, `翻译`, `对照`, `原图`), `WinHTTP` link dependency, and dead table/translation modules (`table_reconstructor`, `translation_protocol`, `winhttp_translator`).

---

## [1.0.0] — 2026-12-22 (Milestone M5: Hardening, Settings Center & Release)

### Added
- **Native DPI-Aware Settings Center** (`SettingsWindow`): accessible directly from the system tray menu (`设置中心...`) with live hotkey validation, GIF FPS / max file size / cursor & click ripple controls, 1-click translation presets (`OpenAI`, `DeepSeek`, `Local Ollama`) with masked API Key toggle, Windows autostart checkbox, PiP defaults, and log level selection. All changes persist atomically to `config.json` and apply immediately without restart.
- **Process Crash Protection (`MiniDump`)**: dynamically loads `dbghelp.dll` only upon unhandled SEH exceptions (`0 KB` idle memory) and writes diagnostic `.dmp` files into `%LOCALAPPDATA%\LivePin\crashes\`.
- **Windows Autostart Manager**: clean `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` registry integration synced with Settings Center.
- **Portable Release Packaging Script** (`tools/package.ps1`): enforces 100% Release CTest gate before assembling `dist/LivePin-v1.0.0-win64-portable.zip` (and optional `-IncludeOcrModels` bundle) with `SHA256SUMS.txt`.
- **M5 Hardening Verification Suite** (`test_m5_hardening`): verifies real `MiniDump` (`MDMP` header), isolated registry autostart round-trip, and 10-cycle `SettingsWindow` lifecycle zero-leak (`GDI 9->9 | USER 2->2`, with `ImmAssociateContext` protecting ASCII settings fields from third-party IME handle injection).
- Embedded `v1.0.0.0` Win32 `VS_VERSION_INFO` metadata in `assets/app.rc`, full user manual (`README.md`), and release notes (`CHANGELOG.md`).

---

## [0.5.3-m4] — 2026-12-22 (Native PP-OCRv4 Deep Learning Engine & 18-Scenario Benchmark)

### Added
- **Pure C++17 `PP-OCRv4` (`DBNet` + `SVTR_LCNet`) Inference Engine** running on dynamically lazy-loaded `ONNX Runtime C API` (`onnxruntime.dll`, zero OpenCV dependency, `0 MB` idle memory, automatic unload when all sticky windows close).
- **18-Scenario Desktop OCR Accuracy Benchmark** (`test_ocr_accuracy`): real ClearType rendered desktop scenarios (Explorer sidebar, VS Code Dark+, WeChat green bubble, tight 1px crops, low-contrast light/dark UI, bordered financial tables, 12px status bar, Excel yellow-highlighted bank forms, 14px SimSun documents, invoices/tax IDs, dark JSON/terminal logs) achieving **98.70% average accuracy** (10/18 at 100.0%).
- Upgraded `tools/download_ocr_models.ps1` to download and SHA-256 verify all 4 `PP-OCRv4` + ONNX Runtime assets.

### Fixed
- **Narrow Live Sticky Aspect Ratio & Overflow Toolbar** (`v0.5.1-m4`): removed oversized `360 dip` minimum width, enforced 1:1 aspect-ratio-preserving rendering, and added an automatic `⋯` overflow context-menu button on narrow captures.
- **Built-in Windows Offline OCR Fallback Optimization** (`v0.5.2-m4`): added ClearType-neutral luminance extraction, dark-mode auto-inversion, Mitchell-Netravali upscaling, border padding, and dual-language `zh-Hans-CN` + `en-US` fusion (`70.74% -> 95.49%` on Windows built-in OCR).

---

## [0.5.0-m4] — 2026-12-22 (Milestone M4: Feature 3 — Live Sticky)

### Added
- Direct2D + DirectWrite interactive floating sticky card (`LiveStickyWindow`) with wheel zoom, `Ctrl+wheel` opacity, drag edge-snapping, multi-instance management (`StickySessionManager`), and compact toolbar.
- Offline OCR text selection layer (hover `IDC_IBEAM`, character/word drag highlight, `Ctrl+C`/`Ctrl+A`, smart paragraph merging).
- Bordered and borderless table topological reconstruction (`table_reconstructor.cpp`) with 1-click Excel/Feishu (`HTML <table>` + `TSV`) and Markdown clipboard export.
- Asynchronous `WinHTTP` translation client (`winhttp_translator.cpp`) supporting OpenAI-compatible APIs and keyless local Ollama, with median border-ring background masking, binary-searched adaptive DirectWrite font fitting, hold-`Space` original peek, and toggleable side bilingual drawer.

---

## [0.4.2-m3] — 2026-12-21 (Milestone M3: Feature 2 — Instant GIF)

### Added
- Pure C11 incremental GIF89a encoder (`gif_encoder.c`, `gif_quantize.c`, `gif_lzw.c`) with identical-frame merging, dirty sub-rectangle transparency, exact/RGB555 median-cut quantization, and strict transactional `<= max_output_bytes` frame rollback (default `25 MB`).
- Lock-free SPSC frame ring, DXGI Desktop Duplication + GDI `BitBlt` capturer with cursor & click ripple overlay, `WDA_EXCLUDEFROMCAPTURE` breathing dashed HUD frame & control capsule, and multi-format clipboard injector (`CF_HDROP` + `HTML Format` + `image/gif`) with 20-clip cache rotation.

---

## [0.3.7-m2] — 2026-12-20 (Milestone M2: Feature 1 — Live PiP)

### Added
- Hardware zero-copy `Live PiP` floating window using `DwmRegisterThumbnail` + `WS_EX_NOREDIRECTIONBITMAP` + `DWMWA_BORDER_COLOR` + inline `WM_WINDOWPOSCHANGED` synchronization (`650/650` 165Hz frames verified `0` flash / `0` desync up to 4× zoom), with screen-sampling fallback, click-through mode, opacity control, and source-window double-click activation.

---

## [0.2.0-m1] — 2026-12-19 (Milestone M1: Unified High-Speed Region Selector)

### Added
- Sub-15ms Direct2D multi-monitor region selector (`Ctrl+Shift+A`) with Z-Order window snapping, 8 resize handles, 11×11 crosshair pixel magnifier, and 4-button action bar.

---

## [0.1.0-m0] — 2026-12-18 (Milestone M0: Engineering Foundation)

### Added
- CMake/CTest zero-warning build pipeline (`-Wall -Wextra -Wpedantic -Werror`), `PerMonitorV2` manifest, RAII handle library, structured logger, UTF-8/DPI/JSON config core, system tray controller, and global hotkey manager.
