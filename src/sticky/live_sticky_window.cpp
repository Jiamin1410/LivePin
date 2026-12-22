#include "livepin/sticky/live_sticky_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

#include "livepin/core/pip_math.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/sticky_clipboard.h"

namespace livepin {
namespace {

constexpr wchar_t kStickyWindowClass[] = L"LivePin.LiveStickyWindow.v1";
constexpr UINT_PTR kTimerStatusHideId = 0x5601;

PhysicalRect QueryRectPx(HWND hwnd) noexcept {
    RECT rc{};
    if (hwnd != nullptr && ::IsWindow(hwnd) && ::GetWindowRect(hwnd, &rc)) {
        return PhysicalRect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
    }
    return PhysicalRect{};
}

}  // namespace

LiveStickyWindow::~LiveStickyWindow() noexcept {
    Destroy();
}

Status LiveStickyWindow::EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &LiveStickyWindow::WndProc;
    wc.hInstance = hinstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kStickyWindowClass;
    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register LiveStickyWindow class", ::GetLastError());
    }
    return Status::Ok();
}

Status LiveStickyWindow::Create(
    HINSTANCE hinstance,
    D2dSharedResources* d2d_shared,
    OcrEngineManager* ocr_manager,
    StickyCreateOptions options,
    CloseCallback on_close) {
    if (options.image_width <= 0 || options.image_height <= 0 ||
        options.bgra_pixels.size() < static_cast<size_t>(options.image_width) * static_cast<size_t>(options.image_height) * 4u) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid sticky bitmap data");
    }

    Destroy();
    if (Status cls = EnsureWindowClassRegistered(hinstance); !cls.ok()) {
        return cls;
    }

    session_id_ = options.session_id;
    hinstance_ = hinstance;
    d2d_shared_ = d2d_shared;
    ocr_manager_ = ocr_manager;
    on_close_ = std::move(on_close);
    image_bgra_ = std::move(options.bgra_pixels);
    img_w_ = options.image_width;
    img_h_ = options.image_height;
    snap_threshold_px_ = std::clamp(options.snap_threshold_px, 0, 64);
    translation_cfg_ = std::move(options.translation_config);
    scale_ = 1.0f;
    opacity_percent_ = 100;
    cancel_workers_.store(false, std::memory_order_relaxed);

    const auto monitors = EnumerateDisplayMonitors();
    const int mi = FindMonitorIndexForRect(options.source_rect, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{};

    const int32_t tb_h = static_cast<int32_t>(std::lround(ScaleDip(static_cast<float>(kToolbarHeightDip))));
    const int32_t min_w = static_cast<int32_t>(std::lround(ScaleDip(104.0f)));
    const int32_t win_w = std::max(min_w, img_w_ + kFramePadPx * 2);
    const int32_t win_h = std::max<int32_t>(64, img_h_ + kFramePadPx * 2 + tb_h);

    PhysicalRect bounds{options.source_rect.x - kFramePadPx + 14, options.source_rect.y - kFramePadPx + 14, win_w, win_h};
    if (!wa.IsEmpty() && bounds.width <= wa.width && bounds.height <= wa.height) {
        bounds = ClampRectToBounds(bounds, wa);
    }

    HWND hwnd = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kStickyWindowClass,
        L"LivePin Sticky",
        WS_POPUP,
        bounds.x, bounds.y, bounds.width, bounds.height,
        nullptr, nullptr, hinstance_, this);
    if (hwnd == nullptr) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create LiveStickyWindow", ::GetLastError());
    }
    hwnd_.Reset(hwnd);

    const BOOL disable_trans = TRUE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disable_trans, sizeof(disable_trans));
    ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Render();
    return Status::Ok();
}

void LiveStickyWindow::JoinWorkers() noexcept {
    cancel_workers_.store(true, std::memory_order_release);
    if (ocr_thread_.IsValid()) {
        ::WaitForSingleObject(ocr_thread_.Get(), 5000);
        ocr_thread_.Reset();
    }
    if (trans_thread_.IsValid()) {
        ::WaitForSingleObject(trans_thread_.Get(), 15000);
        trans_thread_.Reset();
    }
}

void LiveStickyWindow::Destroy() noexcept {
    JoinWorkers();
    if (hwnd_.IsValid()) {
        ::KillTimer(hwnd_.Get(), kTimerStatusHideId);
    }
    DiscardRenderTarget();
    hwnd_.Reset();
    dragging_window_ = false;
    selecting_text_ = false;
}

LRESULT CALLBACK LiveStickyWindow::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    LiveStickyWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<LiveStickyWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<LiveStickyWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return (self != nullptr) ? self->HandleMessage(hwnd, msg, wparam, lparam)
                             : ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT LiveStickyWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND: return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd, &ps);
            Render();
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wparam == kTimerStatusHideId) {
                ::KillTimer(hwnd, kTimerStatusHideId);
                status_visible_ = false;
                Render();
                return 0;
            }
            break;

        case kMsgOcrCompleted: {
            ocr_running_ = false;
            Result<OcrDocument> res = Result<OcrDocument>::Err(ErrorCode::kNotFound, "");
            {
                ScopedSrwLock g(result_lock_);
                res = std::move(async_ocr_result_);
            }
            if (res.ok()) {
                ocr_doc_ = res.TakeValue();
                ocr_ready_ = true;
                const PendingOcrAction act = pending_action_;
                pending_action_ = PendingOcrAction::kNone;
                ExecutePostOcrAction(act);
            } else {
                pending_action_ = PendingOcrAction::kNone;
                ShowBannerStatus(Utf8ToWideLossy(res.status().message), 3000);
            }
            return 0;
        }

        case kMsgTranslationCompleted: {
            translation_running_ = false;
            Result<std::vector<std::string>> res = Result<std::vector<std::string>>::Err(ErrorCode::kNotFound, "");
            {
                ScopedSrwLock g(result_lock_);
                res = std::move(async_trans_result_);
            }
            if (res.ok()) {
                const auto& translated = res.value();
                for (size_t i = 0; i < paragraphs_.size() && i < translated.size(); ++i) {
                    paragraphs_[i].translated_text = translated[i];
                }
                translation_ready_ = true;
                show_translation_ = true;
                ShowBannerStatus(L"\u2713 \u7FFB\u8BD1\u5B8C\u6210 (\u6309\u4F4F\u7A7A\u683C\u952E\u900F\u89C6\u539F\u6587)", 2400);
            } else {
                ShowBannerStatus(Utf8ToWideLossy(res.status().message), 3500);
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT) {
                POINT pt{};
                ::GetCursorPos(&pt);
                ::ScreenToClient(hwnd, &pt);
                if (HitTestToolbar(pt) != ToolbarBtn::kNone) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                float ix = 0.0f, iy = 0.0f;
                if (live_text_active_ && ocr_ready_ && (!show_translation_ || peek_original_) &&
                    ScreenToImageCoords(pt.x, pt.y, &ix, &iy) && IsPointOverOcrText(ocr_doc_, ix, iy)) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
                ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            ::SetFocus(hwnd);
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (HitTestToolbar(pt) != ToolbarBtn::kNone) return 0;

            float ix = 0.0f, iy = 0.0f;
            if (live_text_active_ && ocr_ready_ && (!show_translation_ || peek_original_) &&
                ScreenToImageCoords(pt.x, pt.y, &ix, &iy)) {
                const TextCaret hit = HitTestOcrCaret(ocr_doc_, ix, iy, false);
                if (hit.IsValid()) {
                    selecting_text_ = true;
                    selection_.anchor = hit;
                    selection_.focus = hit;
                    ::SetCapture(hwnd);
                    Render();
                    return 0;
                }
                if (!selection_.IsEmpty()) {
                    selection_.Clear();
                    Render();
                }
            }
            ::SetCapture(hwnd);
            POINT spt{};
            ::GetCursorPos(&spt);
            dragging_window_ = true;
            drag_cursor_start_ = PhysicalPoint{spt.x, spt.y};
            drag_win_start_ = QueryRectPx(hwnd);
            return 0;
        }

        case WM_MOUSEMOVE: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (selecting_text_) {
                float ix = 0.0f, iy = 0.0f;
                (void)ScreenToImageCoords(pt.x, pt.y, &ix, &iy);
                const TextCaret next = HitTestOcrCaret(ocr_doc_, ix, iy, true);
                if (next.IsValid() && next != selection_.focus) {
                    selection_.focus = next;
                    Render();
                }
                return 0;
            }
            if (dragging_window_) {
                POINT spt{};
                ::GetCursorPos(&spt);
                PhysicalRect next = drag_win_start_;
                next.x += (spt.x - drag_cursor_start_.x);
                next.y += (spt.y - drag_cursor_start_.y);
                next = SnapRectToWorkAreaEdges(next, CurrentMonitorWorkArea(), snap_threshold_px_);
                ::SetWindowPos(hwnd, HWND_TOPMOST, next.x, next.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            }
            const ToolbarBtn hb = HitTestToolbar(pt);
            if (hb != hover_btn_) {
                hover_btn_ = hb;
                Render();
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (selecting_text_) {
                selecting_text_ = false;
                if (::GetCapture() == hwnd) ::ReleaseCapture();
                return 0;
            }
            if (dragging_window_) {
                dragging_window_ = false;
                if (::GetCapture() == hwnd) ::ReleaseCapture();
                return 0;
            }
            switch (HitTestToolbar(pt)) {
                case ToolbarBtn::kLiveText:
                    if (ocr_ready_ && live_text_active_) {
                        live_text_active_ = false;
                        selection_.Clear();
                        Render();
                    } else {
                        TriggerOcrAndThen(PendingOcrAction::kEnableLiveText);
                    }
                    break;
                case ToolbarBtn::kCopyAllText: TriggerOcrAndThen(PendingOcrAction::kCopyAllText); break;
                case ToolbarBtn::kTableExcel: TriggerOcrAndThen(PendingOcrAction::kTableExcel); break;
                case ToolbarBtn::kTableMarkdown: TriggerOcrAndThen(PendingOcrAction::kTableMarkdown); break;
                case ToolbarBtn::kTranslate: TriggerOcrAndThen(PendingOcrAction::kTranslate); break;
                case ToolbarBtn::kBilingualDrawer:
                    show_drawer_ = !show_drawer_;
                    ResizeWindowForLayout(
                        static_cast<int32_t>(std::lround(static_cast<double>(img_w_) * scale_)),
                        static_cast<int32_t>(std::lround(static_cast<double>(img_h_) * scale_)));
                    break;
                case ToolbarBtn::kCopyImage:
                    if (WriteStickyImageToClipboard(hwnd, image_bgra_.data(), img_w_, img_h_, img_w_ * 4).ok()) {
                        ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u9AD8\u6E05\u539F\u56FE");
                    }
                    break;
                case ToolbarBtn::kClose:
                    if (on_close_) on_close_(session_id_, false);
                    break;
                case ToolbarBtn::kMore: {
                    POINT spt = pt;
                    ::ClientToScreen(hwnd, &spt);
                    ShowContextMenu(spt);
                    break;
                }
                default: break;
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (HitTestToolbar(pt) == ToolbarBtn::kNone && on_close_) {
                on_close_(session_id_, false);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            const bool ctrl = (LOWORD(wparam) & MK_CONTROL) != 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            const int notches = (delta > 0) ? std::max(1, delta / WHEEL_DELTA) : std::min(-1, delta / WHEEL_DELTA);
            if (ctrl) {
                opacity_percent_ = StepPipOpacityPercent(opacity_percent_, notches);
                ApplyWindowOpacity();
            } else {
                ApplyZoomNotches(notches);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{};
            ::GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE && on_close_) {
                on_close_(session_id_, false);
                return 0;
            }
            if (wparam == VK_SPACE && translation_ready_ && show_translation_ && !peek_original_) {
                peek_original_ = true;
                Render();
                return 0;
            }
            if (wparam == 'T') {
                TriggerOcrAndThen(PendingOcrAction::kTranslate);
                return 0;
            }
            if (wparam == 'C' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                CopySelectionOrImage();
                return 0;
            }
            if (wparam == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0 && live_text_active_ && ocr_ready_ && !ocr_doc_.Empty()) {
                selection_.anchor = TextCaret{0, 0};
                const int32_t last_l = static_cast<int32_t>(ocr_doc_.lines.size()) - 1;
                selection_.focus = TextCaret{last_l, static_cast<int32_t>(ocr_doc_.lines[static_cast<size_t>(last_l)].text.size())};
                Render();
                return 0;
            }
            if (wparam == '0') {
                opacity_percent_ = 100;
                ApplyWindowOpacity();
                scale_ = 1.0f;
                ResizeWindowForLayout(img_w_, img_h_);
                return 0;
            }
            break;

        case WM_KEYUP:
            if (wparam == VK_SPACE && peek_original_) {
                peek_original_ = false;
                Render();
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
