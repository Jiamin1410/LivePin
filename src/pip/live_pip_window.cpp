#include "livepin/pip/live_pip_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "livepin/platform/logger.h"
#include "livepin/platform/win32_dpi.h"

#ifndef WDA_NONE
#define WDA_NONE 0x00000000
#endif
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace livepin {
namespace {

constexpr wchar_t kPipWindowClass[] = L"LivePin.LivePipWindow.v1";
constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;
constexpr UINT kFallbackFrameIntervalMs = 33;  // ~30 FPS low-overhead fallback

PhysicalRect QueryWindowScreenRect(HWND hwnd) noexcept {
    RECT rc{};
    if (hwnd != nullptr && ::IsWindow(hwnd) && ::GetWindowRect(hwnd, &rc)) {
        return PhysicalRect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
    }
    return PhysicalRect{};
}

}  // namespace

LivePipWindow::~LivePipWindow() noexcept {
    Destroy();
}

Status LivePipWindow::EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    // Omit CS_DROPSHADOW (its OS-owned SysShadow HWND ignores WDA_EXCLUDEFROMCAPTURE and
    // ghosts into fixed-screen captures when dragging) and omit CS_HREDRAW/CS_VREDRAW
    // to prevent GDI full-surface wipe flicker during mouse-wheel zooming.
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &LivePipWindow::WndProc;
    wc.hInstance = hinstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_SIZEALL);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kPipWindowClass;

    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("PiP", "RegisterClassExW", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register LivePipWindow class", err);
    }
    return Status::Ok();
}

Status LivePipWindow::Create(
    HINSTANCE hinstance,
    const PipWindowCreateOptions& options,
    CloseRequestCallback on_close_request,
    StateChangedCallback on_state_changed) {
    if (options.selection.selection_rect.IsEmpty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Empty selection rectangle for Live PiP");
    }

    Destroy();
    if (Status cls_st = EnsureWindowClassRegistered(hinstance); !cls_st.ok()) {
        return cls_st;
    }

    session_id_ = options.session_id;
    hinstance_ = hinstance;
    on_close_request_ = std::move(on_close_request);
    on_state_changed_ = std::move(on_state_changed);
    snap_threshold_px_ = std::clamp(options.snap_threshold_px, 0, 64);
    opacity_percent_ = std::clamp(options.default_opacity_percent, kPipMinOpacityPercent, kPipMaxOpacityPercent);
    fixed_screen_source_rect_ = options.selection.selection_rect;
    scale_ = 1.0f;
    click_through_ = false;

    source_hwnd_ = reinterpret_cast<HWND>(static_cast<uintptr_t>(options.selection.target_window_id));
    if (source_hwnd_ != nullptr && !::IsWindow(source_hwnd_)) {
        source_hwnd_ = nullptr;
    }

    // Verify the user's selection predominantly (>= 80% area) lies within the bound target window.
    // If the user intentionally dragged across two windows or empty desktop, automatically use
    // Fixed Screen Coordinate Sampling mode so nothing is cropped or stretched!
    PhysicalRect effective_selection = fixed_screen_source_rect_;
    if (source_hwnd_ != nullptr) {
        const PhysicalRect full_win_rc = QueryWindowScreenRect(source_hwnd_);
        const PhysicalRect overlap = IntersectRects(fixed_screen_source_rect_, full_win_rc);
        if (overlap.Area() * 100 < fixed_screen_source_rect_.Area() * 80) {
            source_hwnd_ = nullptr;
        } else {
            effective_selection = overlap;
            normalized_crop_ = ComputeNormalizedWindowCrop(effective_selection, full_win_rc);
        }
    }

    const auto monitors = EnumerateDisplayMonitors();
    PhysicalRect work_area{};
    const int mon_idx = FindMonitorIndexForRect(effective_selection, monitors.data(), monitors.size());
    if (mon_idx >= 0) {
        work_area = monitors[static_cast<size_t>(mon_idx)].work_area;
    }

    const PhysicalRect init_bounds = ComputeInitialPipWindowBounds(
        effective_selection,
        work_area,
        kBorderThicknessPx);
    base_content_size_ = PhysicalSize{
        std::max(1, init_bounds.width - kBorderThicknessPx * 2),
        std::max(1, init_bounds.height - kBorderThicknessPx * 2)};

    // Start WITHOUT WS_EX_LAYERED; DWM mode stays pure non-layered at 100% opacity to avoid
    // win32k layered surface reallocation flicker on wheel zoom; ScreenFallback enables ULW below.
    HWND hwnd = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kPipWindowClass,
        L"LivePin PiP",
        WS_POPUP,
        init_bounds.x,
        init_bounds.y,
        init_bounds.width,
        init_bounds.height,
        nullptr,
        nullptr,
        hinstance_,
        this);
    if (hwnd == nullptr) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("PiP", "CreateWindowExW", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create LivePipWindow", err);
    }
    hwnd_.Reset(hwnd);

    const BOOL disable_trans = TRUE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disable_trans, sizeof(disable_trans));

    if (source_hwnd_ != nullptr && InitializeDwmProjection()) {
        mode_ = PipProjectionMode::kDwmWindowThumbnail;
        ApplyWindowAlpha();
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    } else {
        mode_ = PipProjectionMode::kFixedScreenCapture;
        source_state_ = PipSourceState::kActive;
        const LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
        ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | WS_EX_LAYERED);
        ::SetWindowDisplayAffinity(hwnd_.Get(), WDA_EXCLUDEFROMCAPTURE);
        CaptureFallbackFrame();
        PresentFallbackAtomic(init_bounds);
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        StartOrStopFallbackTimer();
    }
    return Status::Ok();
}

void LivePipWindow::Destroy() noexcept {
    if (hwnd_.IsValid() && timer_armed_) {
        ::KillTimer(hwnd_.Get(), kFallbackCaptureTimerId);
        timer_armed_ = false;
    }
    // Always release DWM thumbnail handle BEFORE destroying destination HWND
    dwm_thumbnail_.Reset();
    fallback_bmp_.Reset();
    fallback_dc_.Reset();
    fallback_pixels_ = nullptr;
    fallback_bmp_size_ = PhysicalSize{};
    prev_fallback_pixels_.clear();
    paint_back_bmp_.Reset();
    paint_back_dc_.Reset();
    paint_back_size_ = PhysicalSize{};
    hwnd_.Reset();
    dragging_ = false;
}

bool LivePipWindow::InitializeDwmProjection() noexcept {
    if (!hwnd_.IsValid() || source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
        return false;
    }
    if (!dwm_thumbnail_.Register(hwnd_.Get(), source_hwnd_).ok()) {
        return false;
    }
    // Validate that DWM actually exposes a non-empty surface for this HWND;
    // otherwise unregister and fall back to Fixed Screen Coordinate capture.
    const auto src_sz = dwm_thumbnail_.QuerySourceSize();
    if (!src_sz.ok() || src_sz.value().IsEmpty()) {
        dwm_thumbnail_.Reset();
        return false;
    }
    source_state_ = ::IsIconic(source_hwnd_) ? PipSourceState::kSourceMinimized : PipSourceState::kActive;
    SyncDwmThumbnailProperties();
    return true;
}

void LivePipWindow::SyncDwmThumbnailToClientSize(int32_t cw, int32_t ch) noexcept {
    if (!dwm_thumbnail_.IsValid() || !hwnd_.IsValid()) {
        return;
    }

    const int32_t safe_w = std::max<int32_t>(1, cw);
    const int32_t safe_h = std::max<int32_t>(1, ch);
    const PhysicalRect dst_rect{
        kBorderThicknessPx,
        kBorderThicknessPx,
        std::max(1, safe_w - kBorderThicknessPx * 2),
        std::max(1, safe_h - kBorderThicknessPx * 2)};

    if (source_state_ != PipSourceState::kActive) {
        (void)dwm_thumbnail_.UpdateRegion(PhysicalRect{0, 0, 1, 1}, dst_rect, 0, false);
        return;
    }

    auto src_sz_res = dwm_thumbnail_.QuerySourceSize();
    if (!src_sz_res.ok()) {
        return;
    }
    const PhysicalRect src_crop = ResolveDwmSourceRectFromNormalized(normalized_crop_, src_sz_res.value());
    (void)dwm_thumbnail_.UpdateRegion(src_crop, dst_rect, 255, true);
}

void LivePipWindow::SyncDwmThumbnailProperties() noexcept {
    if (!dwm_thumbnail_.IsValid() || !hwnd_.IsValid()) {
        return;
    }
    RECT client_rc{};
    ::GetClientRect(hwnd_.Get(), &client_rc);
    SyncDwmThumbnailToClientSize(
        client_rc.right - client_rc.left,
        client_rc.bottom - client_rc.top);
}

void LivePipWindow::ResizeDwmWindowSmooth(
    const PhysicalRect& current_bounds,
    const PhysicalRect& target_bounds) noexcept {
    if (!hwnd_.IsValid() || target_bounds.IsEmpty()) {
        return;
    }

    const bool growing =
        target_bounds.width > current_bounds.width ||
        target_bounds.height > current_bounds.height;

    suppress_wm_size_sync_ = true;
    if (growing) {
        // Grow-First: expand DWM thumbnail destination BEFORE enlarging HWND so newly exposed
        // edges are immediately filled by the live GPU thumbnail (never dark gray background!).
        SyncDwmThumbnailToClientSize(target_bounds.width, target_bounds.height);
        ::SetWindowPos(
            hwnd_.Get(),
            HWND_TOPMOST,
            target_bounds.x,
            target_bounds.y,
            target_bounds.width,
            target_bounds.height,
            SWP_NOACTIVATE);
    } else {
        // Shrink-Second: shrink HWND BEFORE shrinking DWM thumbnail so clipped edges never flash!
        ::SetWindowPos(
            hwnd_.Get(),
            HWND_TOPMOST,
            target_bounds.x,
            target_bounds.y,
            target_bounds.width,
            target_bounds.height,
            SWP_NOACTIVATE);
        SyncDwmThumbnailToClientSize(target_bounds.width, target_bounds.height);
    }
    suppress_wm_size_sync_ = false;
    ::RedrawWindow(hwnd_.Get(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

void LivePipWindow::RefreshSourceWindowState() noexcept {
    if (mode_ != PipProjectionMode::kDwmWindowThumbnail || !hwnd_.IsValid()) {
        return;
    }

    PipSourceState next_state = PipSourceState::kActive;
    if (source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
        next_state = PipSourceState::kSourceClosed;
        dwm_thumbnail_.Reset();
    } else if (::IsIconic(source_hwnd_)) {
        next_state = PipSourceState::kSourceMinimized;
    }

    const bool state_changed = (next_state != source_state_);
    source_state_ = next_state;
    if (dwm_thumbnail_.IsValid()) {
        SyncDwmThumbnailProperties();
    }
    if (state_changed || source_state_ != PipSourceState::kActive) {
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    }
}

void LivePipWindow::StartOrStopFallbackTimer() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    const bool want_timer = (mode_ == PipProjectionMode::kFixedScreenCapture);
    if (want_timer && !timer_armed_) {
        ::SetTimer(hwnd_.Get(), kFallbackCaptureTimerId, kFallbackFrameIntervalMs, nullptr);
        timer_armed_ = true;
    } else if (!want_timer && timer_armed_) {
        ::KillTimer(hwnd_.Get(), kFallbackCaptureTimerId);
        timer_armed_ = false;
    }
}

bool LivePipWindow::CaptureFallbackFrame() noexcept {
    if (fixed_screen_source_rect_.IsEmpty()) {
        return false;
    }
    ScopedWindowDc screen_dc(nullptr);
    if (!screen_dc.IsValid()) {
        return false;
    }
    const int32_t sw = fixed_screen_source_rect_.width;
    const int32_t sh = fixed_screen_source_rect_.height;
    const size_t total_bytes = static_cast<size_t>(sw) * static_cast<size_t>(sh) * 4u;

    if (!fallback_dc_.IsValid()) {
        fallback_dc_.Reset(::CreateCompatibleDC(screen_dc.Get()));
    }
    bool newly_allocated = false;
    if (!fallback_bmp_.IsValid() || fallback_bmp_size_.width != sw || fallback_bmp_size_.height != sh) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = sw;
        bmi.bmiHeader.biHeight = -sh;  // Top-down BGRA32 for fast linear memcmp
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* raw_bits = nullptr;
        HBITMAP hbmp = ::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0);
        fallback_bmp_.Reset(hbmp);
        fallback_pixels_ = static_cast<uint8_t*>(raw_bits);
        fallback_bmp_size_ = PhysicalSize{sw, sh};
        prev_fallback_pixels_.clear();
        newly_allocated = true;
    }
    if (!fallback_dc_.IsValid() || !fallback_bmp_.IsValid() || fallback_pixels_ == nullptr) {
        return false;
    }

    HGDIOBJ old_bmp = ::SelectObject(fallback_dc_.Get(), fallback_bmp_.Get());
    const BOOL ok = ::BitBlt(
        fallback_dc_.Get(),
        0,
        0,
        sw,
        sh,
        screen_dc.Get(),
        fixed_screen_source_rect_.x,
        fixed_screen_source_rect_.y,
        SRCCOPY);
    ::SelectObject(fallback_dc_.Get(), old_bmp);
    if (!ok) {
        return false;
    }
    ::GdiFlush();

    if (!newly_allocated &&
        prev_fallback_pixels_.size() == total_bytes &&
        std::memcmp(prev_fallback_pixels_.data(), fallback_pixels_, total_bytes) == 0) {
        return false;  // Identical frame: skip redundant WM_PAINT to guarantee zero flicker & low CPU
    }

    prev_fallback_pixels_.resize(total_bytes);
    std::memcpy(prev_fallback_pixels_.data(), fallback_pixels_, total_bytes);
    return true;
}

void LivePipWindow::ResetLayeredWindowMode() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    // Windows requires toggling WS_EX_LAYERED off and back on when transitioning an HWND
    // between SetLayeredWindowAttributes (DWM mode) and UpdateLayeredWindow (ScreenFallback mode).
    const LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
    ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
    ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | static_cast<LONG_PTR>(WS_EX_LAYERED));
}

void LivePipWindow::ApplyWindowAlpha() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    const uint8_t alpha = OpacityPercentToAlphaByte(opacity_percent_);
    if (mode_ == PipProjectionMode::kFixedScreenCapture) {
        BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, 0};
        ::UpdateLayeredWindow(hwnd_.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
        return;
    }

    // In DWM mode: only enable WS_EX_LAYERED when semi-transparent (<100%) or click-through.
    // At 100% opaque non-click-through, stay pure non-layered so zooming never reallocates a layered bitmap!
    LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
    const bool need_layered = (opacity_percent_ < 100) || click_through_;
    const bool has_layered = (ex & WS_EX_LAYERED) != 0;
    if (need_layered) {
        if (!has_layered) {
            ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
        ::SetLayeredWindowAttributes(hwnd_.Get(), 0, alpha, LWA_ALPHA);
    } else if (has_layered) {
        ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
    }
}

void LivePipWindow::SetClickThrough(bool enabled) noexcept {
    if (!hwnd_.IsValid() || click_through_ == enabled) {
        return;
    }
    click_through_ = enabled;
    LONG_PTR ex_style = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
    if (enabled) {
        ex_style |= (WS_EX_TRANSPARENT | WS_EX_LAYERED);
        if (opacity_percent_ > 85) {
            opacity_percent_ = 80;
        }
    } else {
        ex_style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    }
    ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex_style);
    ApplyWindowAlpha();
    ::SetWindowPos(
        hwnd_.Get(),
        HWND_TOPMOST,
        0,
        0,
        0,
        0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    if (on_state_changed_) {
        on_state_changed_();
    }
}

void LivePipWindow::SwitchProjectionMode(PipProjectionMode new_mode) noexcept {
    if (!hwnd_.IsValid() || mode_ == new_mode) {
        return;
    }
    if (new_mode == PipProjectionMode::kDwmWindowThumbnail) {
        if (source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
            return;
        }
        ResetLayeredWindowMode();
        if (!InitializeDwmProjection()) {
            // Restore ULW mode cleanly if DWM registration failed
            ResetLayeredWindowMode();
            PresentFallbackAtomic(QueryWindowScreenRect(hwnd_.Get()));
            return;
        }
        mode_ = PipProjectionMode::kDwmWindowThumbnail;
        StartOrStopFallbackTimer();
        fallback_bmp_.Reset();
        fallback_dc_.Reset();
        fallback_pixels_ = nullptr;
        prev_fallback_pixels_.clear();
        ::SetWindowDisplayAffinity(hwnd_.Get(), WDA_NONE);
        ApplyWindowAlpha();
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    } else {
        dwm_thumbnail_.Reset();
        mode_ = PipProjectionMode::kFixedScreenCapture;
        source_state_ = PipSourceState::kActive;
        ResetLayeredWindowMode();
        ::SetWindowDisplayAffinity(hwnd_.Get(), WDA_EXCLUDEFROMCAPTURE);
        CaptureFallbackFrame();
        PresentFallbackAtomic(QueryWindowScreenRect(hwnd_.Get()));
        StartOrStopFallbackTimer();
    }
}

void LivePipWindow::ResetScaleAndOpacity() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    opacity_percent_ = 100;

    const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
    const PhysicalSize full_base{
        base_content_size_.width + kBorderThicknessPx * 2,
        base_content_size_.height + kBorderThicknessPx * 2};
    scale_ = 1.0f;
    const PhysicalRect target = ClampRectToBounds(
        PhysicalRect{cur.x, cur.y, full_base.width, full_base.height},
        CurrentMonitorWorkArea());

    if (mode_ == PipProjectionMode::kFixedScreenCapture) {
        PresentFallbackAtomic(target);
    } else {
        ApplyWindowAlpha();
        ResizeDwmWindowSmooth(cur, target);
    }
}

void LivePipWindow::WakeSourceWindow() const noexcept {
    if (source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
        return;
    }
    if (::IsIconic(source_hwnd_)) {
        ::ShowWindow(source_hwnd_, SW_RESTORE);
    }
    ::SetForegroundWindow(source_hwnd_);
}

PhysicalRect LivePipWindow::CurrentMonitorWorkArea() const noexcept {
    const auto monitors = EnumerateDisplayMonitors();
    if (monitors.empty() || !hwnd_.IsValid()) {
        return PhysicalRect{};
    }
    const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
    const int idx = FindMonitorIndexForRect(cur, monitors.data(), monitors.size());
    return (idx >= 0) ? monitors[static_cast<size_t>(idx)].work_area : monitors[0].work_area;
}

}  // namespace livepin
