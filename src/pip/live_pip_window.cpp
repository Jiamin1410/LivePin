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
#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace livepin {
namespace {

constexpr wchar_t kPipWindowClass[] = L"LivePin.LivePipWindow.v1";
constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;
constexpr UINT_PTR kWatchTimerId = 0x5202;
constexpr UINT_PTR kPulseTimerId = 0x5203;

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
    // Omit CS_DROPSHADOW (OS SysShadow leaks into fallback captures) and CS_HREDRAW/CS_VREDRAW.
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

bool LivePipWindow::WantNoRedirectionSurface() const noexcept {
    // Active, non-click-through, non-frozen DWM Thumbnail windows use WS_EX_NOREDIRECTIONBITMAP:
    // 0 bytes of GDI redirection surface (even at 4x / 5220x3580 zoom), 0.00ms WM_PAINT,
    // native GPU border (DWMWA_BORDER_COLOR), and native GPU thumbnail opacity.
    return mode_ == PipProjectionMode::kDwmWindowThumbnail &&
           source_state_ == PipSourceState::kActive &&
           !click_through_ &&
           !frozen_;
}

bool LivePipWindow::UseLayeredAtomicSurface() const noexcept {
    return (mode_ == PipProjectionMode::kFixedScreenCapture) || frozen_;
}

int32_t LivePipWindow::EffectiveOpacityPercent() const noexcept {
    return (hover_reveal_ && pointer_inside_) ? 100 : opacity_percent_;
}

COLORREF LivePipWindow::CurrentBorderColor() const noexcept {
    if (pulse_steps_remaining_ > 0 && pulse_highlight_on_) {
        return RGB(245, 158, 11);  // High-contrast Amber alert flash
    }
    if (frozen_) {
        return RGB(245, 158, 11);  // Amber border indicates paused/frozen frame
    }
    if (source_state_ == PipSourceState::kSourceMinimized) {
        return RGB(245, 158, 11);
    }
    if (source_state_ == PipSourceState::kSourceClosed) {
        return RGB(100, 116, 139);
    }
    if (watch_detector_.Mode() != PipWatchMode::kOff) {
        return RGB(16, 185, 129);  // Subtle Emerald accent while Smart Watch is active
    }
    return RGB(59, 130, 246);      // Restrained Azure Blue #3B82F6
}

void LivePipWindow::UpdateNativeBorderColor() noexcept {
    if (!hwnd_.IsValid()) return;
    if (using_no_redirection_) {
        const COLORREF border_rgb = CurrentBorderColor();
        ::DwmSetWindowAttribute(hwnd_.Get(), DWMWA_BORDER_COLOR, &border_rgb, sizeof(border_rgb));
    } else if (UseLayeredAtomicSurface()) {
        PresentFallbackAtomic(QueryWindowScreenRect(hwnd_.Get()));
    } else {
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    }
}

Status LivePipWindow::CreateHostWindow(const PhysicalRect& bounds, bool use_no_redirection) noexcept {
    if (hwnd_.IsValid()) {
        if (timer_armed_) {
            ::KillTimer(hwnd_.Get(), kFallbackCaptureTimerId);
            timer_armed_ = false;
        }
        if (watch_timer_armed_) {
            ::KillTimer(hwnd_.Get(), kWatchTimerId);
            watch_timer_armed_ = false;
            watch_stagger_pending_ = false;
        }
        if (pulse_timer_armed_) {
            ::KillTimer(hwnd_.Get(), kPulseTimerId);
            pulse_timer_armed_ = false;
        }
    }
    // Always release DWM thumbnail handle BEFORE destroying destination HWND.
    dwm_thumbnail_.Reset();

    DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    DWORD style = WS_POPUP;
    if (use_no_redirection) {
        ex_style |= WS_EX_NOREDIRECTIONBITMAP;
        style |= WS_BORDER;
    }

    HWND new_hwnd = ::CreateWindowExW(
        ex_style, kPipWindowClass, L"LivePin PiP", style,
        bounds.x, bounds.y, bounds.width, bounds.height,
        nullptr, nullptr, hinstance_, this);
    if (new_hwnd == nullptr) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("PiP", "CreateWindowExW", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create LivePipWindow", err);
    }

    const BOOL disable_trans = TRUE;
    ::DwmSetWindowAttribute(new_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disable_trans, sizeof(disable_trans));
    if (use_no_redirection) {
        const DWORD ncrp = DWMNCRP_ENABLED;
        ::DwmSetWindowAttribute(new_hwnd, DWMWA_NCRENDERING_POLICY, &ncrp, sizeof(ncrp));
        const COLORREF border_rgb = CurrentBorderColor();
        ::DwmSetWindowAttribute(new_hwnd, DWMWA_BORDER_COLOR, &border_rgb, sizeof(border_rgb));
        const DWORD corner_pref = 1;  // DWMWCP_DONOTROUND
        ::DwmSetWindowAttribute(new_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner_pref, sizeof(corner_pref));
    }

    hwnd_.Reset(new_hwnd);
    using_no_redirection_ = use_no_redirection;
    paint_back_bmp_.Reset();
    paint_back_dc_.Reset();
    paint_back_size_ = PhysicalSize{};

    RECT wr{}, cr{};
    ::GetWindowRect(new_hwnd, &wr);
    ::GetClientRect(new_hwnd, &cr);
    nc_delta_w_ = std::max<int32_t>(0, (wr.right - wr.left) - (cr.right - cr.left));
    nc_delta_h_ = std::max<int32_t>(0, (wr.bottom - wr.top) - (cr.bottom - cr.top));
    return Status::Ok();
}

bool LivePipWindow::EnsureSurfaceMatchesState() noexcept {
    if (!hwnd_.IsValid()) {
        return false;
    }
    const bool want_nr = WantNoRedirectionSurface();
    if (want_nr == using_no_redirection_) {
        return true;
    }
    const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
    if (!CreateHostWindow(cur, want_nr).ok()) {
        return false;
    }
    if (frozen_) {
        ActivateFallbackSurface(cur);
    } else if (mode_ == PipProjectionMode::kDwmWindowThumbnail) {
        if (source_hwnd_ != nullptr && ::IsWindow(source_hwnd_)) {
            (void)InitializeDwmProjection();
        }
        if (click_through_ && !using_no_redirection_) {
            const LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
            ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_LAYERED);
        }
        ApplyWindowAlpha();
        if (!hidden_by_boss_key_) {
            ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        }
        if (!using_no_redirection_) {
            ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
        }
        StartOrStopWatchTimer();
    } else {
        ActivateFallbackSurface(cur);
    }
    return true;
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
    frozen_ = false;
    hover_reveal_ = false;
    pointer_inside_ = false;
    hidden_by_boss_key_ = false;
    watch_detector_.Configure(PipWatchMode::kOff);
    watch_prev_pixels_.clear();
    watch_prev_size_ = PhysicalSize{};
    pulse_steps_remaining_ = 0;
    pulse_highlight_on_ = false;

    source_hwnd_ = reinterpret_cast<HWND>(static_cast<uintptr_t>(options.selection.target_window_id));
    if (source_hwnd_ != nullptr && !::IsWindow(source_hwnd_)) {
        source_hwnd_ = nullptr;
    }

    // Require >= 80% overlap with bound target HWND; otherwise use Fixed Screen sampling.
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

    const PhysicalRect init_bounds = ComputeInitialPipWindowBounds(effective_selection, work_area, kBorderThicknessPx);
    base_content_size_ = PhysicalSize{
        std::max(1, init_bounds.width - kBorderThicknessPx * 2),
        std::max(1, init_bounds.height - kBorderThicknessPx * 2)};

    const bool try_nr_dwm = (source_hwnd_ != nullptr && !::IsIconic(source_hwnd_));
    if (Status host_st = CreateHostWindow(init_bounds, try_nr_dwm); !host_st.ok()) {
        return host_st;
    }

    if (source_hwnd_ != nullptr && InitializeDwmProjection()) {
        mode_ = PipProjectionMode::kDwmWindowThumbnail;
        if (!EnsureSurfaceMatchesState()) {
            return Status::Error(ErrorCode::kSystemApiFailure, "Failed to finalize DWM PiP surface");
        }
        ApplyWindowAlpha();
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        if (!using_no_redirection_) {
            ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
        }
    } else {
        mode_ = PipProjectionMode::kFixedScreenCapture;
        source_state_ = PipSourceState::kActive;
        if (using_no_redirection_) {
            if (Status fb_st = CreateHostWindow(init_bounds, false); !fb_st.ok()) {
                return fb_st;
            }
        }
        ActivateFallbackSurface(init_bounds);
    }
    return Status::Ok();
}

void LivePipWindow::Destroy() noexcept {
    StopWatchWorker();
    if (hwnd_.IsValid()) {
        if (timer_armed_) {
            ::KillTimer(hwnd_.Get(), kFallbackCaptureTimerId);
            timer_armed_ = false;
        }
        if (watch_timer_armed_) {
            ::KillTimer(hwnd_.Get(), kWatchTimerId);
            watch_timer_armed_ = false;
            watch_stagger_pending_ = false;
        }
        if (pulse_timer_armed_) {
            ::KillTimer(hwnd_.Get(), kPulseTimerId);
            pulse_timer_armed_ = false;
        }
    }
    dwm_thumbnail_.Reset();
    frozen_bmp_.Reset();
    frozen_dc_.Reset();
    std::vector<uint8_t>().swap(frozen_pixels_);
    frozen_size_ = PhysicalSize{};
    frozen_ = false;
    watch_detector_.Configure(PipWatchMode::kOff);
    std::vector<uint8_t>().swap(watch_prev_pixels_);
    watch_prev_size_ = PhysicalSize{};
    pulse_steps_remaining_ = 0;
    pulse_highlight_on_ = false;
    hover_reveal_ = false;
    pointer_inside_ = false;
    hidden_by_boss_key_ = false;
    fallback_bmp_.Reset();
    fallback_dc_.Reset();
    fallback_pixels_ = nullptr;
    fallback_bmp_size_ = PhysicalSize{};
    prev_fallback_pixels_.clear();
    paint_back_bmp_.Reset();
    paint_back_dc_.Reset();
    paint_back_size_ = PhysicalSize{};
    hwnd_.Reset();
    using_no_redirection_ = false;
    nc_delta_w_ = 0;
    nc_delta_h_ = 0;
    dragging_ = false;
}

bool LivePipWindow::InitializeDwmProjection() noexcept {
    if (!hwnd_.IsValid() || source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
        return false;
    }
    if (!dwm_thumbnail_.Register(hwnd_.Get(), source_hwnd_).ok()) {
        return false;
    }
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
    const int32_t inset = using_no_redirection_ ? 0 : kBorderThicknessPx;
    const PhysicalRect dst_rect{
        inset, inset,
        std::max(1, safe_w - inset * 2),
        std::max(1, safe_h - inset * 2)};
    if (source_state_ != PipSourceState::kActive) {
        (void)dwm_thumbnail_.UpdateRegion(PhysicalRect{0, 0, 1, 1}, dst_rect, 0, false);
        return;
    }
    if (const auto src_sz = dwm_thumbnail_.QuerySourceSize(); src_sz.ok()) {
        const PhysicalRect src_crop = ResolveDwmSourceRectFromNormalized(normalized_crop_, src_sz.value());
        const uint8_t alpha = using_no_redirection_ ? OpacityPercentToAlphaByte(EffectiveOpacityPercent()) : 255;
        (void)dwm_thumbnail_.UpdateRegion(src_crop, dst_rect, alpha, true);
    }
}

void LivePipWindow::SyncDwmThumbnailProperties() noexcept {
    if (!dwm_thumbnail_.IsValid() || !hwnd_.IsValid()) {
        return;
    }
    RECT client_rc{};
    ::GetClientRect(hwnd_.Get(), &client_rc);
    SyncDwmThumbnailToClientSize(client_rc.right - client_rc.left, client_rc.bottom - client_rc.top);
}

void LivePipWindow::ResizeDwmWindowSmooth(
    const PhysicalRect& current_bounds,
    const PhysicalRect& target_bounds) noexcept {
    if (!hwnd_.IsValid() || target_bounds.IsEmpty() || target_bounds == current_bounds) {
        return;
    }

    // Pre-query DWM source size BEFORE DwmFlush() and dispatch DwmUpdateThumbnailProperties
    // inline inside WM_WINDOWPOSCHANGED (immediately after NtUserSetWindowPos commits the
    // geometry, before SetWindowPos unwinds) so 165Hz+ displays latch both in the same VSync!
    PendingDwmResizeSync sync{};
    sync.active = true;
    const int32_t cw = std::max<int32_t>(1, target_bounds.width - nc_delta_w_);
    const int32_t ch = std::max<int32_t>(1, target_bounds.height - nc_delta_h_);
    const int32_t inset = using_no_redirection_ ? 0 : kBorderThicknessPx;
    sync.dst_rect = PhysicalRect{inset, inset, std::max(1, cw - inset * 2), std::max(1, ch - inset * 2)};
    if (dwm_thumbnail_.IsValid()) {
        if (source_state_ != PipSourceState::kActive) {
            sync.src_crop = PhysicalRect{0, 0, 1, 1};
            sync.opacity = 0;
            sync.visible = false;
            sync.has_thumb_update = true;
        } else if (const auto src_sz = dwm_thumbnail_.QuerySourceSize(); src_sz.ok()) {
            sync.src_crop = ResolveDwmSourceRectFromNormalized(normalized_crop_, src_sz.value());
            sync.opacity = using_no_redirection_ ? OpacityPercentToAlphaByte(EffectiveOpacityPercent()) : 255;
            sync.visible = true;
            sync.has_thumb_update = true;
        }
    }

    pending_dwm_sync_ = sync;
    ::DwmFlush();
    ::SetWindowPos(
        hwnd_.Get(), nullptr,
        target_bounds.x, target_bounds.y, target_bounds.width, target_bounds.height,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOSENDCHANGING);
    if (pending_dwm_sync_.active) {
        if (pending_dwm_sync_.has_thumb_update && dwm_thumbnail_.IsValid()) {
            (void)dwm_thumbnail_.UpdateRegion(
                pending_dwm_sync_.src_crop,
                pending_dwm_sync_.dst_rect,
                pending_dwm_sync_.opacity,
                pending_dwm_sync_.visible);
        }
        pending_dwm_sync_.active = false;
    }
    if (!using_no_redirection_) {
        ::RedrawWindow(hwnd_.Get(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    }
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
    (void)EnsureSurfaceMatchesState();
    if (dwm_thumbnail_.IsValid()) {
        SyncDwmThumbnailProperties();
    }
    if (!using_no_redirection_ && (state_changed || source_state_ != PipSourceState::kActive)) {
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    }
}

void LivePipWindow::ApplyWindowAlpha() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    const int32_t eff_opacity = EffectiveOpacityPercent();
    const uint8_t alpha = OpacityPercentToAlphaByte(eff_opacity);
    if (UseLayeredAtomicSurface()) {
        BLENDFUNCTION bf{AC_SRC_OVER, 0, alpha, 0};
        ::UpdateLayeredWindow(hwnd_.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
        return;
    }
    if (using_no_redirection_) {
        // Pure GPU thumbnail opacity: never forces a WS_EX_LAYERED surface allocation!
        SyncDwmThumbnailProperties();
        return;
    }

    LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
    const bool need_layered = (eff_opacity < 100) || click_through_;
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
    if (enabled && opacity_percent_ > 85) {
        opacity_percent_ = 80;
    }

    const bool surface_recreated = (WantNoRedirectionSurface() != using_no_redirection_);
    (void)EnsureSurfaceMatchesState();
    if (!surface_recreated && !using_no_redirection_) {
        LONG_PTR ex_style = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
        if (enabled) {
            ex_style |= (WS_EX_TRANSPARENT | WS_EX_LAYERED);
        } else {
            ex_style &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
        }
        ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex_style);
        ApplyWindowAlpha();
        ::SetWindowPos(
            hwnd_.Get(), HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
    }
    if (on_state_changed_) {
        on_state_changed_();
    }
}

void LivePipWindow::SwitchProjectionMode(PipProjectionMode new_mode) noexcept {
    if (!hwnd_.IsValid() || mode_ == new_mode) {
        return;
    }
    const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
    if (new_mode == PipProjectionMode::kDwmWindowThumbnail) {
        if (source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
            return;
        }
        mode_ = PipProjectionMode::kDwmWindowThumbnail;
        source_state_ = ::IsIconic(source_hwnd_) ? PipSourceState::kSourceMinimized : PipSourceState::kActive;
        if (!CreateHostWindow(cur, WantNoRedirectionSurface()).ok() || !InitializeDwmProjection()) {
            mode_ = PipProjectionMode::kFixedScreenCapture;
            source_state_ = PipSourceState::kActive;
            (void)CreateHostWindow(cur, false);
            ActivateFallbackSurface(cur);
            return;
        }
        fallback_bmp_.Reset();
        fallback_dc_.Reset();
        fallback_pixels_ = nullptr;
        prev_fallback_pixels_.clear();
        if (click_through_ && !using_no_redirection_) {
            const LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
            ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_LAYERED);
        }
        ApplyWindowAlpha();
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        if (!using_no_redirection_) {
            ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
        }
    } else {
        mode_ = PipProjectionMode::kFixedScreenCapture;
        source_state_ = PipSourceState::kActive;
        (void)CreateHostWindow(cur, false);
        ActivateFallbackSurface(cur);
    }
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

bool LivePipWindow::CaptureCurrentFrameBgra(PipFrameSnapshot* out_snapshot, bool allow_screen_fallback) const noexcept {
    if (out_snapshot == nullptr || !hwnd_.IsValid()) return false;
    *out_snapshot = PipFrameSnapshot{};
    out_snapshot->screen_rect = QueryWindowScreenRect(hwnd_.Get());

    // 1. If already frozen, return exact frozen 1:1 buffer immediately.
    if (frozen_ && !frozen_pixels_.empty() && frozen_size_.width > 0 && frozen_size_.height > 0) {
        out_snapshot->width = frozen_size_.width;
        out_snapshot->height = frozen_size_.height;
        out_snapshot->bgra_pixels = frozen_pixels_;
        return true;
    }

    // 2. Fixed screen capture mode: reuse already-sampled 1:1 fallback pixels.
    if (mode_ == PipProjectionMode::kFixedScreenCapture &&
        fallback_pixels_ != nullptr &&
        fallback_bmp_size_.width > 0 && fallback_bmp_size_.height > 0) {
        const size_t total = static_cast<size_t>(fallback_bmp_size_.width) *
                             static_cast<size_t>(fallback_bmp_size_.height) * 4u;
        out_snapshot->width = fallback_bmp_size_.width;
        out_snapshot->height = fallback_bmp_size_.height;
        out_snapshot->bgra_pixels.resize(total);
        std::memcpy(out_snapshot->bgra_pixels.data(), fallback_pixels_, total);
        for (size_t i = 3; i < total; i += 4u) out_snapshot->bgra_pixels[i] = 255u;
        return true;
    }

    // 3. DWM window thumbnail mode: use PrintWindow(PW_RENDERFULLCONTENT) on source_hwnd_
    // so occluded windows still produce crisp 1:1 native-resolution crops!
    if (source_hwnd_ != nullptr && ::IsWindow(source_hwnd_) && !::IsIconic(source_hwnd_)) {
        const PhysicalRect full_rc = QueryWindowScreenRect(source_hwnd_);
        if (full_rc.width > 0 && full_rc.height > 0) {
            ScopedWindowDc screen_dc(nullptr);
            UniqueMemoryDc mem_dc(::CreateCompatibleDC(screen_dc.Get()));
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = full_rc.width;
            bmi.bmiHeader.biHeight = -full_rc.height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* raw_bits = nullptr;
            UniqueBitmap dib(::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0));
            if (mem_dc.IsValid() && dib.IsValid() && raw_bits != nullptr) {
                HGDIOBJ old_bmp = ::SelectObject(mem_dc.Get(), dib.Get());
                const BOOL printed = ::PrintWindow(source_hwnd_, mem_dc.Get(), PW_RENDERFULLCONTENT);
                ::SelectObject(mem_dc.Get(), old_bmp);
                ::GdiFlush();
                if (printed) {
                    const PhysicalRect crop = ResolveDwmSourceRectFromNormalized(
                        normalized_crop_, PhysicalSize{full_rc.width, full_rc.height});
                    if (!crop.IsEmpty()) {
                        const uint8_t* src_base = static_cast<const uint8_t*>(raw_bits);
                        const size_t src_stride = static_cast<size_t>(full_rc.width) * 4u;
                        const size_t dst_stride = static_cast<size_t>(crop.width) * 4u;
                        std::vector<uint8_t> cropped(dst_stride * static_cast<size_t>(crop.height), 0u);
                        bool has_nonzero_rgb = false;
                        for (int32_t y = 0; y < crop.height; ++y) {
                            const uint8_t* srow = src_base + static_cast<size_t>(crop.y + y) * src_stride +
                                                  static_cast<size_t>(crop.x) * 4u;
                            uint8_t* drow = cropped.data() + static_cast<size_t>(y) * dst_stride;
                            std::memcpy(drow, srow, dst_stride);
                            for (int32_t x = 0; x < crop.width; ++x) {
                                if (drow[x * 4 + 0] != 0 || drow[x * 4 + 1] != 0 || drow[x * 4 + 2] != 0) {
                                    has_nonzero_rgb = true;
                                }
                                drow[x * 4 + 3] = 255u;
                            }
                        }
                        if (has_nonzero_rgb || !allow_screen_fallback) {
                            out_snapshot->width = crop.width;
                            out_snapshot->height = crop.height;
                            out_snapshot->bgra_pixels = std::move(cropped);
                            return true;
                        }
                    }
                }
            }
        }
    }

    // 4. Optional fallback for special DRM/protected windows: capture visible topmost PiP client area
    if (allow_screen_fallback && !hidden_by_boss_key_) {
        RECT cr{};
        if (::GetClientRect(hwnd_.Get(), &cr)) {
            const int32_t inset = using_no_redirection_ ? 0 : kBorderThicknessPx;
            const int32_t cw = (cr.right - cr.left) - inset * 2;
            const int32_t ch = (cr.bottom - cr.top) - inset * 2;
            if (cw > 0 && ch > 0) {
                POINT tl{inset, inset};
                ::ClientToScreen(hwnd_.Get(), &tl);
                ScopedWindowDc screen_dc(nullptr);
                UniqueMemoryDc mem_dc(::CreateCompatibleDC(screen_dc.Get()));
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = cw;
                bmi.bmiHeader.biHeight = -ch;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                void* raw_bits = nullptr;
                UniqueBitmap dib(::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0));
                if (mem_dc.IsValid() && dib.IsValid() && raw_bits != nullptr) {
                    HGDIOBJ old_bmp = ::SelectObject(mem_dc.Get(), dib.Get());
                    const BOOL ok = ::BitBlt(mem_dc.Get(), 0, 0, cw, ch, screen_dc.Get(), tl.x, tl.y, SRCCOPY);
                    ::SelectObject(mem_dc.Get(), old_bmp);
                    ::GdiFlush();
                    if (ok) {
                        const size_t total = static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u;
                        out_snapshot->width = cw;
                        out_snapshot->height = ch;
                        out_snapshot->bgra_pixels.resize(total);
                        std::memcpy(out_snapshot->bgra_pixels.data(), raw_bits, total);
                        for (size_t i = 3; i < total; i += 4u) out_snapshot->bgra_pixels[i] = 255u;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

void LivePipWindow::SetFrozen(bool frozen) noexcept {
    if (!hwnd_.IsValid() || frozen_ == frozen) return;

    if (frozen) {
        PipFrameSnapshot snap{};
        if (!CaptureCurrentFrameBgra(&snap, true) || snap.bgra_pixels.empty()) {
            return;
        }
        ScopedWindowDc sdc(nullptr);
        if (!sdc.IsValid()) return;
        UniqueMemoryDc fdc(::CreateCompatibleDC(sdc.Get()));
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = snap.width;
        bmi.bmiHeader.biHeight = -snap.height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* raw = nullptr;
        UniqueBitmap fbmp(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
        if (!fdc.IsValid() || !fbmp.IsValid() || raw == nullptr) return;
        std::memcpy(raw, snap.bgra_pixels.data(), snap.bgra_pixels.size());

        frozen_dc_ = std::move(fdc);
        frozen_bmp_ = std::move(fbmp);
        frozen_pixels_ = std::move(snap.bgra_pixels);
        frozen_size_ = PhysicalSize{snap.width, snap.height};
        frozen_ = true;

        const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
        if (using_no_redirection_) {
            (void)EnsureSurfaceMatchesState();
        } else {
            StartOrStopFallbackTimer();
            StartOrStopWatchTimer();
            ActivateFallbackSurface(cur);
        }
    } else {
        frozen_ = false;
        frozen_bmp_.Reset();
        frozen_dc_.Reset();
        std::vector<uint8_t>().swap(frozen_pixels_);
        frozen_size_ = PhysicalSize{};

        const PhysicalRect cur = QueryWindowScreenRect(hwnd_.Get());
        if (mode_ == PipProjectionMode::kDwmWindowThumbnail) {
            if (WantNoRedirectionSurface() != using_no_redirection_) {
                (void)EnsureSurfaceMatchesState();
            } else {
                // Re-attach DWM thumbnail and repaint non-frozen surface
                if (source_hwnd_ != nullptr && ::IsWindow(source_hwnd_)) {
                    (void)InitializeDwmProjection();
                }
                ApplyWindowAlpha();
                UpdateNativeBorderColor();
            }
            StartOrStopWatchTimer();
        } else {
            CaptureFallbackFrame();
            PresentFallbackAtomic(cur);
            StartOrStopFallbackTimer();
            StartOrStopWatchTimer();
        }
    }
    if (on_state_changed_) on_state_changed_();
}

void LivePipWindow::SetHoverReveal(bool enabled) noexcept {
    if (hover_reveal_ == enabled) return;
    hover_reveal_ = enabled;
    if (enabled && opacity_percent_ > 70) {
        opacity_percent_ = 35;
    } else if (!enabled && opacity_percent_ <= 40) {
        opacity_percent_ = 100;
    }
    ApplyWindowAlpha();
}

void LivePipWindow::SetWatchMode(PipWatchMode mode) noexcept {
    ++watch_generation_;
    watch_detector_.Configure(mode, 0.015, 5000, 3000);
    std::vector<uint8_t>().swap(watch_prev_pixels_);
    watch_prev_size_ = PhysicalSize{};
    pulse_steps_remaining_ = 0;
    pulse_highlight_on_ = false;
    if (hwnd_.IsValid() && pulse_timer_armed_) {
        ::KillTimer(hwnd_.Get(), kPulseTimerId);
        pulse_timer_armed_ = false;
    }
    if (mode == PipWatchMode::kOff) {
        StopWatchWorker();
    }
    StartOrStopWatchTimer();
    UpdateNativeBorderColor();
}

void LivePipWindow::SetHiddenByBossKey(bool hidden) noexcept {
    if (!hwnd_.IsValid() || hidden_by_boss_key_ == hidden) return;
    hidden_by_boss_key_ = hidden;
    if (hidden) {
        pointer_inside_ = false;
        ::ShowWindow(hwnd_.Get(), SW_HIDE);
        StartOrStopFallbackTimer();
        StartOrStopWatchTimer();
    } else {
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
        StartOrStopFallbackTimer();
        StartOrStopWatchTimer();
        if (mode_ == PipProjectionMode::kFixedScreenCapture && !frozen_) {
            if (CaptureFallbackFrame()) {
                PresentFallbackAtomic(QueryWindowScreenRect(hwnd_.Get()));
            }
        }
    }
}

void LivePipWindow::CopyCurrentFrameToClipboard() noexcept {
    PipFrameSnapshot snap{};
    if (CaptureCurrentFrameBgra(&snap, true) && on_frame_action_) {
        on_frame_action_(session_id_, std::move(snap), false);
    }
}

void LivePipWindow::ConvertCurrentFrameToSticky() noexcept {
    PipFrameSnapshot snap{};
    if (CaptureCurrentFrameBgra(&snap, true) && on_frame_action_) {
        on_frame_action_(session_id_, std::move(snap), true);
    }
}

}  // namespace livepin
