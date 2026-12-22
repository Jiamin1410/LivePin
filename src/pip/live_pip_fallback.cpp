#include "livepin/pip/live_pip_window.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "livepin/platform/win32_dpi.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace livepin {
namespace {

constexpr UINT_PTR kFallbackCaptureTimerId = 0x5201;
constexpr UINT_PTR kWatchTimerId = 0x5202;
constexpr UINT_PTR kPulseTimerId = 0x5203;
constexpr UINT kFallbackFrameIntervalMs = 33;  // ~30 FPS low-overhead fallback
constexpr UINT kWatchIntervalMs = 1000;        // 1 Hz low-CPU region change watch
constexpr UINT kPulseIntervalMs = 240;         // Alert border flash interval

}  // namespace

void LivePipWindow::StartOrStopFallbackTimer() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    const bool want_timer = (mode_ == PipProjectionMode::kFixedScreenCapture) && !frozen_ && !hidden_by_boss_key_;
    if (want_timer && !timer_armed_) {
        ::SetTimer(hwnd_.Get(), kFallbackCaptureTimerId, kFallbackFrameIntervalMs, nullptr);
        timer_armed_ = true;
    } else if (!want_timer && timer_armed_) {
        ::KillTimer(hwnd_.Get(), kFallbackCaptureTimerId);
        timer_armed_ = false;
    }
}

void LivePipWindow::StartOrStopWatchTimer() noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    const bool want_watch = (watch_detector_.Mode() != PipWatchMode::kOff) && !frozen_ && !hidden_by_boss_key_;
    if (want_watch && !watch_timer_armed_) {
        ::SetTimer(hwnd_.Get(), kWatchTimerId, kWatchIntervalMs, nullptr);
        watch_timer_armed_ = true;
    } else if (!want_watch && watch_timer_armed_) {
        ::KillTimer(hwnd_.Get(), kWatchTimerId);
        watch_timer_armed_ = false;
    }
}

void LivePipWindow::TriggerAlertBorderPulse() noexcept {
    if (!hwnd_.IsValid()) return;
    pulse_steps_remaining_ = 6;  // 3 full Amber <-> Steady flashes
    pulse_highlight_on_ = true;
    UpdateNativeBorderColor();
    if (!pulse_timer_armed_) {
        ::SetTimer(hwnd_.Get(), kPulseTimerId, kPulseIntervalMs, nullptr);
        pulse_timer_armed_ = true;
    }
}

void LivePipWindow::RunWatchTick() noexcept {
    if (watch_detector_.Mode() == PipWatchMode::kOff || frozen_ || hidden_by_boss_key_ ||
        source_state_ != PipSourceState::kActive) {
        return;
    }
    PipFrameSnapshot snap{};
    // Disable screen fallback for watch ticks so occluded windows never false-trigger on overlapping apps
    if (!CaptureCurrentFrameBgra(&snap, false) || snap.bgra_pixels.empty() ||
        snap.width <= 0 || snap.height <= 0) {
        return;
    }
    if (watch_prev_size_.width == snap.width &&
        watch_prev_size_.height == snap.height &&
        watch_prev_pixels_.size() == snap.bgra_pixels.size()) {
        const double ratio = ComputeBgraRegionChangeRatio(
            watch_prev_pixels_.data(),
            snap.bgra_pixels.data(),
            snap.width,
            snap.height,
            snap.width * 4);
        const RegionWatchEvent ev = watch_detector_.OnFrameDiff(ratio, ::GetTickCount64());
        if (ev != RegionWatchEvent::kNone) {
            TriggerAlertBorderPulse();
            if (on_watch_alert_) {
                on_watch_alert_(session_id_, ev);
            }
        }
    }
    watch_prev_size_ = PhysicalSize{snap.width, snap.height};
    watch_prev_pixels_ = std::move(snap.bgra_pixels);
}

void LivePipWindow::ActivateFallbackSurface(const PhysicalRect& bounds) noexcept {
    if (!hwnd_.IsValid()) {
        return;
    }
    LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE) | WS_EX_LAYERED;
    if (click_through_) {
        ex |= WS_EX_TRANSPARENT;
    }
    ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex);
    if (mode_ == PipProjectionMode::kFixedScreenCapture) {
        ::SetWindowDisplayAffinity(hwnd_.Get(), WDA_EXCLUDEFROMCAPTURE);
        if (!frozen_) {
            CaptureFallbackFrame();
        }
    }
    PresentFallbackAtomic(bounds);
    if (!hidden_by_boss_key_) {
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
    }
    StartOrStopFallbackTimer();
    StartOrStopWatchTimer();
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
        bmi.bmiHeader.biHeight = -sh;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* raw_bits = nullptr;
        fallback_bmp_.Reset(::CreateDIBSection(screen_dc.Get(), &bmi, DIB_RGB_COLORS, &raw_bits, nullptr, 0));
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
        fallback_dc_.Get(), 0, 0, sw, sh,
        screen_dc.Get(), fixed_screen_source_rect_.x, fixed_screen_source_rect_.y,
        SRCCOPY);
    ::SelectObject(fallback_dc_.Get(), old_bmp);
    if (!ok) {
        return false;
    }
    ::GdiFlush();

    if (!newly_allocated &&
        prev_fallback_pixels_.size() == total_bytes &&
        std::memcmp(prev_fallback_pixels_.data(), fallback_pixels_, total_bytes) == 0) {
        return false;
    }
    prev_fallback_pixels_.resize(total_bytes);
    std::memcpy(prev_fallback_pixels_.data(), fallback_pixels_, total_bytes);
    return true;
}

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
    BLENDFUNCTION bf{AC_SRC_OVER, 0, OpacityPercentToAlphaByte(EffectiveOpacityPercent()), 0};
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
    const COLORREF border_rgb = CurrentBorderColor();

    UniqueBrush outer_hairline(::CreateSolidBrush(RGB(15, 23, 42)));
    RECT outer_rc{0, 0, cw, ch};
    ::FrameRect(hdc, &outer_rc, outer_hairline.Get());

    UniqueBrush border_brush(::CreateSolidBrush(border_rgb));
    RECT accent_rc{1, 1, std::max(1, cw - 1), std::max(1, ch - 1)};
    ::FrameRect(hdc, &accent_rc, border_brush.Get());
}

void LivePipWindow::PaintWindow(HDC hdc) noexcept {
    if (UseLayeredAtomicSurface() || using_no_redirection_) {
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
    const COLORREF border_rgb = CurrentBorderColor();

    const RECT inner_rc{
        kBorderThicknessPx,
        kBorderThicknessPx,
        std::max<LONG>(kBorderThicknessPx, cw - kBorderThicknessPx),
        std::max<LONG>(kBorderThicknessPx, ch - kBorderThicknessPx)};

    const bool has_frozen_image =
        (frozen_ && frozen_dc_.IsValid() && frozen_bmp_.IsValid() &&
         frozen_size_.width > 0 && frozen_size_.height > 0);
    const bool has_fallback_image =
        (mode_ == PipProjectionMode::kFixedScreenCapture &&
         fallback_dc_.IsValid() &&
         fallback_bmp_.IsValid());

    if (has_frozen_image) {
        HGDIOBJ old_bmp = ::SelectObject(frozen_dc_.Get(), frozen_bmp_.Get());
        ::SetStretchBltMode(target_dc, HALFTONE);
        ::SetBrushOrgEx(target_dc, 0, 0, nullptr);
        ::StretchBlt(
            target_dc,
            inner_rc.left,
            inner_rc.top,
            inner_rc.right - inner_rc.left,
            inner_rc.bottom - inner_rc.top,
            frozen_dc_.Get(),
            0,
            0,
            frozen_size_.width,
            frozen_size_.height,
            SRCCOPY);
        ::SelectObject(frozen_dc_.Get(), old_bmp);

        // Crisp subtle amber "已冻结" badge in top-right corner so user never mistakes it for live feed
        if ((inner_rc.right - inner_rc.left) >= 64 && (inner_rc.bottom - inner_rc.top) >= 28) {
            const int bw = 48;
            const int bh = 18;
            RECT badge_rc{inner_rc.right - bw - 4, inner_rc.top + 4, inner_rc.right - 4, inner_rc.top + 4 + bh};
            UniqueBrush badge_bg(::CreateSolidBrush(RGB(180, 83, 9)));
            ::FillRect(target_dc, &badge_rc, badge_bg.Get());
            UniqueFont bf(::CreateFontW(
                -11, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
            HGDIOBJ old_f = ::SelectObject(target_dc, bf.Get());
            ::SetBkMode(target_dc, TRANSPARENT);
            ::SetTextColor(target_dc, RGB(255, 251, 235));
            ::DrawTextW(target_dc, L"\u5DF2\u51BB\u7ED3", -1, &badge_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            ::SelectObject(target_dc, old_f);
        }
    } else if (has_fallback_image) {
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

    UniqueBrush outer_hairline(::CreateSolidBrush(RGB(15, 23, 42)));
    RECT outer_rc{0, 0, cw, ch};
    ::FrameRect(target_dc, &outer_rc, outer_hairline.Get());

    UniqueBrush border_brush(::CreateSolidBrush(border_rgb));
    RECT accent_rc{1, 1, std::max(1, cw - 1), std::max(1, ch - 1)};
    ::FrameRect(target_dc, &accent_rc, border_brush.Get());
}

}  // namespace livepin
