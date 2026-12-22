#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "livepin/core/pip_math.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/sticky_clipboard.h"

namespace livepin {
namespace {

constexpr UINT_PTR kTimerStatusHideId = 0x5601;

enum StickyMenuCmd : UINT {
    kCmdExtractText = 4101,
    kCmdCopyAction = 4102,
    kCmdSelectAll = 4103,
    kCmdAnnotRect = 4111,
    kCmdAnnotArrow = 4112,
    kCmdAnnotBrush = 4113,
    kCmdAnnotText = 4114,
    kCmdAnnotMosaic = 4117,
    kCmdAnnotRedact = 4118,
    kCmdAnnotUndo = 4115,
    kCmdAnnotClear = 4116,
    kCmdSavePng = 4119,
    kCmdResetView = 4108,
    kCmdCloseOne = 4109,
    kCmdCloseAll = 4110
};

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
            ShowBannerStatus(L"\u672A\u5728\u8D34\u7EB8\u4E2D\u68C0\u6D4B\u5230\u6587\u5B57");
        } else {
            live_text_active_ = true;
            ShowBannerStatus(L"\u5DF2\u5F00\u542F\u6587\u5B57\u5212\u9009\uFF0C\u62D6\u52A8\u9009\u4E2D\u540E Ctrl+C \u590D\u5236", 2000);
        }
        return;
    }
    if (ocr_running_) {
        return;
    }
    if (!ocr_manager_) {
        ShowBannerStatus(L"OCR \u5F15\u64CE\u672A\u521D\u59CB\u5316");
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
    ShowBannerStatus(L"\u6B63\u5728\u79BB\u7EBF\u63D0\u53D6\u6587\u5B57\u2026", 8000);
    ocr_thread_.Reset(::CreateThread(nullptr, 0, &LiveStickyWindow::OcrWorkerProc, thread_arg, 0, nullptr));
    if (!ocr_thread_.IsValid()) {
        delete thread_arg;
        active_ocr_job_.reset();
        ocr_running_ = false;
        ShowBannerStatus(L"\u542F\u52A8\u8BC6\u5B57\u7EBF\u7A0B\u5931\u8D25");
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
            ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u9009\u4E2D\u6587\u5B57");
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
    Render();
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

void LiveStickyWindow::ResizeWindowForLayout(int32_t target_img_w, int32_t target_img_h) noexcept {
    if (!hwnd_.IsValid()) return;
    const PhysicalRect cur = QueryRectPx(hwnd_.Get());
    const int32_t min_w = static_cast<int32_t>(std::lround(ScaleDip(104.0f)));
    const int32_t nw = std::max(min_w, target_img_w + kFramePadPx * 2);
    const int32_t tb_h = ComputeToolbarHeightPx(nw);
    const int32_t st_h = ComputeStyleBarHeightPx(nw);
    const int32_t nh = std::max<int32_t>(64, target_img_h + kFramePadPx * 2 + tb_h + st_h);
    const int32_t cx = cur.x + cur.width / 2;
    const int32_t cy = cur.y + cur.height / 2;
    PhysicalRect next{cx - nw / 2, cy - nh / 2, nw, nh};
    const PhysicalRect wa = CurrentMonitorWorkArea();
    if (!wa.IsEmpty() && next.width <= wa.width && next.height <= wa.height) {
        next = ClampRectToBounds(next, wa);
    }
    // Atomic position + size + pixel commit via UpdateLayeredWindow -> 0% resize flicker!
    Render(&next);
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

void LiveStickyWindow::ShowContextMenu(POINT screen_pt) noexcept {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu.IsValid()) return;

    const bool has_sel = live_text_active_ && ocr_ready_ && !selection_.IsEmpty();
    ::AppendMenuW(menu.Get(), MF_STRING | (live_text_active_ ? MF_CHECKED : 0), kCmdExtractText, L"\u63D0\u53D6\u6587\u5B57 / \u5212\u9009\u590D\u5236");
    ::AppendMenuW(menu.Get(), MF_STRING | (ocr_ready_ ? 0 : MF_GRAYED), kCmdSelectAll, L"\u5168\u9009\u6587\u5B57 (Ctrl+A)");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kRect ? MF_CHECKED : 0), kCmdAnnotRect, L"\u6807\u6CE8\uFF1A\u753B\u6846");
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kArrow ? MF_CHECKED : 0), kCmdAnnotArrow, L"\u6807\u6CE8\uFF1A\u7BAD\u5934");
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kBrush ? MF_CHECKED : 0), kCmdAnnotBrush, L"\u6807\u6CE8\uFF1A\u753B\u7B14");
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kText ? MF_CHECKED : 0), kCmdAnnotText, L"\u6807\u6CE8\uFF1A\u6253\u5B57");
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kMosaic ? MF_CHECKED : 0), kCmdAnnotMosaic, L"\u6253\u7801\uFF1A\u9A6C\u8D5B\u514B");
    ::AppendMenuW(menu.Get(), MF_STRING | (active_tool_ == AnnotationTool::kRedact ? MF_CHECKED : 0), kCmdAnnotRedact, L"\u6253\u7801\uFF1A\u7EAF\u8272\u906E\u6321");
    ::AppendMenuW(menu.Get(), MF_STRING | (annotations_.CanUndo() ? 0 : MF_GRAYED), kCmdAnnotUndo, L"\u64A4\u9500\u4E0A\u4E00\u7B14\u6807\u6CE8 (Ctrl+Z)");
    ::AppendMenuW(menu.Get(), MF_STRING | (annotations_.Empty() ? MF_GRAYED : 0), kCmdAnnotClear, L"\u6E05\u7A7A\u5168\u90E8\u6807\u6CE8");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCopyAction,
                  has_sel ? L"\u590D\u5236\u9009\u4E2D\u6587\u5B57 (Ctrl+C)" : L"\u590D\u5236\u5E26\u6807\u6CE8\u622A\u56FE (Ctrl+C)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdSavePng, L"\u4FDD\u5B58\u4E3A PNG \u56FE\u7247 (Ctrl+S)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdResetView, L"\u91CD\u7F6E 100% \u5C3A\u5BF8\u4E0E\u900F\u660E\u5EA6 (0)");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseOne, L"\u5173\u95ED\u6B64\u8D34\u7EB8 (Esc)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseAll, L"\u5173\u95ED\u5168\u90E8\u8D34\u7EB8");

    ::SetForegroundWindow(hwnd_.Get());
    const UINT cmd = static_cast<UINT>(::TrackPopupMenuEx(
        menu.Get(), TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        screen_pt.x, screen_pt.y, hwnd_.Get(), nullptr));
    ::PostMessageW(hwnd_.Get(), WM_NULL, 0, 0);

    switch (cmd) {
        case kCmdExtractText:
            if (active_tool_ != AnnotationTool::kNone) SetActiveAnnotationTool(AnnotationTool::kNone);
            if (ocr_ready_ && live_text_active_) {
                live_text_active_ = false;
                selection_.Clear();
                Render();
            } else {
                TriggerTextExtraction();
            }
            break;
        case kCmdSelectAll: SelectAllOcrText(); break;
        case kCmdAnnotRect: SetActiveAnnotationTool(AnnotationTool::kRect); break;
        case kCmdAnnotArrow: SetActiveAnnotationTool(AnnotationTool::kArrow); break;
        case kCmdAnnotBrush: SetActiveAnnotationTool(AnnotationTool::kBrush); break;
        case kCmdAnnotText: SetActiveAnnotationTool(AnnotationTool::kText); break;
        case kCmdAnnotMosaic: SetActiveAnnotationTool(AnnotationTool::kMosaic); break;
        case kCmdAnnotRedact: SetActiveAnnotationTool(AnnotationTool::kRedact); break;
        case kCmdAnnotUndo: if (UndoLastAnnotation()) Render(); break;
        case kCmdAnnotClear: ClearAllAnnotations(); Render(); break;
        case kCmdCopyAction: CopySelectedTextOrImage(); break;
        case kCmdSavePng: SaveAnnotatedImageToPngFile(); break;
        case kCmdResetView:
            opacity_percent_ = 100;
            ApplyWindowOpacity();
            scale_ = 1.0f;
            ResizeWindowForLayout(img_w_, img_h_);
            break;
        case kCmdCloseOne: if (on_close_) on_close_(session_id_, false); break;
        case kCmdCloseAll: if (on_close_) on_close_(session_id_, true); break;
        default: break;
    }
}

}  // namespace livepin
