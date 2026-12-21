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

void LivePipWindow::PresentFallbackAtomic(const PhysicalRect& target_bounds) noexcept {
    if (!hwnd_.IsValid() || target_bounds.IsEmpty()) {
        return;
    }
    ScopedWindowDc screen_dc(nullptr);
    if (!screen_dc.IsValid()) {
        return;
    }

    const int32_t cw = target_bounds.width;
    const int32_t ch = target_bounds.height;
    if (!paint_back_dc_.IsValid()) {
        paint_back_dc_.Reset(::CreateCompatibleDC(screen_dc.Get()));
    }
    if (!paint_back_bmp_.IsValid() || paint_back_size_.width != cw || paint_back_size_.height != ch) {
        // Use a top-down 32-bit DIBSection directly so UpdateLayeredWindow avoids kernel DDB conversion.
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = cw;
        bmi.bmiHeader.biHeight = -ch;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* unused_bits = nullptr;
        paint_back_bmp_.Reset(::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &unused_bits, nullptr, 0));
        paint_back_size_ = PhysicalSize{cw, ch};
    }
    if (!paint_back_dc_.IsValid() || !paint_back_bmp_.IsValid()) {
        return;
    }

    HGDIOBJ old_bmp = ::SelectObject(paint_back_dc_.Get(), paint_back_bmp_.Get());
    PaintContentToDc(paint_back_dc_.Get(), cw, ch);

    POINT pt_dst{target_bounds.x, target_bounds.y};
    SIZE sz_dst{cw, ch};
    POINT pt_src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, OpacityPercentToAlphaByte(opacity_percent_), 0};
    ::UpdateLayeredWindow(
        hwnd_.Get(),
        screen_dc.Get(),
        &pt_dst,
        &sz_dst,
        paint_back_dc_.Get(),
        &pt_src,
        0,
        &bf,
        ULW_ALPHA);
    ::SelectObject(paint_back_dc_.Get(), old_bmp);
}

void LivePipWindow::PaintBorderStripsOnly(HDC hdc, int cw, int ch) const noexcept {
    // Draw ONLY the 2px perimeter border without ever wiping the interior behind the active
    // GPU DWM Thumbnail, preventing any dark background flash during rapid wheel zoom.
    COLORREF border_rgb = RGB(20, 184, 166);
    if (source_state_ == PipSourceState::kSourceMinimized) {
        border_rgb = RGB(245, 158, 11);
    } else if (source_state_ == PipSourceState::kSourceClosed) {
        border_rgb = RGB(100, 116, 139);
    }

    UniqueBrush outer_hairline(::CreateSolidBrush(RGB(15, 23, 42)));
    RECT outer_rc{0, 0, cw, ch};
    ::FrameRect(hdc, &outer_rc, outer_hairline.Get());

    UniqueBrush border_brush(::CreateSolidBrush(border_rgb));
    RECT accent_rc{1, 1, std::max(1, cw - 1), std::max(1, ch - 1)};
    ::FrameRect(hdc, &accent_rc, border_brush.Get());
}

void LivePipWindow::PaintWindow(HDC hdc) noexcept {
    if (mode_ == PipProjectionMode::kFixedScreenCapture) {
        // ScreenFallback mode presents atomically via UpdateLayeredWindow (zero WM_PAINT flicker).
        return;
    }
    RECT rc{};
    ::GetClientRect(hwnd_.Get(), &rc);
    const int cw = rc.right - rc.left;
    const int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) {
        return;
    }

    if (source_state_ == PipSourceState::kActive && dwm_thumbnail_.IsValid()) {
        PaintBorderStripsOnly(hdc, cw, ch);
        return;
    }

    // Minimized / closed status banner: render via offscreen double-buffer
    if (!paint_back_dc_.IsValid()) {
        paint_back_dc_.Reset(::CreateCompatibleDC(hdc));
    }
    if (!paint_back_bmp_.IsValid() || paint_back_size_.width != cw || paint_back_size_.height != ch) {
        paint_back_bmp_.Reset(::CreateCompatibleBitmap(hdc, cw, ch));
        paint_back_size_ = PhysicalSize{cw, ch};
    }

    if (paint_back_dc_.IsValid() && paint_back_bmp_.IsValid()) {
        HGDIOBJ old_bmp = ::SelectObject(paint_back_dc_.Get(), paint_back_bmp_.Get());
        PaintContentToDc(paint_back_dc_.Get(), cw, ch);
        ::BitBlt(hdc, 0, 0, cw, ch, paint_back_dc_.Get(), 0, 0, SRCCOPY);
        ::SelectObject(paint_back_dc_.Get(), old_bmp);
    } else {
        PaintContentToDc(hdc, cw, ch);
    }
}

void LivePipWindow::PaintContentToDc(HDC target_dc, int cw, int ch) noexcept {
    const RECT rc{0, 0, cw, ch};
    COLORREF border_rgb = RGB(20, 184, 166);
    if (source_state_ == PipSourceState::kSourceMinimized) {
        border_rgb = RGB(245, 158, 11);
    } else if (source_state_ == PipSourceState::kSourceClosed) {
        border_rgb = RGB(100, 116, 139);
    }

    const RECT inner_rc{
        kBorderThicknessPx,
        kBorderThicknessPx,
        std::max<LONG>(kBorderThicknessPx, cw - kBorderThicknessPx),
        std::max<LONG>(kBorderThicknessPx, ch - kBorderThicknessPx)};

    const bool has_fallback_image =
        (mode_ == PipProjectionMode::kFixedScreenCapture &&
         fallback_dc_.IsValid() &&
         fallback_bmp_.IsValid());

    if (has_fallback_image) {
        HGDIOBJ old_bmp = ::SelectObject(fallback_dc_.Get(), fallback_bmp_.Get());
        ::SetStretchBltMode(target_dc, HALFTONE);
        ::SetBrushOrgEx(target_dc, 0, 0, nullptr);
        ::StretchBlt(
            target_dc,
            inner_rc.left,
            inner_rc.top,
            inner_rc.right - inner_rc.left,
            inner_rc.bottom - inner_rc.top,
            fallback_dc_.Get(),
            0,
            0,
            fallback_bmp_size_.width,
            fallback_bmp_size_.height,
            SRCCOPY);
        ::SelectObject(fallback_dc_.Get(), old_bmp);
    } else {
        UniqueBrush bg_brush(::CreateSolidBrush(RGB(18, 22, 29)));
        ::FillRect(target_dc, &rc, bg_brush.Get());

        if (source_state_ != PipSourceState::kActive) {
            const uint32_t dpi = QueryWindowDpi(hwnd_.Get());
            const int font_h = -static_cast<int>(std::lround(13.0 * DpiScaleFactor(dpi)));
            UniqueFont ui_font(::CreateFontW(
                font_h, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
            HGDIOBJ old_font = ::SelectObject(target_dc, ui_font.Get());
            ::SetBkMode(target_dc, TRANSPARENT);
            ::SetTextColor(target_dc, RGB(241, 245, 249));

            const wchar_t* msg = (source_state_ == PipSourceState::kSourceMinimized)
                ? L"源窗口已最小化\n（双击此处立即恢复）"
                : L"源窗口已关闭\n（按 Esc 或右键关闭）";
            RECT text_rc = inner_rc;
            const int text_h = ::DrawTextW(target_dc, msg, -1, &text_rc, DT_CENTER | DT_WORDBREAK | DT_CALCRECT);
            RECT centered = inner_rc;
            centered.top = std::max(inner_rc.top, (inner_rc.top + inner_rc.bottom - text_h) / 2);
            ::DrawTextW(target_dc, msg, -1, &centered, DT_CENTER | DT_WORDBREAK);
            ::SelectObject(target_dc, old_font);
        }
    }

    // Crisp 2-layer high-contrast frame (outer dark hairline + inner bright accent) so the card
    // stands out sharply without relying on OS SysShadow (which leaks into fixed-screen captures).
    UniqueBrush outer_hairline(::CreateSolidBrush(RGB(15, 23, 42)));
    RECT outer_rc{0, 0, cw, ch};
    ::FrameRect(target_dc, &outer_rc, outer_hairline.Get());

    UniqueBrush border_brush(::CreateSolidBrush(border_rgb));
    RECT accent_rc{1, 1, std::max(1, cw - 1), std::max(1, ch - 1)};
    ::FrameRect(target_dc, &accent_rc, border_brush.Get());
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

        case WM_SIZE:
            if (!suppress_wm_size_sync_) {
                SyncDwmThumbnailProperties();
            }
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
