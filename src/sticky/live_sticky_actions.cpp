#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "livepin/core/i18n.h"
#include "livepin/core/pip_math.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/sticky_clipboard.h"

namespace livepin {
namespace {

PhysicalRect QueryRectPx(HWND hwnd) noexcept {
    RECT rc{};
    if (hwnd != nullptr && ::IsWindow(hwnd) && ::GetWindowRect(hwnd, &rc)) {
        return PhysicalRect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
    }
    return PhysicalRect{};
}

}  // namespace

void LiveStickyWindow::TriggerTextExtraction() noexcept {
    if (ocr_ready_) {
        if (ocr_doc_.Empty()) {
            ShowBannerStatus(Tr(L"\u672A\u5728\u8D34\u7EB8\u4E2D\u68C0\u6D4B\u5230\u6587\u5B57", L"No text detected"));
        } else {
            live_text_active_ = true;
            if (!toolbar_visible_) {
                SetToolbarVisible(true);
            }
            ShowBannerStatus(Tr(L"\u5DF2\u5F00\u542F\u6587\u5B57\u5212\u9009\uFF0C\u62D6\u52A8\u9009\u4E2D\u540E Ctrl+C \u590D\u5236", L"OCR active: drag to select text, Ctrl+C to copy"), 2000);
        }
        return;
    }
    if (ocr_running_) {
        return;
    }
    if (!ocr_manager_) {
        ShowBannerStatus(Tr(L"OCR \u5F15\u64CE\u672A\u521D\u59CB\u5316", L"OCR engine not initialized"));
        return;
    }
    if (ocr_thread_.IsValid()) {
        (void)::WaitForSingleObject(ocr_thread_.Get(), 0);
        ocr_thread_.Reset();
    }

    auto job = std::make_shared<OcrJobState>();
    job->ocr_manager = ocr_manager_;
    job->image_bgra = image_bgra_;
    ApplyPrivacyAnnotationsToBgra(
        job->image_bgra.data(), img_w_, img_h_, img_w_ * 4, annotations_.Items());
    job->width = img_w_;
    job->height = img_h_;
    job->target_hwnd = hwnd_.Get();

    auto* thread_arg = new std::shared_ptr<OcrJobState>(job);
    ocr_running_ = true;
    active_ocr_job_ = job;
    ShowBannerStatus(Tr(L"\u6B63\u5728\u79BB\u7EBF\u63D0\u53D6\u6587\u5B57\u2026", L"Running offline OCR..."), 8000);
    ocr_thread_.Reset(::CreateThread(nullptr, 0, &LiveStickyWindow::OcrWorkerProc, thread_arg, 0, nullptr));
    if (!ocr_thread_.IsValid()) {
        delete thread_arg;
        active_ocr_job_.reset();
        ocr_running_ = false;
        ShowBannerStatus(Tr(L"\u542F\u52A8\u8BC6\u5B57\u7EBF\u7A0B\u5931\u8D25", L"Failed to start OCR thread"));
    }
}

DWORD WINAPI LiveStickyWindow::OcrWorkerProc(LPVOID param) noexcept {
    std::unique_ptr<std::shared_ptr<OcrJobState>> holder(static_cast<std::shared_ptr<OcrJobState>*>(param));
    if (!holder || !(*holder)) {
        return 0;
    }
    std::shared_ptr<OcrJobState> job = std::move(*holder);
    if (job->cancelled.load(std::memory_order_acquire) || !job->ocr_manager) {
        return 0;
    }

    auto res = job->ocr_manager->Recognize(
        job->image_bgra.data(), job->width, job->height, job->width * 4);
    if (job->cancelled.load(std::memory_order_acquire)) {
        return 0;
    }
    {
        ScopedSrwLock g(job->lock);
        job->result = std::move(res);
    }
    if (!job->cancelled.load(std::memory_order_acquire) &&
        job->target_hwnd != nullptr && ::IsWindow(job->target_hwnd)) {
        ::PostMessageW(job->target_hwnd, kMsgOcrCompleted, 0, 0);
    }
    return 0;
}

void LiveStickyWindow::CopySelectedTextOrImage() noexcept {
    if (live_text_active_ && ocr_ready_ && !selection_.IsEmpty()) {
        const std::string txt = ExtractSelectedText(ocr_doc_, selection_);
        if (!txt.empty() && WriteStickyTextToClipboard(hwnd_.Get(), txt).ok()) {
            ShowBannerStatus(Tr(L"\u2713 \u5DF2\u590D\u5236\u9009\u4E2D\u6587\u5B57", L"\u2713 Selected text copied"));
            return;
        }
    }
    CopyAnnotatedImageToClipboard();
}

void LiveStickyWindow::SelectAllOcrText() noexcept {
    if (!ocr_ready_ || ocr_doc_.lines.empty()) {
        TriggerTextExtraction();
        return;
    }
    if (active_tool_ != AnnotationTool::kNone) {
        SetActiveAnnotationTool(AnnotationTool::kNone);
    }
    live_text_active_ = true;
    selection_.anchor = TextCaret{0, 0};
    selection_.focus = TextCaret{static_cast<int32_t>(ocr_doc_.lines.size() - 1), 100000};
    if (!toolbar_visible_) {
        SetToolbarVisible(true);
    } else {
        Render();
    }
}

void LiveStickyWindow::ShowBannerStatus(std::wstring text, UINT duration_ms) noexcept {
    status_text_ = std::move(text);
    status_visible_ = true;
    if (hwnd_.IsValid()) {
        ::SetTimer(hwnd_.Get(), kTimerStatusHideId, duration_ms, nullptr);
        Render();
    }
}

void LiveStickyWindow::ApplyWindowOpacity() noexcept {
    if (!hwnd_.IsValid()) return;
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = OpacityPercentToAlphaByte(opacity_percent_);
    bf.AlphaFormat = AC_SRC_ALPHA;
    ::UpdateLayeredWindow(hwnd_.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
}

bool LiveStickyWindow::IsToolbarForcedVisible() const noexcept {
    return active_tool_ != AnnotationTool::kNone ||
           live_text_active_ ||
           inline_edit_.IsValid() ||
           drawing_annotation_ ||
           selecting_text_ ||
           ocr_running_;
}

PhysicalRect LiveStickyWindow::CurrentImageScreenRect() const noexcept {
    const PhysicalRect cur = QueryRectPx(hwnd_.Get());
    if (cur.IsEmpty()) {
        return PhysicalRect{};
    }
    D2D1_RECT_F img_rc{};
    ComputeLayoutMetrics(&img_rc, nullptr, nullptr, nullptr, nullptr);
    const int32_t ix = cur.x + static_cast<int32_t>(std::lround(img_rc.left));
    const int32_t iy = cur.y + static_cast<int32_t>(std::lround(img_rc.top));
    const int32_t iw = std::max<int32_t>(1, static_cast<int32_t>(std::lround(img_rc.right - img_rc.left)));
    const int32_t ih = std::max<int32_t>(1, static_cast<int32_t>(std::lround(img_rc.bottom - img_rc.top)));
    return PhysicalRect{ix, iy, iw, ih};
}

void LiveStickyWindow::ApplyAnchoredImageRect(const PhysicalRect& img_scr) noexcept {
    if (!hwnd_.IsValid() || img_scr.IsEmpty()) return;
    const int32_t min_w = toolbar_visible_ ? static_cast<int32_t>(std::lround(ScaleDip(104.0f))) : 16;
    const int32_t win_w = std::max(min_w, img_scr.width + kFramePadPx * 2);
    const int32_t tb_h = toolbar_visible_ ? ComputeToolbarHeightPx(win_w) : 0;
    const int32_t st_h = toolbar_visible_ ? ComputeStyleBarHeightPx(win_w) : 0;
    const StickyChromePlacement placed = ComputeAnchoredStickyPlacement(
        img_scr,
        CurrentMonitorWorkArea(),
        kFramePadPx,
        min_w,
        tb_h,
        st_h,
        toolbar_visible_);
    toolbar_above_ = placed.toolbar_above;
    // Atomic position + size + pixel commit via UpdateLayeredWindow -> 0% resize flicker!
    Render(&placed.window_bounds);
}

void LiveStickyWindow::SetToolbarVisible(bool visible) noexcept {
    if (!hwnd_.IsValid()) return;
    if (!visible && IsToolbarForcedVisible()) return;
    if (toolbar_visible_ == visible) return;

    // Capture exact image screen rect BEFORE toggling toolbar_visible_ / toolbar_above_.
    const PhysicalRect img_scr = CurrentImageScreenRect();
    ::KillTimer(hwnd_.Get(), kTimerToolbarHideId);
    toolbar_visible_ = visible;
    if (!visible) {
        hover_btn_ = ToolbarBtn::kNone;
        toolbar_above_ = false;
        toolbar_hits_.clear();
    }
    ApplyAnchoredImageRect(img_scr);
}

void LiveStickyWindow::HideToolbarFromTimer() noexcept {
    if (!hwnd_.IsValid()) return;
    if (!toolbar_visible_ || IsToolbarForcedVisible() || dragging_window_ || hover_btn_ != ToolbarBtn::kNone) {
        return;
    }
    const bool was_inside = mouse_inside_;
    const PhysicalRect before_rc = QueryRectPx(hwnd_.Get());
    POINT cur_scr{};
    const bool has_scr = (::GetCursorPos(&cur_scr) != FALSE);

    mouse_inside_ = false;
    hover_btn_ = ToolbarBtn::kNone;
    SetToolbarVisible(false);

    if (was_inside) {
        const PhysicalRect after_rc = QueryRectPx(hwnd_.Get());
        suppress_same_pos_reveal_ = true;
        suppressed_screen_pt_ = has_scr ? cur_scr : POINT{};
        suppressed_client_pt_ = POINT{
            last_mouse_client_pt_.x + (before_rc.x - after_rc.x),
            last_mouse_client_pt_.y + (before_rc.y - after_rc.y)};
    } else {
        suppress_same_pos_reveal_ = false;
    }
}

void LiveStickyWindow::ScheduleToolbarHideIfIdle(UINT delay_ms) noexcept {
    if (!hwnd_.IsValid()) return;
    if (toolbar_visible_ && !IsToolbarForcedVisible() && !dragging_window_ && hover_btn_ == ToolbarBtn::kNone) {
        ::SetTimer(hwnd_.Get(), kTimerToolbarHideId, delay_ms, nullptr);
    }
}

void LiveStickyWindow::SyncMouseInsideFromCursor() noexcept {
    if (!hwnd_.IsValid()) return;
    POINT pt{};
    RECT rc{};
    if (!::GetCursorPos(&pt) || !::GetWindowRect(hwnd_.Get(), &rc)) return;
    if (::PtInRect(&rc, pt) == FALSE) {
        mouse_inside_ = false;
        hover_btn_ = ToolbarBtn::kNone;
        ScheduleToolbarHideIfIdle(kToolbarHideDelayMs);
    } else {
        ScheduleToolbarHideIfIdle(kToolbarIdleHideDelayMs);
    }
}

void LiveStickyWindow::ResizeWindowForLayout(int32_t target_img_w, int32_t target_img_h) noexcept {
    if (!hwnd_.IsValid()) return;
    const PhysicalRect cur_img = CurrentImageScreenRect();
    if (cur_img.IsEmpty()) return;
    const int32_t cx = cur_img.x + cur_img.width / 2;
    const int32_t cy = cur_img.y + cur_img.height / 2;
    const int32_t nw = std::max<int32_t>(1, target_img_w);
    const int32_t nh = std::max<int32_t>(1, target_img_h);
    const PhysicalRect next_img{cx - nw / 2, cy - nh / 2, nw, nh};
    ApplyAnchoredImageRect(next_img);
}

void LiveStickyWindow::ApplyZoomNotches(int notches) noexcept {
    const float next_scale = std::clamp(scale_ + static_cast<float>(notches) * kPipWheelScaleStep, kPipMinScale, kPipMaxScale);
    if (std::fabs(next_scale - scale_) < 1e-4f) return;
    scale_ = next_scale;
    ResizeWindowForLayout(
        static_cast<int32_t>(std::lround(static_cast<double>(img_w_) * scale_)),
        static_cast<int32_t>(std::lround(static_cast<double>(img_h_) * scale_)));
}

LiveStickyWindow::ToolbarBtn LiveStickyWindow::HitTestToolbar(POINT pt) const noexcept {
    for (const auto& h : toolbar_hits_) {
        if (pt.x >= h.rect.left && pt.x < h.rect.right && pt.y >= h.rect.top && pt.y < h.rect.bottom) {
            return h.id;
        }
    }
    return ToolbarBtn::kNone;
}

PhysicalRect LiveStickyWindow::CurrentMonitorWorkArea() const noexcept {
    const auto monitors = EnumerateDisplayMonitors();
    if (monitors.empty() || !hwnd_.IsValid()) return PhysicalRect{};
    const PhysicalRect cur = QueryRectPx(hwnd_.Get());
    const int idx = FindMonitorIndexForRect(cur, monitors.data(), monitors.size());
    return (idx >= 0) ? monitors[static_cast<size_t>(idx)].work_area : monitors[0].work_area;
}

}  // namespace livepin
