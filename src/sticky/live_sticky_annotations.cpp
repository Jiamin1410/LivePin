#include "livepin/sticky/live_sticky_window.h"

#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/sticky/sticky_clipboard.h"

namespace livepin {
namespace {

D2D1_COLOR_F ToD2dColor(AnnotationColor c) noexcept {
    return D2D1::ColorF(
        static_cast<float>(c.r) / 255.0f,
        static_cast<float>(c.g) / 255.0f,
        static_cast<float>(c.b) / 255.0f,
        static_cast<float>(c.a) / 255.0f);
}

}  // namespace

void LiveStickyWindow::RenderSingleAnnotation(
    ID2D1RenderTarget* rt,
    const AnnotationItem& item,
    const D2D1_RECT_F& img_rc,
    float sx,
    float sy) const noexcept {
    if (rt == nullptr || d2d_shared_ == nullptr || d2d_shared_->D2dFactory() == nullptr) {
        return;
    }

    const float avg_s = (sx + sy) * 0.5f;
    const float sw = std::max(1.0f, item.stroke_width * avg_s);

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(ToD2dColor(item.color), brush.ReleaseAndGetAddressOf())) || !brush) {
        return;
    }

    auto to_pt = [&](AnnotationPoint p) -> D2D1_POINT_2F {
        return D2D1::Point2F(img_rc.left + p.x * sx, img_rc.top + p.y * sy);
    };

    switch (item.tool) {
        case AnnotationTool::kRect: {
            const float x0 = img_rc.left + std::min(item.start.x, item.end.x) * sx;
            const float y0 = img_rc.top + std::min(item.start.y, item.end.y) * sy;
            const float x1 = img_rc.left + std::max(item.start.x, item.end.x) * sx;
            const float y1 = img_rc.top + std::max(item.start.y, item.end.y) * sy;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x1, y1), 2.5f * avg_s, 2.5f * avg_s), brush.Get(), sw);
            break;
        }

        case AnnotationTool::kArrow: {
            const auto poly = ComputeTaperedArrowPolygon(item.start, item.end, item.stroke_width);
            if (poly.size() < 3u) break;
            ComPtr<ID2D1PathGeometry> geo;
            if (FAILED(d2d_shared_->D2dFactory()->CreatePathGeometry(geo.ReleaseAndGetAddressOf())) || !geo) break;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(geo->Open(sink.ReleaseAndGetAddressOf())) || !sink) break;
            sink->BeginFigure(to_pt(poly[0]), D2D1_FIGURE_BEGIN_FILLED);
            for (size_t i = 1; i < poly.size(); ++i) {
                sink->AddLine(to_pt(poly[i]));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close())) {
                rt->FillGeometry(geo.Get(), brush.Get());
            }
            break;
        }

        case AnnotationTool::kBrush: {
            if (item.points.size() < 2u) break;
            ComPtr<ID2D1PathGeometry> geo;
            if (FAILED(d2d_shared_->D2dFactory()->CreatePathGeometry(geo.ReleaseAndGetAddressOf())) || !geo) break;
            ComPtr<ID2D1GeometrySink> sink;
            if (FAILED(geo->Open(sink.ReleaseAndGetAddressOf())) || !sink) break;
            sink->BeginFigure(to_pt(item.points[0]), D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i < item.points.size(); ++i) {
                sink->AddLine(to_pt(item.points[i]));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                ComPtr<ID2D1StrokeStyle> st;
                D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
                (void)d2d_shared_->D2dFactory()->CreateStrokeStyle(props, nullptr, 0, st.ReleaseAndGetAddressOf());
                rt->DrawGeometry(geo.Get(), brush.Get(), sw, st.Get());
            }
            break;
        }

        case AnnotationTool::kText: {
            if (item.text.empty() || d2d_shared_->DWriteFactory() == nullptr) break;
            const std::wstring wtxt = Utf8ToWideLossy(item.text);
            const float fsize = std::max(10.0f, item.font_size_px * avg_s);
            ComPtr<IDWriteTextFormat> fmt;
            if (FAILED(d2d_shared_->DWriteFactory()->CreateTextFormat(
                    L"Microsoft YaHei UI", nullptr,
                    DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    fsize, L"zh-CN", fmt.ReleaseAndGetAddressOf())) || !fmt) {
                break;
            }
            const D2D1_POINT_2F pos = to_pt(item.start);
            const D2D1_RECT_F tr = D2D1::RectF(pos.x, pos.y, img_rc.right - 2.0f, img_rc.bottom - 2.0f);
            // Subtle shadow for readability on any light/dark background
            ComPtr<ID2D1SolidColorBrush> shadow;
            const bool is_dark = (static_cast<int>(item.color.r) + item.color.g + item.color.b) < 180;
            const D2D1_COLOR_F sh_col = is_dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f)
                                                : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.65f);
            if (SUCCEEDED(rt->CreateSolidColorBrush(sh_col, shadow.ReleaseAndGetAddressOf())) && shadow) {
                const D2D1_RECT_F sr = D2D1::RectF(tr.left + 1.0f, tr.top + 1.0f, tr.right + 1.0f, tr.bottom + 1.0f);
                rt->DrawText(wtxt.c_str(), static_cast<UINT32>(wtxt.size()), fmt.Get(), sr, shadow.Get());
            }
            rt->DrawText(wtxt.c_str(), static_cast<UINT32>(wtxt.size()), fmt.Get(), tr, brush.Get());
            break;
        }

        case AnnotationTool::kMosaic: {
            if (image_bgra_.empty() || img_w_ <= 0 || img_h_ <= 0) break;
            const int32_t ix0 = std::clamp(static_cast<int32_t>(std::floor(std::min(item.start.x, item.end.x))), 0, img_w_);
            const int32_t iy0 = std::clamp(static_cast<int32_t>(std::floor(std::min(item.start.y, item.end.y))), 0, img_h_);
            const int32_t ix1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(item.start.x, item.end.x))), 0, img_w_);
            const int32_t iy1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(item.start.y, item.end.y))), 0, img_h_);
            if (ix1 <= ix0 || iy1 <= iy0) break;

            int32_t bs = std::clamp(static_cast<int32_t>(std::lround(item.stroke_width)), 4, 64);
            while (static_cast<int64_t>((ix1 - ix0 + bs - 1) / bs) *
                   static_cast<int64_t>((iy1 - iy0 + bs - 1) / bs) > 3600 && bs < 64) {
                bs *= 2;
            }
            const int32_t stride = img_w_ * 4;
            for (int32_t by = iy0; by < iy1; by += bs) {
                const int32_t by_end = std::min(iy1, by + bs);
                for (int32_t bx = ix0; bx < ix1; bx += bs) {
                    const int32_t bx_end = std::min(ix1, bx + bs);
                    uint64_t sum_b = 0, sum_g = 0, sum_r = 0, cnt = 0;
                    for (int32_t y = by; y < by_end; ++y) {
                        const uint8_t* row = image_bgra_.data() + static_cast<size_t>(y) * static_cast<size_t>(stride);
                        for (int32_t x = bx; x < bx_end; ++x) {
                            const uint8_t* p = row + static_cast<size_t>(x) * 4u;
                            sum_b += p[0];
                            sum_g += p[1];
                            sum_r += p[2];
                            ++cnt;
                        }
                    }
                    if (cnt == 0) continue;
                    brush->SetColor(D2D1::ColorF(
                        static_cast<float>(sum_r / cnt) / 255.0f,
                        static_cast<float>(sum_g / cnt) / 255.0f,
                        static_cast<float>(sum_b / cnt) / 255.0f,
                        1.0f));
                    rt->FillRectangle(
                        D2D1::RectF(
                            img_rc.left + static_cast<float>(bx) * sx,
                            img_rc.top + static_cast<float>(by) * sy,
                            img_rc.left + static_cast<float>(bx_end) * sx,
                            img_rc.top + static_cast<float>(by_end) * sy),
                        brush.Get());
                }
            }
            break;
        }

        case AnnotationTool::kRedact: {
            const float x0 = img_rc.left + std::min(item.start.x, item.end.x) * sx;
            const float y0 = img_rc.top + std::min(item.start.y, item.end.y) * sy;
            const float x1 = img_rc.left + std::max(item.start.x, item.end.x) * sx;
            const float y1 = img_rc.top + std::max(item.start.y, item.end.y) * sy;
            brush->SetColor(D2D1::ColorF(
                static_cast<float>(item.color.r) / 255.0f,
                static_cast<float>(item.color.g) / 255.0f,
                static_cast<float>(item.color.b) / 255.0f,
                1.0f));
            rt->FillRectangle(D2D1::RectF(x0, y0, x1, y1), brush.Get());
            break;
        }

        case AnnotationTool::kNone:
            break;
    }
}

void LiveStickyWindow::RenderAnnotationsLayer(ID2D1RenderTarget* rt, const D2D1_RECT_F& img_rc) const noexcept {
    if (rt == nullptr || annotations_.Empty() || img_w_ <= 0 || img_h_ <= 0) {
        return;
    }
    const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
    const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);

    rt->PushAxisAlignedClip(img_rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const auto& items = annotations_.Items();
    for (size_t i = 0; i < items.size(); ++i) {
        if (static_cast<int>(i) == editing_text_index_ && inline_edit_.IsValid()) {
            continue;
        }
        RenderSingleAnnotation(rt, items[i], img_rc, sx, sy);
    }
    if (annotations_.HasDraft()) {
        RenderSingleAnnotation(rt, annotations_.Draft(), img_rc, sx, sy);
    }
    rt->PopAxisAlignedClip();
}

void LiveStickyWindow::SetActiveAnnotationTool(AnnotationTool tool) noexcept {
    CommitInlineTextInput();
    const PhysicalRect img_scr = CurrentImageScreenRect();
    const bool was_annot = (active_tool_ != AnnotationTool::kNone);
    const bool was_tb = toolbar_visible_;
    active_tool_ = (active_tool_ == tool) ? AnnotationTool::kNone : tool;
    if (active_tool_ != AnnotationTool::kNone) {
        live_text_active_ = false;
        selection_.Clear();
    }
    const bool now_annot = (active_tool_ != AnnotationTool::kNone);
    const bool want_tb = mouse_inside_ || IsToolbarForcedVisible();
    toolbar_visible_ = want_tb;
    if (!toolbar_visible_) {
        hover_btn_ = ToolbarBtn::kNone;
        toolbar_above_ = false;
        toolbar_hits_.clear();
    }
    if (hwnd_.IsValid()) {
        ::KillTimer(hwnd_.Get(), kTimerToolbarHideId);
    }
    if (was_annot != now_annot || was_tb != toolbar_visible_) {
        ApplyAnchoredImageRect(img_scr);
    } else {
        Render();
    }
    if (toolbar_visible_ && !IsToolbarForcedVisible()) {
        ScheduleToolbarHideIfIdle(mouse_inside_ ? kToolbarIdleHideDelayMs : kToolbarHideDelayMs);
    }
}

LRESULT CALLBACK LiveStickyWindow::InlineEditProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    auto* self = reinterpret_cast<LiveStickyWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr || self->orig_edit_proc_ == nullptr) {
        return ::DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    if (msg == WM_KEYDOWN) {
        if (wparam == VK_RETURN) {
            self->CommitInlineTextInput();
            return 0;
        }
        if (wparam == VK_ESCAPE) {
            self->CancelInlineTextInput();
            return 0;
        }
    } else if (msg == WM_KILLFOCUS) {
        self->CommitInlineTextInput();
        return 0;
    }
    return ::CallWindowProcW(self->orig_edit_proc_, hwnd, msg, wparam, lparam);
}

void LiveStickyWindow::BeginInlineTextInput(float img_x, float img_y, int edit_index) noexcept {
    CommitInlineTextInput();
    if (!hwnd_.IsValid() || img_w_ <= 0 || img_h_ <= 0) return;

    float pos_x = img_x;
    float pos_y = img_y;
    float base_font_px = AnnotationFontSizeForPreset(size_preset_);
    std::wstring initial_text;
    editing_text_index_ = -1;

    if (edit_index >= 0 && static_cast<size_t>(edit_index) < annotations_.Items().size()) {
        const auto& existing = annotations_.Items()[static_cast<size_t>(edit_index)];
        if (existing.tool == AnnotationTool::kText) {
            pos_x = existing.start.x;
            pos_y = existing.start.y;
            base_font_px = std::max(10.0f, existing.font_size_px);
            initial_text = Utf8ToWideLossy(existing.text);
            editing_text_index_ = edit_index;
        }
    }

    D2D1_RECT_F img_rc{};
    ComputeLayoutMetrics(&img_rc, nullptr, nullptr, nullptr, nullptr);
    const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
    const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);
    const float fsize = std::max(12.0f, base_font_px * (sx + sy) * 0.5f);

    inline_text_pos_ = AnnotationPoint{pos_x, pos_y};
    const int ex = static_cast<int>(std::lround(img_rc.left + pos_x * sx));
    const int ey = static_cast<int>(std::lround(img_rc.top + pos_y * sy));
    const int eh = static_cast<int>(std::lround(fsize * 1.45f)) + 6;
    const int max_w = std::max(80, static_cast<int>(std::lround(img_rc.right)) - ex - 4);
    const int ew = std::min(max_w, std::max(140, static_cast<int>(std::lround(ScaleDip(180.0f)))));

    inline_edit_font_.Reset(::CreateFontW(
        -static_cast<int>(std::lround(fsize)), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));

    POINT scr_pt{ex, ey};
    ::ClientToScreen(hwnd_.Get(), &scr_pt);
    HWND edit = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"EDIT", initial_text.c_str(),
        WS_POPUP | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        scr_pt.x, scr_pt.y, ew, eh,
        hwnd_.Get(), nullptr, hinstance_, nullptr);
    if (edit == nullptr) {
        editing_text_index_ = -1;
        return;
    }

    inline_edit_.Reset(edit);
    if (inline_edit_font_.IsValid()) {
        ::SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(inline_edit_font_.Get()), TRUE);
    }
    ::SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    orig_edit_proc_ = reinterpret_cast<WNDPROC>(
        ::SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&LiveStickyWindow::InlineEditProc)));
    if (editing_text_index_ >= 0) {
        // Hide the underlying committed text while the live edit box is active.
        Render();
        ::SendMessageW(edit, EM_SETSEL, 0, -1);
    }
    ::SetFocus(edit);
}

void LiveStickyWindow::CommitInlineTextInput() noexcept {
    if (!inline_edit_.IsValid()) {
        editing_text_index_ = -1;
        return;
    }
    HWND edit = inline_edit_.Get();
    const int edit_idx = editing_text_index_;
    editing_text_index_ = -1;

    // Prevent re-entry via WM_KILLFOCUS during DestroyWindow
    ::SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
    if (orig_edit_proc_ != nullptr) {
        ::SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig_edit_proc_));
        orig_edit_proc_ = nullptr;
    }

    std::string utf8;
    const int len = ::GetWindowTextLengthW(edit);
    if (len > 0) {
        std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
        const int got = ::GetWindowTextW(edit, buf.data(), len + 1);
        buf.resize(static_cast<size_t>(std::max(0, got)));
        utf8 = WideToUtf8Lossy(buf);
    }

    if (edit_idx >= 0 && static_cast<size_t>(edit_idx) < annotations_.Items().size()) {
        if (!utf8.empty()) {
            (void)annotations_.UpdateItemText(static_cast<size_t>(edit_idx), std::move(utf8));
        } else {
            (void)annotations_.RemoveItemAt(static_cast<size_t>(edit_idx));
        }
    } else if (!utf8.empty()) {
        AnnotationItem item{};
        item.tool = AnnotationTool::kText;
        item.color = kAnnotationPalette[static_cast<size_t>(std::clamp(color_index_, 0, 5))];
        item.stroke_width = AnnotationStrokeForPreset(size_preset_);
        item.font_size_px = AnnotationFontSizeForPreset(size_preset_);
        item.start = inline_text_pos_;
        item.text = std::move(utf8);
        annotations_.AddItem(std::move(item));
    }
    inline_edit_.Reset();
    inline_edit_font_.Reset();
    Render();
    SyncMouseInsideFromCursor();
}

void LiveStickyWindow::CancelInlineTextInput() noexcept {
    editing_text_index_ = -1;
    if (!inline_edit_.IsValid()) return;
    HWND edit = inline_edit_.Get();
    ::SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
    if (orig_edit_proc_ != nullptr) {
        ::SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig_edit_proc_));
        orig_edit_proc_ = nullptr;
    }
    inline_edit_.Reset();
    inline_edit_font_.Reset();
    Render();
    SyncMouseInsideFromCursor();
}

void LiveStickyWindow::InvalidateOcrState() noexcept {
    if (active_ocr_job_) {
        active_ocr_job_->cancelled.store(true, std::memory_order_release);
        active_ocr_job_.reset();
    }
    ocr_running_ = false;
    ocr_ready_ = false;
    live_text_active_ = false;
    selection_.Clear();
    ocr_doc_.lines.clear();
    ScheduleToolbarHideIfIdle();
}

void LiveStickyWindow::SyncPrivacyRedactionToHistory() noexcept {
    if (recent_capture_id_ == 0 || !on_privacy_sync_ ||
        image_bgra_.empty() || img_w_ <= 0 || img_h_ <= 0) {
        return;
    }
    std::vector<uint8_t> synced = image_bgra_;
    ApplyPrivacyAnnotationsToBgra(
        synced.data(), img_w_, img_h_, img_w_ * 4, annotations_.Items());
    on_privacy_sync_(recent_capture_id_, img_w_, img_h_, std::move(synced));
}

void LiveStickyWindow::OnAnnotationsMutated(bool privacy_affected) noexcept {
    if (!privacy_affected) {
        return;
    }
    InvalidateOcrState();
    SyncPrivacyRedactionToHistory();
}

void LiveStickyWindow::AddAnnotation(AnnotationItem item) noexcept {
    const bool is_privacy = IsPrivacyAnnotationTool(item.tool);
    annotations_.AddItem(std::move(item));
    OnAnnotationsMutated(is_privacy);
    if (hwnd_.IsValid()) {
        Render();
    }
}

bool LiveStickyWindow::UndoLastAnnotation() noexcept {
    if (!annotations_.CanUndo()) return false;
    const bool was_privacy = IsPrivacyAnnotationTool(annotations_.Items().back().tool);
    if (!annotations_.Undo()) return false;
    OnAnnotationsMutated(was_privacy);
    return true;
}

bool LiveStickyWindow::RedoLastAnnotation() noexcept {
    if (!annotations_.CanRedo()) return false;
    if (!annotations_.Redo()) return false;
    const bool is_privacy = !annotations_.Items().empty() &&
                            IsPrivacyAnnotationTool(annotations_.Items().back().tool);
    OnAnnotationsMutated(is_privacy);
    return true;
}

bool LiveStickyWindow::BakeAnnotatedImageBgra(std::vector<uint8_t>* out_bgra) noexcept {
    CommitInlineTextInput();
    if (out_bgra == nullptr) return false;
    out_bgra->clear();
    if (img_w_ <= 0 || img_h_ <= 0 || image_bgra_.empty()) return false;

    if (annotations_.Empty()) {
        *out_bgra = image_bgra_;
        return true;
    }
    // Fail-closed: NEVER fall back to raw unredacted image_bgra_ when annotations exist!
    if (d2d_shared_ == nullptr || d2d_shared_->D2dFactory() == nullptr) {
        return false;
    }

    // Bake all annotations (including irreversible mosaic & opaque redaction) onto a 1:1 top-down DIB
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = img_w_;
    bmi.bmiHeader.biHeight = -img_h_;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    UniqueMemoryDc dc(::CreateCompatibleDC(nullptr));
    UniqueBitmap dib(::CreateDIBSection(dc.Get(), &bmi, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!dc.IsValid() || !dib.IsValid() || bits == nullptr) {
        return false;
    }
    HGDIOBJ old_bmp = ::SelectObject(dc.Get(), dib.Get());

    bool rendered = false;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    ComPtr<ID2D1DCRenderTarget> dc_rt;
    const RECT bind_rc{0, 0, img_w_, img_h_};
    if (SUCCEEDED(d2d_shared_->D2dFactory()->CreateDCRenderTarget(&props, dc_rt.ReleaseAndGetAddressOf())) &&
        dc_rt && SUCCEEDED(dc_rt->BindDC(dc.Get(), &bind_rc))) {
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        ComPtr<ID2D1Bitmap> bmp;
        if (SUCCEEDED(dc_rt->CreateBitmap(
                D2D1::SizeU(static_cast<UINT32>(img_w_), static_cast<UINT32>(img_h_)),
                image_bgra_.data(), static_cast<UINT32>(img_w_ * 4), bp, bmp.ReleaseAndGetAddressOf())) && bmp) {
            const D2D1_RECT_F full = D2D1::RectF(0.0f, 0.0f, static_cast<float>(img_w_), static_cast<float>(img_h_));
            dc_rt->BeginDraw();
            dc_rt->DrawBitmap(bmp.Get(), full, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            RenderAnnotationsLayer(dc_rt.Get(), full);
            rendered = SUCCEEDED(dc_rt->EndDraw());
        }
    }
    ::GdiFlush();
    if (rendered) {
        const size_t total_bytes = static_cast<size_t>(img_w_) * static_cast<size_t>(img_h_) * 4u;
        out_bgra->resize(total_bytes);
        std::memcpy(out_bgra->data(), bits, total_bytes);
    }
    ::SelectObject(dc.Get(), old_bmp);
    return rendered;
}

void LiveStickyWindow::CopyAnnotatedImageToClipboard() noexcept {
    std::vector<uint8_t> baked;
    if (!BakeAnnotatedImageBgra(&baked)) {
        ShowBannerStatus(
            Tr(L"\u56FE\u50CF\u5408\u6210\u5931\u8D25\uFF0C\u5DF2\u53D6\u6D88\u590D\u5236\u4EE5\u9632\u539F\u56FE\u6CC4\u9732",
               L"Compositing failed; copy cancelled to protect redactions"),
            3200);
        return;
    }
    if (WriteStickyImageToClipboard(hwnd_.Get(), baked.data(), img_w_, img_h_, img_w_ * 4).ok()) {
        ShowBannerStatus(annotations_.Empty()
            ? Tr(L"\u2713 \u5DF2\u590D\u5236\u622A\u56FE\u5230\u526A\u8D34\u677F", L"\u2713 Screenshot copied to clipboard")
            : Tr(L"\u2713 \u5DF2\u590D\u5236\u5E26\u6807\u6CE8\u622A\u56FE\u5230\u526A\u8D34\u677F", L"\u2713 Annotated image copied"));
    } else {
        ShowBannerStatus(Tr(L"\u5199\u5165\u526A\u8D34\u677F\u5931\u8D25", L"Failed to write clipboard"), 2600);
    }
}

void LiveStickyWindow::SaveAnnotatedImageToPngFile() noexcept {
    std::vector<uint8_t> baked;
    if (!BakeAnnotatedImageBgra(&baked)) {
        ShowBannerStatus(
            Tr(L"\u56FE\u50CF\u5408\u6210\u5931\u8D25\uFF0C\u5DF2\u53D6\u6D88\u4FDD\u5B58\u4EE5\u9632\u539F\u56FE\u6CC4\u9732",
               L"Compositing failed; save cancelled to protect redactions"),
            3200);
        return;
    }

    const int32_t save_w = img_w_;
    const int32_t save_h = img_h_;
    const std::shared_ptr<bool> alive = alive_flag_;

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t file_buf[MAX_PATH]{};
    std::swprintf(
        file_buf,
        MAX_PATH,
        L"LivePin_%04u%02u%02u_%02u%02u%02u.png",
        static_cast<unsigned>(st.wYear),
        static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay),
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond));

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_.Get();
    ofn.lpstrFilter = Tr(L"PNG \u56FE\u7247 (*.png)\0*.png\0\u6240\u6709\u6587\u4EF6 (*.*)\0*.*\0",
                         L"PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0");
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetSaveFileNameW(&ofn)) {
        const Status save_st = SaveBgraImageToPngFile(file_buf, baked.data(), save_w, save_h, save_w * 4);
        if (alive && *alive) {
            if (save_st.ok()) {
                ShowBannerStatus(Tr(L"\u2713 \u5DF2\u4FDD\u5B58 PNG \u56FE\u7247", L"\u2713 Saved PNG image"));
            } else {
                ShowBannerStatus(Utf8ToWideLossy(save_st.message), 2800);
            }
        }
    }
    if (alive && *alive) {
        SyncMouseInsideFromCursor();
    }
}

}  // namespace livepin
