#include "livepin/sticky/live_sticky_window.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "livepin/core/i18n.h"
#include "livepin/core/pip_math.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr wchar_t kStickyWindowClass[] = L"LivePin.LiveStickyWindow.v1";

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
    std::shared_ptr<OcrEngineManager> ocr_manager,
    StickyCreateOptions options,
    CloseCallback on_close,
    PrivacySyncCallback on_privacy_sync) {
    if (options.image_width <= 0 || options.image_height <= 0 ||
        options.bgra_pixels.size() < static_cast<size_t>(options.image_width) * static_cast<size_t>(options.image_height) * 4u) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid sticky bitmap data");
    }

    Destroy();
    if (Status cls = EnsureWindowClassRegistered(hinstance); !cls.ok()) {
        return cls;
    }

    session_id_ = options.session_id;
    recent_capture_id_ = options.recent_capture_id;
    hinstance_ = hinstance;
    d2d_shared_ = d2d_shared;
    ocr_manager_ = std::move(ocr_manager);
    on_close_ = std::move(on_close);
    on_privacy_sync_ = std::move(on_privacy_sync);
    alive_flag_ = std::make_shared<bool>(true);
    image_bgra_ = std::move(options.bgra_pixels);
    img_w_ = options.image_width;
    img_h_ = options.image_height;
    snap_threshold_px_ = std::clamp(options.snap_threshold_px, 0, 64);
    scale_ = 1.0f;
    opacity_percent_ = 100;
    active_tool_ = AnnotationTool::kNone;
    annotations_.Clear();
    ocr_ready_ = false;
    ocr_running_ = false;
    live_text_active_ = false;
    selection_.Clear();
    active_ocr_job_.reset();
    mouse_inside_ = false;
    toolbar_visible_ = true;
    toolbar_above_ = false;
    suppress_same_pos_reveal_ = false;
    last_mouse_client_pt_ = POINT{};
    suppressed_client_pt_ = POINT{};
    suppressed_screen_pt_ = POINT{};
    hover_btn_ = ToolbarBtn::kNone;
    toolbar_hits_.clear();

    const auto monitors = EnumerateDisplayMonitors();
    const int mi = FindMonitorIndexForRect(options.source_rect, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{};

    // Show toolbar right after capture for quick follow-up actions, then auto-hide after idle period.
    const int32_t min_w = static_cast<int32_t>(std::lround(ScaleDip(104.0f)));
    const int32_t init_w = std::max(min_w, img_w_ + kFramePadPx * 2);
    const int32_t tb_h = ComputeToolbarHeightPx(init_w);
    const PhysicalRect initial_img{options.source_rect.x + 14, options.source_rect.y + 14, img_w_, img_h_};
    const StickyChromePlacement placed = ComputeAnchoredStickyPlacement(
        initial_img, wa, kFramePadPx, min_w, tb_h, 0, true);
    toolbar_above_ = placed.toolbar_above;
    const PhysicalRect bounds = placed.window_bounds;

    HWND hwnd = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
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
    Render(&bounds);
    ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    ::SetTimer(hwnd, kTimerToolbarHideId, kToolbarIdleHideDelayMs, nullptr);
    return Status::Ok();
}

void LiveStickyWindow::JoinWorkers() noexcept {
    if (active_ocr_job_) {
        active_ocr_job_->cancelled.store(true, std::memory_order_release);
    }
    if (ocr_thread_.IsValid()) {
        // Brief non-janky grace wait; if OCR is still running, safely detach:
        // worker owns its own shared_ptr<OcrJobState> and never touches `this`.
        const DWORD wait_rc = ::WaitForSingleObject(ocr_thread_.Get(), 50);
        (void)wait_rc;
        ocr_thread_.Reset();
    }
    active_ocr_job_.reset();
    ocr_running_ = false;
}

void LiveStickyWindow::Destroy() noexcept {
    if (alive_flag_) {
        *alive_flag_ = false;
    }
    CancelInlineTextInput();
    JoinWorkers();
    if (hwnd_.IsValid()) {
        ::KillTimer(hwnd_.Get(), kTimerStatusHideId);
        ::KillTimer(hwnd_.Get(), kTimerToolbarHideId);
    }
    DiscardRenderTarget();
    hwnd_.Reset();
    dragging_window_ = false;
    selecting_text_ = false;
    drawing_annotation_ = false;
    mouse_inside_ = false;
    toolbar_visible_ = false;
    toolbar_above_ = false;
    suppress_same_pos_reveal_ = false;
    hover_btn_ = ToolbarBtn::kNone;
    toolbar_hits_.clear();
}

void LiveStickyWindow::SetHiddenByBossKey(bool hidden) noexcept {
    if (!hwnd_.IsValid()) return;
    if (hidden) {
        CommitInlineTextInput();
        ::KillTimer(hwnd_.Get(), kTimerToolbarHideId);
        mouse_inside_ = false;
        hover_btn_ = ToolbarBtn::kNone;
        if (toolbar_visible_ && !IsToolbarForcedVisible()) {
            SetToolbarVisible(false);
        }
        ::ShowWindow(hwnd_.Get(), SW_HIDE);
    } else {
        ::ShowWindow(hwnd_.Get(), SW_SHOWNOACTIVATE);
    }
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
            if (wparam == kTimerToolbarHideId) {
                ::KillTimer(hwnd, kTimerToolbarHideId);
                HideToolbarFromTimer();
                return 0;
            }
            break;

        case kMsgOcrCompleted: {
            ocr_running_ = false;
            std::shared_ptr<OcrJobState> job = active_ocr_job_;
            if (!job || job->cancelled.load(std::memory_order_acquire)) {
                ScheduleToolbarHideIfIdle();
                return 0;
            }
            Result<OcrDocument> res = Result<OcrDocument>::Err(ErrorCode::kNotFound, "");
            {
                ScopedSrwLock g(job->lock);
                res = std::move(job->result);
            }
            active_ocr_job_.reset();
            if (res.ok()) {
                ocr_doc_ = res.TakeValue();
                ocr_ready_ = true;
                if (ocr_doc_.Empty()) {
                    ShowBannerStatus(Tr(L"\u672A\u5728\u8D34\u7EB8\u4E2D\u68C0\u6D4B\u5230\u6587\u5B57", L"No text detected"));
                    ScheduleToolbarHideIfIdle();
                } else {
                    live_text_active_ = true;
                    if (!toolbar_visible_) {
                        SetToolbarVisible(true);
                    }
                    wchar_t msg_buf[96]{};
                    std::swprintf(
                        msg_buf, 96,
                        Tr(L"\u2713 \u5DF2\u8BC6\u522B %u \u884C\u6587\u5B57 (%.0f ms)\uFF0C\u8BF7\u5212\u9009\u540E Ctrl+C \u590D\u5236",
                           L"\u2713 Found %u lines (%.0f ms); drag to select, Ctrl+C to copy"),
                        static_cast<unsigned>(ocr_doc_.lines.size()), ocr_doc_.elapsed_ms);
                    ShowBannerStatus(msg_buf, 2400);
                }
            } else {
                ShowBannerStatus(Utf8ToWideLossy(res.status().message), 3000);
                ScheduleToolbarHideIfIdle();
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
                const bool on_img = ScreenToImageCoords(pt.x, pt.y, &ix, &iy);
                if (on_img && active_tool_ != AnnotationTool::kNone) {
                    ::SetCursor(::LoadCursorW(nullptr, (active_tool_ == AnnotationTool::kText) ? IDC_IBEAM : IDC_CROSS));
                    return TRUE;
                }
                if (on_img && live_text_active_ && ocr_ready_ && IsPointOverOcrText(ocr_doc_, ix, iy)) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
                ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            ::KillTimer(hwnd, kTimerToolbarHideId);
            ::SetFocus(hwnd);
            CommitInlineTextInput();
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (HitTestToolbar(pt) != ToolbarBtn::kNone) return 0;

            float ix = 0.0f, iy = 0.0f;
            const bool on_img = ScreenToImageCoords(pt.x, pt.y, &ix, &iy);
            if (on_img && active_tool_ != AnnotationTool::kNone) {
                if (active_tool_ == AnnotationTool::kText) {
                    const int hit_idx = HitTestTextAnnotation(annotations_.Items(), ix, iy);
                    BeginInlineTextInput(ix, iy, hit_idx);
                    return 0;
                }
                AnnotationItem draft{};
                draft.tool = active_tool_;
                draft.color = kAnnotationPalette[static_cast<size_t>(std::clamp(color_index_, 0, 5))];
                draft.stroke_width = (active_tool_ == AnnotationTool::kMosaic)
                    ? static_cast<float>(MosaicBlockSizeForPreset(size_preset_))
                    : AnnotationStrokeForPreset(size_preset_);
                draft.start = AnnotationPoint{ix, iy};
                draft.end = draft.start;
                if (active_tool_ == AnnotationTool::kBrush) {
                    draft.points.push_back(draft.start);
                }
                annotations_.BeginDraft(std::move(draft));
                drawing_annotation_ = true;
                ::SetCapture(hwnd);
                Render();
                return 0;
            }

            if (on_img && live_text_active_ && ocr_ready_) {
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
            if (suppress_same_pos_reveal_) {
                POINT cur_scr{};
                const bool same_scr = (::GetCursorPos(&cur_scr) != FALSE) &&
                                      cur_scr.x == suppressed_screen_pt_.x &&
                                      cur_scr.y == suppressed_screen_pt_.y;
                const bool same_client = (pt.x == suppressed_client_pt_.x && pt.y == suppressed_client_pt_.y);
                if (same_scr && same_client) {
                    return 0;
                }
                suppress_same_pos_reveal_ = false;
            }
            last_mouse_client_pt_ = pt;
            ::KillTimer(hwnd, kTimerToolbarHideId);
            if (!mouse_inside_) {
                mouse_inside_ = true;
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                ::TrackMouseEvent(&tme);
                if (!dragging_window_ && !toolbar_visible_) {
                    const PhysicalRect before_rc = QueryRectPx(hwnd);
                    SetToolbarVisible(true);
                    const PhysicalRect after_rc = QueryRectPx(hwnd);
                    pt.x += (before_rc.x - after_rc.x);
                    pt.y += (before_rc.y - after_rc.y);
                    last_mouse_client_pt_ = pt;
                } else {
                    Render();
                }
            }
            if (drawing_annotation_) {
                float ix = 0.0f, iy = 0.0f;
                (void)ScreenToImageCoords(pt.x, pt.y, &ix, &iy);
                ix = std::clamp(ix, 0.0f, static_cast<float>(std::max<int32_t>(1, img_w_)));
                iy = std::clamp(iy, 0.0f, static_cast<float>(std::max<int32_t>(1, img_h_)));
                if (active_tool_ == AnnotationTool::kBrush) {
                    annotations_.AppendDraftBrushPoint(AnnotationPoint{ix, iy});
                } else {
                    annotations_.UpdateDraftEnd(AnnotationPoint{ix, iy});
                }
                Render();
                return 0;
            }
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
            if (toolbar_visible_ && hover_btn_ == ToolbarBtn::kNone && !IsToolbarForcedVisible()) {
                ::SetTimer(hwnd, kTimerToolbarHideId, kToolbarIdleHideDelayMs, nullptr);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            suppress_same_pos_reveal_ = false;
            if (mouse_inside_ || hover_btn_ != ToolbarBtn::kNone) {
                mouse_inside_ = false;
                hover_btn_ = ToolbarBtn::kNone;
                ScheduleToolbarHideIfIdle(kToolbarHideDelayMs);
                Render();
            }
            return 0;

        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lparam) != hwnd) {
                dragging_window_ = false;
                drawing_annotation_ = false;
                selecting_text_ = false;
            }
            return 0;

        case WM_LBUTTONUP: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (drawing_annotation_) {
                drawing_annotation_ = false;
                if (::GetCapture() == hwnd) ::ReleaseCapture();
                const AnnotationTool draft_tool = annotations_.HasDraft() ? annotations_.Draft().tool : AnnotationTool::kNone;
                if (annotations_.CommitDraft()) {
                    OnAnnotationsMutated(IsPrivacyAnnotationTool(draft_tool));
                }
                Render();
                return 0;
            }
            if (selecting_text_) {
                selecting_text_ = false;
                if (::GetCapture() == hwnd) ::ReleaseCapture();
                Render();
                return 0;
            }
            if (dragging_window_) {
                dragging_window_ = false;
                if (::GetCapture() == hwnd) ::ReleaseCapture();
                if (mouse_inside_) {
                    if (!toolbar_visible_) {
                        SetToolbarVisible(true);
                    }
                    ScheduleToolbarHideIfIdle(kToolbarIdleHideDelayMs);
                } else {
                    ScheduleToolbarHideIfIdle(kToolbarHideDelayMs);
                }
                return 0;
            }
            const ToolbarBtn btn = HitTestToolbar(pt);
            const uint8_t code = static_cast<uint8_t>(btn);
            if (code >= static_cast<uint8_t>(ToolbarBtn::kColor0) && code <= static_cast<uint8_t>(ToolbarBtn::kColor5)) {
                color_index_ = code - static_cast<uint8_t>(ToolbarBtn::kColor0);
                Render();
                return 0;
            }
            if (code >= static_cast<uint8_t>(ToolbarBtn::kSize0) && code <= static_cast<uint8_t>(ToolbarBtn::kSize2)) {
                size_preset_ = code - static_cast<uint8_t>(ToolbarBtn::kSize0);
                Render();
                return 0;
            }
            switch (btn) {
                case ToolbarBtn::kExtractText:
                    if (active_tool_ != AnnotationTool::kNone) {
                        SetActiveAnnotationTool(AnnotationTool::kNone);
                    }
                    if (ocr_ready_ && live_text_active_) {
                        live_text_active_ = false;
                        selection_.Clear();
                        ScheduleToolbarHideIfIdle();
                        Render();
                    } else {
                        TriggerTextExtraction();
                    }
                    break;
                case ToolbarBtn::kAnnotRect: SetActiveAnnotationTool(AnnotationTool::kRect); break;
                case ToolbarBtn::kAnnotArrow: SetActiveAnnotationTool(AnnotationTool::kArrow); break;
                case ToolbarBtn::kAnnotBrush: SetActiveAnnotationTool(AnnotationTool::kBrush); break;
                case ToolbarBtn::kAnnotText: SetActiveAnnotationTool(AnnotationTool::kText); break;
                case ToolbarBtn::kAnnotMosaic: SetActiveAnnotationTool(AnnotationTool::kMosaic); break;
                case ToolbarBtn::kAnnotRedact: SetActiveAnnotationTool(AnnotationTool::kRedact); break;
                case ToolbarBtn::kAnnotUndo:
                    if (UndoLastAnnotation()) Render();
                    break;
                case ToolbarBtn::kCopyAction:
                    CopySelectedTextOrImage();
                    break;
                case ToolbarBtn::kSaveAction:
                    SaveAnnotatedImageToPngFile();
                    break;
                case ToolbarBtn::kClose:
                    if (on_close_) on_close_(session_id_, false);
                    break;
                default:
                    break;
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            if (active_tool_ == AnnotationTool::kNone && HitTestToolbar(pt) == ToolbarBtn::kNone) {
                float ix = 0.0f, iy = 0.0f;
                if (ScreenToImageCoords(pt.x, pt.y, &ix, &iy)) {
                    const int hit_idx = HitTestTextAnnotation(annotations_.Items(), ix, iy);
                    if (hit_idx >= 0) {
                        BeginInlineTextInput(ix, iy, hit_idx);
                        return 0;
                    }
                }
                if (on_close_) {
                    on_close_(session_id_, false);
                }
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
                CommitInlineTextInput();
                ApplyZoomNotches(notches);
            }
            if (toolbar_visible_ && hover_btn_ == ToolbarBtn::kNone) {
                ScheduleToolbarHideIfIdle(kToolbarIdleHideDelayMs);
            }
            return 0;
        }

        case WM_RBUTTONUP:
            return 0;

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) {
                if (inline_edit_.IsValid()) {
                    CancelInlineTextInput();
                    return 0;
                }
                if (active_tool_ != AnnotationTool::kNone) {
                    SetActiveAnnotationTool(AnnotationTool::kNone);
                    return 0;
                }
                if (live_text_active_) {
                    live_text_active_ = false;
                    selection_.Clear();
                    if (!mouse_inside_) {
                        SetToolbarVisible(false);
                    } else {
                        Render();
                    }
                    return 0;
                }
                if (on_close_) on_close_(session_id_, false);
                return 0;
            }
            if ((::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                if (wparam == 'Z' && UndoLastAnnotation()) { Render(); return 0; }
                if (wparam == 'Y' && RedoLastAnnotation()) { Render(); return 0; }
                if (wparam == 'C') { CopySelectedTextOrImage(); return 0; }
                if (wparam == 'S') { SaveAnnotatedImageToPngFile(); return 0; }
                if (wparam == 'A') { SelectAllOcrText(); return 0; }
            }
            if (wparam == '0') {
                opacity_percent_ = 100;
                ApplyWindowOpacity();
                scale_ = 1.0f;
                ResizeWindowForLayout(img_w_, img_h_);
                return 0;
            }
            break;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wparam);
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            if (suggested != nullptr) {
                const PhysicalRect nb{
                    suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top};
                Render(&nb);
            } else {
                Render();
            }
            return 0;
        }

        case WM_CLOSE:
            if (on_close_) on_close_(session_id_, false);
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
