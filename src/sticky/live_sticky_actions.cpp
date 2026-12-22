#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "livepin/core/pip_math.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/sticky_clipboard.h"
#include "livepin/sticky/translator.h"

namespace livepin {
namespace {

constexpr UINT_PTR kTimerStatusHideId = 0x5601;

enum StickyMenuCmd : UINT {
    kCmdLiveText = 4101,
    kCmdCopyAllText = 4102,
    kCmdTableExcel = 4103,
    kCmdTableMd = 4104,
    kCmdTranslate = 4105,
    kCmdToggleDrawer = 4106,
    kCmdCopyImage = 4107,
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

void LiveStickyWindow::TriggerOcrAndThen(PendingOcrAction action) noexcept {
    if (ocr_ready_) {
        ExecutePostOcrAction(action);
        return;
    }
    pending_action_ = action;
    if (ocr_running_) {
        return;
    }
    if (ocr_manager_ == nullptr) {
        ShowBannerStatus(L"OCR \u5F15\u64CE\u672A\u521D\u59CB\u5316");
        return;
    }
    if (ocr_thread_.IsValid()) {
        ::WaitForSingleObject(ocr_thread_.Get(), 1000);
        ocr_thread_.Reset();
    }
    ocr_running_ = true;
    ShowBannerStatus(L"\u6B63\u5728\u79BB\u7EBF\u8BC6\u522B\u6587\u5B57\u2026", 8000);
    ocr_thread_.Reset(::CreateThread(nullptr, 0, &LiveStickyWindow::OcrWorkerProc, this, 0, nullptr));
    if (!ocr_thread_.IsValid()) {
        ocr_running_ = false;
        ShowBannerStatus(L"\u542F\u52A8 OCR \u7EBF\u7A0B\u5931\u8D25");
    }
}

DWORD WINAPI LiveStickyWindow::OcrWorkerProc(LPVOID param) noexcept {
    auto* self = static_cast<LiveStickyWindow*>(param);
    auto res = self->ocr_manager_->Recognize(
        self->image_bgra_.data(), self->img_w_, self->img_h_, self->img_w_ * 4);
    {
        ScopedSrwLock g(self->result_lock_);
        self->async_ocr_result_ = std::move(res);
    }
    if (!self->cancel_workers_.load(std::memory_order_acquire) && self->hwnd_.IsValid()) {
        ::PostMessageW(self->hwnd_.Get(), kMsgOcrCompleted, 0, 0);
    }
    return 0;
}

void LiveStickyWindow::ExecutePostOcrAction(PendingOcrAction action) noexcept {
    if (!ocr_ready_) return;
    if (ocr_doc_.Empty()) {
        ShowBannerStatus(L"\u672A\u5728\u8D34\u7EB8\u4E2D\u68C0\u6D4B\u5230\u6587\u5B57");
        return;
    }

    switch (action) {
        case PendingOcrAction::kEnableLiveText:
            live_text_active_ = true;
            show_translation_ = false;
            {
                wchar_t msg[96]{};
                std::swprintf(
                    msg, 96,
                    L"\u2713 \u5DF2\u8BC6\u522B %u \u884C\u6587\u5B57 (%.0f ms)\uFF0C\u53EF\u76F4\u63A5\u5212\u9009\u590D\u5236",
                    static_cast<unsigned>(ocr_doc_.lines.size()), ocr_doc_.elapsed_ms);
                ShowBannerStatus(msg, 2200);
            }
            break;

        case PendingOcrAction::kCopyAllText: {
            live_text_active_ = true;
            const std::string text = FormatSmartFullText(ocr_doc_);
            if (WriteStickyTextToClipboard(hwnd_.Get(), text).ok()) {
                ShowBannerStatus(L"\u2713 \u5DF2\u6309\u6BB5\u843D\u5408\u5E76\u590D\u5236\u5168\u6587");
            } else {
                ShowBannerStatus(L"\u590D\u5236\u6587\u672C\u5931\u8D25");
            }
            break;
        }

        case PendingOcrAction::kTableExcel: CopyTable(false); break;
        case PendingOcrAction::kTableMarkdown: CopyTable(true); break;
        case PendingOcrAction::kTranslate: StartTranslationWorker(); break;
        case PendingOcrAction::kNone: break;
    }
    Render();
}

void LiveStickyWindow::StartTranslationWorker() noexcept {
    if (translation_ready_) {
        show_translation_ = !show_translation_;
        ShowBannerStatus(show_translation_
            ? L"\u5DF2\u5F00\u542F\u539F\u5730\u7FFB\u8BD1 (\u6309\u4F4F\u7A7A\u683C\u900F\u89C6\u539F\u6587)"
            : L"\u5DF2\u5207\u56DE\u539F\u56FE");
        Render();
        return;
    }
    if (translation_running_) return;

    paragraphs_ = MergeOcrLinesToParagraphs(ocr_doc_);
    if (paragraphs_.empty()) {
        ShowBannerStatus(L"\u6CA1\u6709\u53EF\u7FFB\u8BD1\u7684\u6587\u672C");
        return;
    }

    worker_trans_input_.clear();
    worker_trans_input_.reserve(paragraphs_.size());
    for (auto& p : paragraphs_) {
        SampleBoxBackgroundAndForeground(
            image_bgra_.data(), img_w_, img_h_, img_w_ * 4, p.bounds, &p.bg_color, &p.fg_color);
        worker_trans_input_.push_back(p.source_text);
    }

    if (trans_thread_.IsValid()) {
        ::WaitForSingleObject(trans_thread_.Get(), 1000);
        trans_thread_.Reset();
    }
    translation_running_ = true;
    ShowBannerStatus(L"\u6B63\u5728\u5F02\u6B65\u7FFB\u8BD1\u4E2D\u2026", 15000);
    trans_thread_.Reset(::CreateThread(nullptr, 0, &LiveStickyWindow::TranslateWorkerProc, this, 0, nullptr));
    if (!trans_thread_.IsValid()) {
        translation_running_ = false;
        ShowBannerStatus(L"\u542F\u52A8\u7FFB\u8BD1\u7EBF\u7A0B\u5931\u8D25");
    }
}

DWORD WINAPI LiveStickyWindow::TranslateWorkerProc(LPVOID param) noexcept {
    auto* self = static_cast<LiveStickyWindow*>(param);
    auto res = TranslateSegmentsViaWinHttp(self->translation_cfg_, self->worker_trans_input_);
    {
        ScopedSrwLock g(self->result_lock_);
        self->async_trans_result_ = std::move(res);
    }
    if (!self->cancel_workers_.load(std::memory_order_acquire) && self->hwnd_.IsValid()) {
        ::PostMessageW(self->hwnd_.Get(), kMsgTranslationCompleted, 0, 0);
    }
    return 0;
}

void LiveStickyWindow::CopyTable(bool as_markdown) noexcept {
    const TableGrid grid = ReconstructTableFromOcr(ocr_doc_, image_bgra_.data(), img_w_, img_h_, img_w_ * 4);
    if (grid.Empty()) {
        ShowBannerStatus(L"\u672A\u68C0\u6D4B\u5230\u6709\u6548\u8868\u683C\u7ED3\u6784");
        return;
    }
    if (WriteStickyTableToClipboard(hwnd_.Get(), grid, as_markdown).ok()) {
        wchar_t msg[96]{};
        std::swprintf(
            msg, 96,
            as_markdown ? L"\u2713 Markdown \u8868\u683C\u5DF2\u590D\u5236 (%d\u00D7%d)"
                        : L"\u2713 Excel \u8868\u683C\u5DF2\u590D\u5236 (%d\u00D7%d \u00B7 \u76F4\u8D34\u5BF9\u9F50)",
            static_cast<int>(grid.row_count), static_cast<int>(grid.col_count));
        ShowBannerStatus(msg, 2200);
    } else {
        ShowBannerStatus(L"\u8868\u683C\u5199\u5165\u526A\u8D34\u677F\u5931\u8D25");
    }
}

void LiveStickyWindow::CopySelectionOrImage() noexcept {
    if (live_text_active_ && ocr_ready_ && !selection_.IsEmpty()) {
        const std::string txt = ExtractSelectedText(ocr_doc_, selection_);
        if (!txt.empty() && WriteStickyTextToClipboard(hwnd_.Get(), txt).ok()) {
            ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u9009\u4E2D\u6587\u5B57");
            return;
        }
    }
    if (WriteStickyImageToClipboard(hwnd_.Get(), image_bgra_.data(), img_w_, img_h_, img_w_ * 4).ok()) {
        ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u9AD8\u6E05\u539F\u56FE");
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
    LONG_PTR ex = ::GetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE);
    if (opacity_percent_ < 100) {
        if ((ex & WS_EX_LAYERED) == 0) {
            ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
        ::SetLayeredWindowAttributes(hwnd_.Get(), 0, OpacityPercentToAlphaByte(opacity_percent_), LWA_ALPHA);
    } else if ((ex & WS_EX_LAYERED) != 0) {
        ::SetWindowLongPtrW(hwnd_.Get(), GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
    }
}

void LiveStickyWindow::ResizeWindowForLayout(int32_t target_img_w, int32_t target_img_h) noexcept {
    if (!hwnd_.IsValid()) return;
    const PhysicalRect cur = QueryRectPx(hwnd_.Get());
    const int32_t tb_h = static_cast<int32_t>(std::lround(ScaleDip(static_cast<float>(kToolbarHeightDip))));
    const int32_t drawer_w = show_drawer_ ? static_cast<int32_t>(std::lround(ScaleDip(static_cast<float>(kDrawerWidthDip)))) : 0;
    const int32_t min_w = static_cast<int32_t>(std::lround(ScaleDip(104.0f)));
    const int32_t nw = std::max(min_w, target_img_w + kFramePadPx * 2 + drawer_w);
    const int32_t nh = std::max<int32_t>(64, target_img_h + kFramePadPx * 2 + tb_h);
    const int32_t cx = cur.x + cur.width / 2;
    const int32_t cy = cur.y + cur.height / 2;
    PhysicalRect next{cx - nw / 2, cy - nh / 2, nw, nh};
    const PhysicalRect wa = CurrentMonitorWorkArea();
    if (!wa.IsEmpty() && next.width <= wa.width && next.height <= wa.height) {
        next = ClampRectToBounds(next, wa);
    }
    ::SetWindowPos(hwnd_.Get(), HWND_TOPMOST, next.x, next.y, next.width, next.height, SWP_NOACTIVATE);
    Render();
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
    ::AppendMenuW(menu.Get(), MF_STRING | (live_text_active_ ? MF_CHECKED : 0), kCmdLiveText, L"\u5B9E\u51B5\u6587\u672C\u5212\u9009 (OCR)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCopyAllText, L"\u4E00\u952E\u590D\u5236\u5168\u6587 (\u667A\u80FD\u5408\u5E76\u6BB5\u843D)");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdTableExcel, L"\u63D0\u53D6\u8868\u683C -> Excel / \u98DE\u4E66 (HTML+TSV)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdTableMd, L"\u63D0\u53D6\u8868\u683C -> Markdown");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING | (show_translation_ ? MF_CHECKED : 0), kCmdTranslate, L"\u539F\u5730\u8986\u76D6\u7FFB\u8BD1 (T / \u6309\u4F4F\u7A7A\u683C\u900F\u89C6)");
    ::AppendMenuW(menu.Get(), MF_STRING | (show_drawer_ ? MF_CHECKED : 0), kCmdToggleDrawer, L"\u4FA7\u8FB9\u53CC\u8BED\u5BF9\u7167\u62BD\u5C49");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCopyImage, L"\u590D\u5236\u9AD8\u6E05\u539F\u56FE (Ctrl+C)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdResetView, L"\u91CD\u7F6E 100% \u5C3A\u5BF8\u4E0E\u900F\u660E\u5EA6 (0)");
    ::AppendMenuW(menu.Get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseOne, L"\u5173\u95ED\u6B64\u8D34\u7EB8 (Esc)");
    ::AppendMenuW(menu.Get(), MF_STRING, kCmdCloseAll, L"\u5173\u95ED\u5168\u90E8\u6D3B\u8D34\u7EB8");

    ::SetForegroundWindow(hwnd_.Get());
    const UINT cmd = static_cast<UINT>(::TrackPopupMenuEx(
        menu.Get(), TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        screen_pt.x, screen_pt.y, hwnd_.Get(), nullptr));
    ::PostMessageW(hwnd_.Get(), WM_NULL, 0, 0);

    switch (cmd) {
        case kCmdLiveText: TriggerOcrAndThen(PendingOcrAction::kEnableLiveText); break;
        case kCmdCopyAllText: TriggerOcrAndThen(PendingOcrAction::kCopyAllText); break;
        case kCmdTableExcel: TriggerOcrAndThen(PendingOcrAction::kTableExcel); break;
        case kCmdTableMd: TriggerOcrAndThen(PendingOcrAction::kTableMarkdown); break;
        case kCmdTranslate: TriggerOcrAndThen(PendingOcrAction::kTranslate); break;
        case kCmdToggleDrawer:
            show_drawer_ = !show_drawer_;
            ResizeWindowForLayout(
                static_cast<int32_t>(std::lround(static_cast<double>(img_w_) * scale_)),
                static_cast<int32_t>(std::lround(static_cast<double>(img_h_) * scale_)));
            break;
        case kCmdCopyImage:
            if (WriteStickyImageToClipboard(hwnd_.Get(), image_bgra_.data(), img_w_, img_h_, img_w_ * 4).ok()) {
                ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u9AD8\u6E05\u539F\u56FE");
            }
            break;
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
