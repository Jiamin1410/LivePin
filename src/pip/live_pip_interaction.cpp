#include "livepin/pip/live_pip_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "livepin/core/i18n.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;
constexpr UINT_PTR kWatchTimerId = 0x5202;
constexpr UINT_PTR kPulseTimerId = 0x5203;

enum PipMenuCmd : UINT {
    kCmdConvertToSticky = 3112,
    kCmdWatchOff = 3114,
    kCmdWatchOnChange = 3115,
    kCmdWatchOnIdle = 3116
};

int32_t SignedLowWord(LPARAM lp) noexcept {
    return static_cast<int32_t>(static_cast<int16_t>(LOWORD(lp)));
}

int32_t SignedHighWord(LPARAM lp) noexcept {
    return static_cast<int32_t>(static_cast<int16_t>(HIWORD(lp)));
}

PhysicalRect QueryFullWindowRect(HWND hwnd) noexcept {
    RECT rc{};
    if (hwnd != nullptr && ::IsWindow(hwnd) && ::GetWindowRect(hwnd, &rc)) {
        return PhysicalRect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
    }
    return PhysicalRect{};
}

}  // namespace

void LivePipWindow::WakeSourceWindow() const noexcept {
    if (source_hwnd_ == nullptr || !::IsWindow(source_hwnd_)) {
        return;
    }
    if (::IsIconic(source_hwnd_)) {
        ::ShowWindow(source_hwnd_, SW_RESTORE);
    }
    ::SetForegroundWindow(source_hwnd_);
}

void LivePipWindow::ShowContextMenu(POINT screen_pt) noexcept {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu.IsValid()) {
        return;
    }

    ::AppendMenuW(menu.Get(), MF_STRING, kCmdConvertToSticky,
                  Tr(L"\u8F6C\u4E3A\u9759\u6001\u8D34\u7EB8\uFF08\u6807\u6CE8 / OCR\uFF09 (E)", L"Convert to Sticky (Annotate / OCR) (E)"));

    UniqueMenu watch_sub(::CreatePopupMenu());
    if (watch_sub.IsValid()) {
        const PipWatchMode wm = watch_detector_.Mode();
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kOff ? MF_CHECKED : 0), kCmdWatchOff, Tr(L"\u5173\u95ED\u76D1\u63A7", L"Watch Off"));
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kAlertOnChange ? MF_CHECKED : 0), kCmdWatchOnChange, Tr(L"\u753B\u9762\u53D8\u5316\u65F6\u63D0\u9192\uFF08\u65E5\u5FD7 / \u544A\u8B66\uFF09", L"Alert on Change (Logs / Alerts)"));
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kAlertOnIdle ? MF_CHECKED : 0), kCmdWatchOnIdle, Tr(L"\u6EDA\u52A8\u505C\u6B62\u540E\u63D0\u9192\uFF08\u7F16\u8BD1 / \u4E0B\u8F7D\u5B8C\u6210\uFF09", L"Alert on Idle (Build / Download Done)"));
        ::AppendMenuW(menu.Get(), MF_POPUP, reinterpret_cast<UINT_PTR>(watch_sub.Release()), Tr(L"\u533A\u57DF\u53D8\u5316\u63D0\u9192 (Smart Watch)", L"Smart Watch Alerts"));
    }

    ::SetForegroundWindow(hwnd_.Get());
    const UINT cmd = static_cast<UINT>(::TrackPopupMenuEx(
        menu.Get(),
        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        screen_pt.x,
        screen_pt.y,
        hwnd_.Get(),
        nullptr));
    ::PostMessageW(hwnd_.Get(), WM_NULL, 0, 0);

    switch (cmd) {
        case kCmdConvertToSticky:
            ConvertCurrentFrameToSticky();
            break;
        case kCmdWatchOff:
            SetWatchMode(PipWatchMode::kOff);
            break;
        case kCmdWatchOnChange:
            SetWatchMode(PipWatchMode::kAlertOnChange);
            break;
        case kCmdWatchOnIdle:
            SetWatchMode(PipWatchMode::kAlertOnIdle);
            break;
        default:
            break;
    }
}

LRESULT CALLBACK LivePipWindow::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    LivePipWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<LivePipWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<LivePipWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return (self != nullptr) ? self->HandleMessage(hwnd, msg, wparam, lparam)
                             : ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT LivePipWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            PaintWindow(hdc);
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_WINDOWPOSCHANGED:
            if (pending_dwm_sync_.active) {
                if (pending_dwm_sync_.has_thumb_update && dwm_thumbnail_.IsValid()) {
                    (void)dwm_thumbnail_.UpdateRegion(
                        pending_dwm_sync_.src_crop,
                        pending_dwm_sync_.dst_rect,
                        pending_dwm_sync_.opacity,
                        pending_dwm_sync_.visible);
                }
                pending_dwm_sync_.active = false;
                return 0;  // Skip redundant DefWindowProc WM_MOVE/WM_SIZE overhead during VSync zoom
            }
            if (pending_fallback_blit_.active) {
                const int32_t bw = pending_fallback_blit_.width;
                const int32_t bh = pending_fallback_blit_.height;
                pending_fallback_blit_.active = false;
                if (paint_back_dc_.IsValid() && paint_back_bmp_.IsValid() && bw > 0 && bh > 0) {
                    HDC hdc = ::GetDC(hwnd);
                    if (hdc != nullptr) {
                        HGDIOBJ old_bmp = ::SelectObject(paint_back_dc_.Get(), paint_back_bmp_.Get());
                        ::BitBlt(hdc, 0, 0, bw, bh, paint_back_dc_.Get(), 0, 0, SRCCOPY);
                        ::SelectObject(paint_back_dc_.Get(), old_bmp);
                        ::GdiFlush();
                        ::ReleaseDC(hwnd, hdc);
                        ::ValidateRect(hwnd, nullptr);
                    }
                }
                return 0;
            }
            break;

        case WM_SIZE:
            SyncDwmThumbnailProperties();
            return 0;

        case kMsgWatchSampleReady:
            HandleWatchSampleReady();
            return 0;

        case WM_TIMER:
            if (wparam == kFallbackCaptureTimerId && mode_ == PipProjectionMode::kFixedScreenCapture) {
                if (CaptureFallbackFrame()) {
                    RepaintFallbackSurface();
                }
                return 0;
            }
            if (wparam == kWatchTimerId) {
                RunWatchTick();
                return 0;
            }
            if (wparam == kPulseTimerId) {
                if (pulse_steps_remaining_ > 0) {
                    --pulse_steps_remaining_;
                    pulse_highlight_on_ = !pulse_highlight_on_;
                    UpdateNativeBorderColor();
                }
                if (pulse_steps_remaining_ <= 0) {
                    ::KillTimer(hwnd, kPulseTimerId);
                    pulse_timer_armed_ = false;
                    pulse_highlight_on_ = false;
                    UpdateNativeBorderColor();
                }
                return 0;
            }
            break;

        case WM_LBUTTONDOWN: {
            ::SetFocus(hwnd);
            ::SetCapture(hwnd);
            POINT pt{};
            ::GetCursorPos(&pt);
            dragging_ = true;
            drag_start_cursor_ = PhysicalPoint{pt.x, pt.y};
            drag_start_window_ = QueryFullWindowRect(hwnd);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (dragging_) {
                POINT pt{};
                ::GetCursorPos(&pt);
                if (pt.x != drag_start_cursor_.x || pt.y != drag_start_cursor_.y) {
                    user_repositioned_ = true;
                }
                PhysicalRect next = drag_start_window_;
                next.x += (pt.x - drag_start_cursor_.x);
                next.y += (pt.y - drag_start_cursor_.y);
                next = SnapRectToWorkAreaEdges(next, CurrentMonitorWorkArea(), snap_threshold_px_);
                ::SetWindowPos(hwnd, HWND_TOPMOST, next.x, next.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (dragging_) {
                dragging_ = false;
                if (::GetCapture() == hwnd) {
                    ::ReleaseCapture();
                }
            }
            return 0;

        case WM_LBUTTONDBLCLK:
            WakeSourceWindow();
            return 0;

        case WM_MOUSEWHEEL: {
            const bool ctrl_down = (LOWORD(wparam) & MK_CONTROL) != 0;
            int total_delta = GET_WHEEL_DELTA_WPARAM(wparam);

            // Coalesce any queued WM_MOUSEWHEEL events with matching Ctrl modifier so VSync-aligned
            // zoom remains zero-lag even during fast mouse wheel spins.
            MSG next_msg{};
            while (::PeekMessageW(&next_msg, hwnd, WM_MOUSEWHEEL, WM_MOUSEWHEEL, PM_NOREMOVE)) {
                const bool next_ctrl = (LOWORD(next_msg.wParam) & MK_CONTROL) != 0;
                if (next_ctrl != ctrl_down) {
                    break;
                }
                ::PeekMessageW(&next_msg, hwnd, WM_MOUSEWHEEL, WM_MOUSEWHEEL, PM_REMOVE);
                total_delta += GET_WHEEL_DELTA_WPARAM(next_msg.wParam);
            }

            if (total_delta == 0) {
                return 0;
            }
            const int notches = (total_delta > 0) ? std::max(1, total_delta / WHEEL_DELTA)
                                                  : std::min(-1, total_delta / WHEEL_DELTA);
            if (ctrl_down) {
                opacity_percent_ = StepPipOpacityPercent(opacity_percent_, notches);
                ApplyWindowAlpha();
            } else {
                const PhysicalRect cur = QueryFullWindowRect(hwnd);
                const PhysicalSize full_base{
                    base_content_size_.width + kBorderThicknessPx * 2,
                    base_content_size_.height + kBorderThicknessPx * 2};
                const PhysicalRect zoomed = ComputeZoomedPipBounds(
                    cur,
                    full_base,
                    scale_,
                    notches,
                    CurrentMonitorWorkArea(),
                    &scale_);
                if (zoomed == cur) {
                    return 0;
                }
                if (mode_ == PipProjectionMode::kFixedScreenCapture) {
                    ResizeFallbackWindowSmooth(cur, zoomed);
                } else {
                    ResizeDwmWindowSmooth(cur, zoomed);
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{};
            ::GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }

        case WM_CONTEXTMENU: {
            POINT pt{SignedLowWord(lparam), SignedHighWord(lparam)};
            if (pt.x == -1 && pt.y == -1) {
                ::GetCursorPos(&pt);
            }
            ShowContextMenu(pt);
            return 0;
        }

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE && on_close_request_) {
                on_close_request_(session_id_, false);
                return 0;
            }
            if (wparam == 'C' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                CopyCurrentFrameToClipboard();
                return 0;
            }
            if (wparam == 'E') {
                ConvertCurrentFrameToSticky();
                return 0;
            }
            if (wparam == VK_RETURN || wparam == VK_SPACE) {
                WakeSourceWindow();
                return 0;
            }
            break;

        case WM_DESTROY:
            if (hwnd_.Get() == hwnd) {
                (void)hwnd_.Release();
            }
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
