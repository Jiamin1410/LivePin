#include "livepin/gif/gif_recorder_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "livepin/core/i18n.h"
#include "livepin/platform/win32_dpi.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace livepin {
namespace {

constexpr wchar_t kFrameClass[] = L"LivePin.GifHudFrame.v1";
constexpr wchar_t kCapsuleClass[] = L"LivePin.GifHudCapsule.v1";
constexpr UINT_PTR kTimerAnimId = 0x5401;
constexpr UINT_PTR kTimerToastHideId = 0x5402;
constexpr int32_t kFrameOutsetPx = 3;
constexpr int32_t kFrameBorderPx = 2;

void PutPremulPixel(uint8_t* bits, int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) {
        return;
    }
    uint8_t* p = bits + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
    p[0] = static_cast<uint8_t>((static_cast<uint32_t>(b) * a + 127u) / 255u);
    p[1] = static_cast<uint8_t>((static_cast<uint32_t>(g) * a + 127u) / 255u);
    p[2] = static_cast<uint8_t>((static_cast<uint32_t>(r) * a + 127u) / 255u);
    p[3] = a;
}

bool PtInRectPx(const RECT& r, POINT pt) noexcept {
    return pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
}

}  // namespace

GifRecorderHud::~GifRecorderHud() noexcept {
    Shutdown();
}

Status GifRecorderHud::Initialize(HINSTANCE hinstance) noexcept {
    hinstance_ = hinstance;

    WNDCLASSEXW wcf{};
    wcf.cbSize = sizeof(wcf);
    wcf.lpfnWndProc = &GifRecorderHud::FrameWndProc;
    wcf.hInstance = hinstance_;
    wcf.lpszClassName = kFrameClass;
    if (::RegisterClassExW(&wcf) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register GifHudFrame class", ::GetLastError());
    }

    WNDCLASSEXW wcc{};
    wcc.cbSize = sizeof(wcc);
    wcc.lpfnWndProc = &GifRecorderHud::CapsuleWndProc;
    wcc.hInstance = hinstance_;
    wcc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wcc.lpszClassName = kCapsuleClass;
    if (::RegisterClassExW(&wcc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register GifHudCapsule class", ::GetLastError());
    }
    return Status::Ok();
}

void GifRecorderHud::Shutdown() noexcept {
    Hide();
    frame_hwnd_.Reset();
    capsule_hwnd_.Reset();
}

void GifRecorderHud::SetCallbacks(ElapsedProvider elapsed, ActionCallback on_stop, ActionCallback on_cancel) {
    elapsed_ = std::move(elapsed);
    on_stop_ = std::move(on_stop);
    on_cancel_ = std::move(on_cancel);
}

int GifRecorderHud::Scale(int dip) const noexcept {
    return static_cast<int>(std::lround(static_cast<double>(dip) * DpiScaleFactor(dpi_)));
}

Status GifRecorderHud::ShowRecording(const PhysicalRect& region) noexcept {
    if (hinstance_ == nullptr || region.IsEmpty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid HUD state or region");
    }

    Hide();
    region_ = region;
    tick_ = 0;
    hover_ = HitPart::kNone;
    mode_ = CapsuleMode::kRecording;

    const auto monitors = EnumerateDisplayMonitors();
    const int mi = FindMonitorIndexForRect(region_, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();

    // 1. Outset breathing dashed border window (fully transparent interior + WDA_EXCLUDEFROMCAPTURE)
    HWND fhwnd = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kFrameClass,
        L"LivePinGifFrame",
        WS_POPUP,
        region_.x - kFrameOutsetPx,
        region_.y - kFrameOutsetPx,
        region_.width + kFrameOutsetPx * 2,
        region_.height + kFrameOutsetPx * 2,
        nullptr, nullptr, hinstance_, this);
    if (fhwnd == nullptr) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create GIF HUD frame", ::GetLastError());
    }
    frame_hwnd_.Reset(fhwnd);
    ::SetWindowDisplayAffinity(fhwnd, WDA_EXCLUDEFROMCAPTURE);
    PresentFrameWindow(region_);
    ::ShowWindow(fhwnd, SW_SHOWNOACTIVATE);

    // 2. Non-activating control capsule window (also WDA_EXCLUDEFROMCAPTURE)
    const int cap_w = Scale(216);
    const int cap_h = Scale(36);
    HWND chwnd = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kCapsuleClass,
        L"LivePinGifCapsule",
        WS_POPUP,
        0, 0, cap_w, cap_h,
        nullptr, nullptr, hinstance_, this);
    if (chwnd == nullptr) {
        frame_hwnd_.Reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create GIF HUD capsule", ::GetLastError());
    }
    capsule_hwnd_.Reset(chwnd);
    ::SetWindowDisplayAffinity(chwnd, WDA_EXCLUDEFROMCAPTURE);
    PositionCapsule(cap_w, cap_h);
    ::ShowWindow(chwnd, SW_SHOWNOACTIVATE);
    ::InvalidateRect(chwnd, nullptr, FALSE);
    ::SetTimer(chwnd, kTimerAnimId, 100, nullptr);
    return Status::Ok();
}

void GifRecorderHud::ShowEncoding() noexcept {
    frame_hwnd_.Reset();
    if (!capsule_hwnd_.IsValid()) {
        return;
    }
    ::KillTimer(capsule_hwnd_.Get(), kTimerAnimId);
    mode_ = CapsuleMode::kEncoding;
    hover_ = HitPart::kNone;
    const int cap_w = Scale(168);
    const int cap_h = Scale(36);
    PositionCapsule(cap_w, cap_h);
    ::InvalidateRect(capsule_hwnd_.Get(), nullptr, FALSE);
}

void GifRecorderHud::ShowCompletion(const std::wstring& text, bool success, UINT visible_ms) noexcept {
    frame_hwnd_.Reset();
    mode_ = CapsuleMode::kToast;
    toast_text_ = text;
    toast_success_ = success;
    hover_ = HitPart::kNone;

    if (!capsule_hwnd_.IsValid() && hinstance_ != nullptr) {
        HWND chwnd = ::CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kCapsuleClass,
            L"LivePinGifToast",
            WS_POPUP,
            0, 0, 10, 10,
            nullptr, nullptr, hinstance_, this);
        if (chwnd != nullptr) {
            capsule_hwnd_.Reset(chwnd);
            ::SetWindowDisplayAffinity(chwnd, WDA_EXCLUDEFROMCAPTURE);
        }
    }
    if (!capsule_hwnd_.IsValid()) {
        return;
    }

    ::KillTimer(capsule_hwnd_.Get(), kTimerAnimId);
    ::KillTimer(capsule_hwnd_.Get(), kTimerToastHideId);

    // Place completion toast neatly in bottom-right corner of current monitor work area
    const auto monitors = EnumerateDisplayMonitors();
    const int mi = FindMonitorIndexForRect(region_, monitors.data(), monitors.size());
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area
                                      : (!monitors.empty() ? monitors[0].work_area : PhysicalRect{0, 0, 1920, 1040});
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();

    const int toast_w = std::clamp(Scale(static_cast<int>(text.size()) * 9 + 56), Scale(240), Scale(440));
    const int toast_h = Scale(40);
    const int margin = Scale(20);
    const int tx = wa.Right() - toast_w - margin;
    const int ty = wa.Bottom() - toast_h - margin;

    ::SetWindowPos(capsule_hwnd_.Get(), HWND_TOPMOST, tx, ty, toast_w, toast_h, SWP_NOACTIVATE);
    ::ShowWindow(capsule_hwnd_.Get(), SW_SHOWNOACTIVATE);
    ::InvalidateRect(capsule_hwnd_.Get(), nullptr, FALSE);
    ::SetTimer(capsule_hwnd_.Get(), kTimerToastHideId, visible_ms, nullptr);
}

void GifRecorderHud::Hide() noexcept {
    if (capsule_hwnd_.IsValid()) {
        ::KillTimer(capsule_hwnd_.Get(), kTimerAnimId);
        ::KillTimer(capsule_hwnd_.Get(), kTimerToastHideId);
    }
    frame_hwnd_.Reset();
    capsule_hwnd_.Reset();
    mode_ = CapsuleMode::kHidden;
    hover_ = HitPart::kNone;
}

bool GifRecorderHud::IsVisible() const noexcept {
    return mode_ != CapsuleMode::kHidden && (frame_hwnd_.IsValid() || capsule_hwnd_.IsValid());
}

bool GifRecorderHud::PresentFrameWindow(const PhysicalRect& region) noexcept {
    if (!frame_hwnd_.IsValid()) {
        return false;
    }
    const int w = region.width + kFrameOutsetPx * 2;
    const int h = region.height + kFrameOutsetPx * 2;
    ScopedWindowDc sdc(nullptr);
    if (!sdc.IsValid()) {
        return false;
    }
    UniqueMemoryDc mdc(::CreateCompatibleDC(sdc.Get()));
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    UniqueBitmap bmp(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
    if (!mdc.IsValid() || !bmp.IsValid() || raw == nullptr) {
        return false;
    }
    auto* bits = static_cast<uint8_t*>(raw);

    // Smooth breathing alpha [165..255] + marching dashed pattern strictly outside region.
    const double phase = 0.5 + 0.5 * std::sin(static_cast<double>(tick_) * 0.35);
    const uint8_t alpha = static_cast<uint8_t>(165.0 + 90.0 * phase);
    const int dash_shift = static_cast<int>(tick_ * 2u);

    auto draw_edge = [&](int x, int y, int dist) {
        const bool is_dash = (((dist + dash_shift) / 8) & 1) == 0;
        if (is_dash) {
            PutPremulPixel(bits, w, h, x, y, 239, 68, 68, alpha);
        } else {
            PutPremulPixel(bits, w, h, x, y, 248, 250, 252, static_cast<uint8_t>(alpha * 3u / 4u));
        }
    };

    for (int t = 0; t < kFrameBorderPx; ++t) {
        for (int x = 0; x < w; ++x) {
            draw_edge(x, t, x);
            draw_edge(x, h - 1 - t, x);
        }
        for (int y = 0; y < h; ++y) {
            draw_edge(t, y, y);
            draw_edge(w - 1 - t, y, y);
        }
    }

    HGDIOBJ old_bmp = ::SelectObject(mdc.Get(), bmp.Get());
    POINT pt_dst{region.x - kFrameOutsetPx, region.y - kFrameOutsetPx};
    SIZE sz_dst{w, h};
    POINT pt_src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ::UpdateLayeredWindow(frame_hwnd_.Get(), sdc.Get(), &pt_dst, &sz_dst, mdc.Get(), &pt_src, 0, &bf, ULW_ALPHA);
    ::SelectObject(mdc.Get(), old_bmp);
    return true;
}

void GifRecorderHud::PositionCapsule(int width, int height) noexcept {
    if (!capsule_hwnd_.IsValid()) {
        return;
    }
    const auto monitors = EnumerateDisplayMonitors();
    const int mi = FindMonitorIndexForRect(region_, monitors.data(), monitors.size());
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area
                                      : (!monitors.empty() ? monitors[0].work_area : PhysicalRect{0, 0, 1920, 1040});
    const int gap = Scale(8);
    int cx = region_.x + (region_.width - width) / 2;
    int cy = region_.Bottom() + gap;
    if (cy + height > wa.Bottom()) {
        cy = region_.y - height - gap;
    }
    if (cy < wa.y) {
        cy = wa.Bottom() - height - Scale(12);
    }
    cx = std::clamp(cx, wa.x + 4, std::max(wa.x + 4, wa.Right() - width - 4));
    cy = std::clamp(cy, wa.y + 4, std::max(wa.y + 4, wa.Bottom() - height - 4));
    ::SetWindowPos(capsule_hwnd_.Get(), HWND_TOPMOST, cx, cy, width, height, SWP_NOACTIVATE);
}

void GifRecorderHud::PaintCapsule(HDC hdc) noexcept {
    RECT rc{};
    ::GetClientRect(capsule_hwnd_.Get(), &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    UniqueMemoryDc mem(::CreateCompatibleDC(hdc));
    UniqueBitmap bmp(::CreateCompatibleBitmap(hdc, w, h));
    HGDIOBJ old_bmp = ::SelectObject(mem.Get(), bmp.Get());

    UniqueBrush bg(::CreateSolidBrush(RGB(18, 22, 29)));
    ::FillRect(mem.Get(), &rc, bg.Get());

    const COLORREF border_c = (mode_ == CapsuleMode::kToast && toast_success_)
        ? RGB(59, 130, 246)
        : (mode_ == CapsuleMode::kToast ? RGB(239, 68, 68) : RGB(51, 65, 85));
    UniqueBrush bdr(::CreateSolidBrush(border_c));
    ::FrameRect(mem.Get(), &rc, bdr.Get());

    const int font_h = -Scale(13);
    UniqueFont font(::CreateFontW(
        font_h, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    HGDIOBJ old_font = ::SelectObject(mem.Get(), font.Get());
    ::SetBkMode(mem.Get(), TRANSPARENT);

    if (mode_ == CapsuleMode::kRecording) {
        // Pulsing REC indicator dot
        const int dot_r = Scale(4);
        const int dot_cx = Scale(14);
        const int dot_cy = h / 2;
        const COLORREF dot_c = ((tick_ / 5u) & 1u) ? RGB(239, 68, 68) : RGB(153, 27, 27);
        UniqueBrush dot_br(::CreateSolidBrush(dot_c));
        UniquePen dot_pen(::CreatePen(PS_SOLID, 1, dot_c));
        HGDIOBJ ob = ::SelectObject(mem.Get(), dot_br.Get());
        HGDIOBJ op = ::SelectObject(mem.Get(), dot_pen.Get());
        ::Ellipse(mem.Get(), dot_cx - dot_r, dot_cy - dot_r, dot_cx + dot_r, dot_cy + dot_r);
        ::SelectObject(mem.Get(), op);
        ::SelectObject(mem.Get(), ob);

        const double sec = elapsed_ ? elapsed_() : 0.0;
        const int mins = static_cast<int>(sec) / 60;
        const double rem = sec - static_cast<double>(mins * 60);
        wchar_t tbuf[32]{};
        std::swprintf(tbuf, 32, L"%02d:%04.1f", mins, rem);
        RECT trc{Scale(26), 0, Scale(94), h};
        ::SetTextColor(mem.Get(), RGB(241, 245, 249));
        ::DrawTextW(mem.Get(), tbuf, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        stop_rc_ = RECT{Scale(100), Scale(5), Scale(172), h - Scale(5)};
        cancel_rc_ = RECT{Scale(178), Scale(5), w - Scale(6), h - Scale(5)};

        UniqueBrush stop_br(::CreateSolidBrush(hover_ == HitPart::kStop ? RGB(220, 38, 38) : RGB(239, 68, 68)));
        ::FillRect(mem.Get(), &stop_rc_, stop_br.Get());
        ::SetTextColor(mem.Get(), RGB(255, 255, 255));
        ::DrawTextW(mem.Get(), Tr(L"\u25A0 \u505C\u6B62", L"\u25A0 Stop"), -1, &stop_rc_, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        UniqueBrush can_br(::CreateSolidBrush(hover_ == HitPart::kCancel ? RGB(51, 65, 85) : RGB(30, 41, 59)));
        ::FillRect(mem.Get(), &cancel_rc_, can_br.Get());
        ::SetTextColor(mem.Get(), RGB(203, 213, 225));
        ::DrawTextW(mem.Get(), L"\u2715", -1, &cancel_rc_, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (mode_ == CapsuleMode::kEncoding) {
        stop_rc_ = RECT{};
        cancel_rc_ = RECT{};
        ::SetTextColor(mem.Get(), RGB(148, 163, 184));
        ::DrawTextW(mem.Get(), Tr(L"\u6B63\u5728\u5C01\u88C5 GIF\u2026", L"Encoding GIF..."), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (mode_ == CapsuleMode::kToast) {
        stop_rc_ = RECT{};
        cancel_rc_ = RECT{};
        ::SetTextColor(mem.Get(), toast_success_ ? RGB(147, 197, 253) : RGB(252, 165, 165));
        ::DrawTextW(mem.Get(), toast_text_.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    ::SelectObject(mem.Get(), old_font);
    ::BitBlt(hdc, 0, 0, w, h, mem.Get(), 0, 0, SRCCOPY);
    ::SelectObject(mem.Get(), old_bmp);
}

GifRecorderHud::HitPart GifRecorderHud::HitTestCapsule(POINT client_pt) const noexcept {
    if (mode_ != CapsuleMode::kRecording) {
        return HitPart::kNone;
    }
    if (PtInRectPx(stop_rc_, client_pt)) {
        return HitPart::kStop;
    }
    if (PtInRectPx(cancel_rc_, client_pt)) {
        return HitPart::kCancel;
    }
    return HitPart::kNone;
}

LRESULT CALLBACK GifRecorderHud::FrameWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK GifRecorderHud::CapsuleWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    GifRecorderHud* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<GifRecorderHud*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<GifRecorderHud*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return (self != nullptr) ? self->HandleCapsuleMessage(hwnd, msg, wparam, lparam)
                             : ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT GifRecorderHud::HandleCapsuleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            PaintCapsule(hdc);
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wparam == kTimerAnimId && mode_ == CapsuleMode::kRecording) {
                tick_++;
                PresentFrameWindow(region_);
                ::InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wparam == kTimerToastHideId) {
                Hide();
                return 0;
            }
            break;

        case WM_MOUSEMOVE: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            const HitPart next = HitTestCapsule(pt);
            if (next != hover_) {
                hover_ = next;
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (mode_ == CapsuleMode::kToast) {
                Hide();
                return 0;
            }
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            const HitPart part = HitTestCapsule(pt);
            if (part == HitPart::kStop && on_stop_) {
                on_stop_();
            } else if (part == HitPart::kCancel && on_cancel_) {
                on_cancel_();
            }
            return 0;
        }

        case WM_DESTROY:
            if (capsule_hwnd_.Get() == hwnd) {
                (void)capsule_hwnd_.Release();
            }
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
