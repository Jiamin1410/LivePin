#include "livepin/pip/live_pip_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;
constexpr UINT_PTR kWatchTimerId = 0x5202;
constexpr UINT_PTR kPulseTimerId = 0x5203;

enum PipMenuCmd : UINT {
    kCmdWakeSource = 3101,
    kCmdToggleFreeze = 3110,
    kCmdCopyFrame = 3111,
    kCmdConvertToSticky = 3112,
    kCmdToggleHoverReveal = 3113,
    kCmdWatchOff = 3114,
    kCmdWatchOnChange = 3115,
    kCmdWatchOnIdle = 3116,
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

    if (UseLayeredAtomicSurface()) {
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
        MF_STRING | (frozen_ ? MF_CHECKED : 0),
        kCmdToggleFreeze,
        frozen_ ? L"\u6062\u590D\u5B9E\u65F6\u753B\u9762 (P)" : L"\u51BB\u7ED3\u5F53\u524D\u753B\u9762 (P)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCopyFrame, L"\u590D\u5236\u5F53\u524D\u5E27\u5230\u526A\u8D34\u677F (Ctrl+C)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdConvertToSticky, L"\u8F6C\u4E3A\u9759\u6001\u8D34\u7EB8\uFF08\u6807\u6CE8 / OCR\uFF09 (E)");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);

    // Smart Watch submenu
    UniqueMenu watch_sub(::CreatePopupMenu());
    if (watch_sub.IsValid()) {
        const PipWatchMode wm = watch_detector_.Mode();
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kOff ? MF_CHECKED : 0), kCmdWatchOff, L"\u5173\u95ED\u76D1\u63A7");
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kAlertOnChange ? MF_CHECKED : 0), kCmdWatchOnChange, L"\u753B\u9762\u53D8\u5316\u65F6\u63D0\u9192\uFF08\u65E5\u5FD7 / \u544A\u8B66\uFF09");
        ::AppendMenuW(watch_sub.Get(), MF_STRING | (wm == PipWatchMode::kAlertOnIdle ? MF_CHECKED : 0), kCmdWatchOnIdle, L"\u6EDA\u52A8\u505C\u6B62\u540E\u63D0\u9192\uFF08\u7F16\u8BD1 / \u4E0B\u8F7D\u5B8C\u6210\uFF09");
        ::AppendMenuW(menu.Get(), MF_POPUP, reinterpret_cast<UINT_PTR>(watch_sub.Release()), L"\u533A\u57DF\u53D8\u5316\u63D0\u9192 (Smart Watch)");
    }

    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (hover_reveal_ ? MF_CHECKED : 0),
        kCmdToggleHoverReveal,
        L"\u60AC\u505C\u6062\u590D\u4E0D\u900F\u660E\uFF08\u9632\u906E\u6321\uFF09");
    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (click_through_ ? MF_CHECKED : 0),
        kCmdToggleClickThrough,
        L"\u5F00\u542F\u9F20\u6807\u70B9\u51FB\u7A7F\u900F (\u6258\u76D8\u83DC\u5355\u53EF\u6062\u590D)");
    ::AppendMenuW(
        menu.Get(),
        MF_STRING | (has_valid_src ? 0 : MF_GRAYED),
        kCmdWakeSource,
        L"\u5524\u9192\u5E76\u7F6E\u524D\u6E90\u7A97\u53E3 (\u53CC\u51FB)");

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
        case kCmdToggleFreeze:
            SetFrozen(!frozen_);
            break;
        case kCmdCopyFrame:
            CopyCurrentFrameToClipboard();
            break;
        case kCmdConvertToSticky:
            ConvertCurrentFrameToSticky();
            break;
        case kCmdToggleHoverReveal:
            SetHoverReveal(!hover_reveal_);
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

        case kMsgWatchSampleReady:
            HandleWatchSampleReady();
            return 0;

        case WM_TIMER:
            if (wparam == kFallbackCaptureTimerId && mode_ == PipProjectionMode::kFixedScreenCapture && !frozen_) {
                if (CaptureFallbackFrame()) {
                    PresentFallbackAtomic(QueryFullWindowRect(hwnd));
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
            if (!pointer_inside_) {
                pointer_inside_ = true;
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                ::TrackMouseEvent(&tme);
                if (hover_reveal_) {
                    ApplyWindowAlpha();
                }
            }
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

        case WM_MOUSELEAVE:
            if (pointer_inside_) {
                pointer_inside_ = false;
                if (hover_reveal_) {
                    ApplyWindowAlpha();
                }
            }
            return 0;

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
                if (UseLayeredAtomicSurface()) {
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
            if (wparam == 'P') {
                SetFrozen(!frozen_);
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
