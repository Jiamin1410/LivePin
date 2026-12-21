#include "livepin/pip/live_pip_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;

enum PipMenuCmd : UINT {
    kCmdWakeSource = 3101,
    kCmdToggleClickThrough = 3102,
    kCmdToggleMode = 3103,
    kCmdResetTransform = 3104,
    kCmdCloseSingle = 3105,
    kCmdCloseAll = 3106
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

void LivePipWindow::ResetScaleAndOpacity() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    opacity_percent_ = 100;

    const PhysicalRect cur = QueryFullWindowRect(hwnd_.Get());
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

void LivePipWindow::ShowContextMenu(POINT screen_pt) noexcept {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu.IsValid()) {
        return;
    }

    const bool has_valid_src = (source_hwnd_ != nullptr && ::IsWindow(source_hwnd_));
    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (has_valid_src ? 0 : MF_GRAYED),
        kCmdWakeSource,
        L"唤醒并置前源窗口 (双击)");
    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (click_through_ ? MF_CHECKED : 0),
        kCmdToggleClickThrough,
        L"开启鼠标点击穿透 (托盘菜单可恢复)");

    if (mode_ == PipProjectionMode::kDwmWindowThumbnail) {
        ::AppendMenuW(menu.Get(), MF_STRING, kCmdToggleMode, L"切换为固定屏幕坐标监控模式");
    } else {
        ::AppendMenuW(
            menu.Get(),
            MF_STRING | (has_valid_src ? 0 : MF_GRAYED),
            kCmdToggleMode,
            L"切换回窗口实时合成模式 (DWM 零CPU)");
    }

    wchar_t reset_lbl[96]{};
    std::swprintf(
        reset_lbl,
        96,
        L"重置 100%% 尺寸与不透明度 (当前 %d%% · 透明 %d%%)",
        static_cast<int>(std::lround(scale_ * 100.0f)),
        static_cast<int>(opacity_percent_));
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdResetTransform, reset_lbl);
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseSingle, L"关闭此画中画 (Esc)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseAll, L"关闭全部画中画");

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
        case kCmdWakeSource:
            WakeSourceWindow();
            break;
        case kCmdToggleClickThrough:
            SetClickThrough(!click_through_);
            break;
        case kCmdToggleMode:
            SwitchProjectionMode(
                mode_ == PipProjectionMode::kDwmWindowThumbnail
                    ? PipProjectionMode::kFixedScreenCapture
                    : PipProjectionMode::kDwmWindowThumbnail);
            break;
        case kCmdResetTransform:
            ResetScaleAndOpacity();
            break;
        case kCmdCloseSingle:
            if (on_close_request_) on_close_request_(session_id_, false);
            break;
        case kCmdCloseAll:
            if (on_close_request_) on_close_request_(session_id_, true);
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
            break;

        case WM_SIZE:
            SyncDwmThumbnailProperties();
            return 0;

        case WM_TIMER:
            if (wparam == kFallbackCaptureTimerId && mode_ == PipProjectionMode::kFixedScreenCapture) {
                if (CaptureFallbackFrame()) {
                    PresentFallbackAtomic(QueryFullWindowRect(hwnd));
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
                    ::DwmFlush();
                    PresentFallbackAtomic(zoomed);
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
            if (wparam == '0') {
                ResetScaleAndOpacity();
                return 0;
            }
            if (wparam == 'T') {
                SetClickThrough(!click_through_);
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
