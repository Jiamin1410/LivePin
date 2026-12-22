#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

D2D1_COLOR_F Rgba(float r, float g, float b, float a = 1.0f) noexcept {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

}  // namespace

float LiveStickyWindow::ScaleDip(float dip) const noexcept {
    return dip * static_cast<float>(DpiScaleFactor(dpi_));
}

void LiveStickyWindow::ComputeLayoutMetrics(
    D2D1_RECT_F* out_img_rc,
    float* out_style_y,
    float* out_style_h,
    float* out_tb_y,
    float* out_tb_h) const noexcept {
    const float tb_h = std::round(ScaleDip(static_cast<float>(kToolbarHeightDip)));
    const float style_h = (active_tool_ != AnnotationTool::kNone)
                              ? std::round(ScaleDip(static_cast<float>(kStyleBarHeightDip)))
                              : 0.0f;
    const float cw = static_cast<float>(std::max<int32_t>(1, rt_w_));
    const float ch = static_cast<float>(std::max<int32_t>(1, rt_h_));
    const float pad = static_cast<float>(kFramePadPx);

    const float avail_w = std::max(1.0f, cw - pad * 2.0f);
    const float avail_h = std::max(1.0f, ch - pad * 2.0f - tb_h - style_h);
    float draw_w = avail_w;
    float draw_h = avail_h;
    if (img_w_ > 0 && img_h_ > 0) {
        const float fit = std::min(
            avail_w / static_cast<float>(img_w_),
            avail_h / static_cast<float>(img_h_));
        draw_w = std::max(1.0f, std::round(static_cast<float>(img_w_) * fit));
        draw_h = std::max(1.0f, std::round(static_cast<float>(img_h_) * fit));
    }
    const float img_x = pad + std::floor((avail_w - draw_w) * 0.5f);
    const float img_y = pad + std::floor((avail_h - draw_h) * 0.5f);
    if (out_img_rc != nullptr) {
        *out_img_rc = D2D1::RectF(img_x, img_y, img_x + draw_w, img_y + draw_h);
    }
    if (out_style_y != nullptr) *out_style_y = pad + avail_h;
    if (out_style_h != nullptr) *out_style_h = style_h;
    if (out_tb_y != nullptr) *out_tb_y = pad + avail_h + style_h;
    if (out_tb_h != nullptr) *out_tb_h = tb_h;
}

bool LiveStickyWindow::ScreenToImageCoords(int32_t client_x, int32_t client_y, float* out_ix, float* out_iy) const noexcept {
    D2D1_RECT_F img_rc{};
    ComputeLayoutMetrics(&img_rc, nullptr, nullptr, nullptr, nullptr);
    const float rw = img_rc.right - img_rc.left;
    const float rh = img_rc.bottom - img_rc.top;
    if (rw <= 0.0f || rh <= 0.0f || img_w_ <= 0 || img_h_ <= 0) {
        return false;
    }
    const float cx = static_cast<float>(client_x);
    const float cy = static_cast<float>(client_y);
    if (out_ix != nullptr) *out_ix = (cx - img_rc.left) * static_cast<float>(img_w_) / rw;
    if (out_iy != nullptr) *out_iy = (cy - img_rc.top) * static_cast<float>(img_h_) / rh;
    return cx >= img_rc.left && cx <= img_rc.right && cy >= img_rc.top && cy <= img_rc.bottom;
}

bool LiveStickyWindow::EnsureRenderTarget() noexcept {
    if (!hwnd_.IsValid() || d2d_shared_ == nullptr || d2d_shared_->D2dFactory() == nullptr) {
        return false;
    }
    RECT rc{};
    ::GetClientRect(hwnd_.Get(), &rc);
    const int32_t cw = std::max<int32_t>(1, rc.right - rc.left);
    const int32_t ch = std::max<int32_t>(1, rc.bottom - rc.top);

    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
            hwnd_.Get(),
            D2D1::SizeU(static_cast<UINT32>(cw), static_cast<UINT32>(ch)),
            D2D1_PRESENT_OPTIONS_NONE);
        if (FAILED(d2d_shared_->D2dFactory()->CreateHwndRenderTarget(
                rt_props, hwnd_props, rt_.ReleaseAndGetAddressOf()))) {
            return false;
        }
        rt_w_ = cw;
        rt_h_ = ch;
    } else if (cw != rt_w_ || ch != rt_h_) {
        if (FAILED(rt_->Resize(D2D1::SizeU(static_cast<UINT32>(cw), static_cast<UINT32>(ch))))) {
            DiscardRenderTarget();
            return false;
        }
        rt_w_ = cw;
        rt_h_ = ch;
    }

    if (!image_bitmap_ && !image_bgra_.empty() && img_w_ > 0 && img_h_ > 0) {
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        (void)rt_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(img_w_), static_cast<UINT32>(img_h_)),
            image_bgra_.data(),
            static_cast<UINT32>(img_w_ * 4),
            bp,
            image_bitmap_.ReleaseAndGetAddressOf());
    }
    return static_cast<bool>(rt_);
}

void LiveStickyWindow::DiscardRenderTarget() noexcept {
    image_bitmap_.Reset();
    rt_.Reset();
    rt_w_ = 0;
    rt_h_ = 0;
}

void LiveStickyWindow::RebuildToolbarButtons(
    float style_y,
    float style_h,
    float tb_y,
    float width_px,
    float tb_h) noexcept {
    toolbar_hits_.clear();
    const float gap = ScaleDip(4.0f);
    const float pad_y = ScaleDip(4.0f);
    const float close_w = ScaleDip(26.0f);
    const float more_w = ScaleDip(26.0f);
    const float start_x = static_cast<float>(kFramePadPx) + ScaleDip(6.0f);
    const float max_x = width_px - static_cast<float>(kFramePadPx) - ScaleDip(4.0f);

    auto push_hit = [&](ToolbarBtn id, const wchar_t* label, float bx, float by, float bw, float bh) {
        ToolbarHit hit{};
        hit.id = id;
        hit.label = label;
        hit.rect = RECT{
            static_cast<LONG>(std::lround(bx)),
            static_cast<LONG>(std::lround(by)),
            static_cast<LONG>(std::lround(bx + bw)),
            static_cast<LONG>(std::lround(by + bh))};
        toolbar_hits_.push_back(hit);
    };

    // 1. Contextual style sub-bar (color swatches + thickness) when an annotation tool is active
    if (style_h > 4.0f) {
        const float dot = ScaleDip(16.0f);
        const float dot_y = style_y + (style_h - dot) * 0.5f;
        float sx = start_x;
        for (int i = 0; i < 6; ++i) {
            if (sx + dot > max_x) break;
            push_hit(static_cast<ToolbarBtn>(static_cast<uint8_t>(ToolbarBtn::kColor0) + i), L"", sx, dot_y, dot, dot);
            sx += dot + ScaleDip(6.0f);
        }
        sx += ScaleDip(6.0f);
        static const wchar_t* kSizeLbls[3] = {L"\u7EC6", L"\u4E2D", L"\u7C97"};  // 细 中 粗
        const float sw_btn = ScaleDip(24.0f);
        const float sh_btn = ScaleDip(18.0f);
        const float sy_btn = style_y + (style_h - sh_btn) * 0.5f;
        for (int i = 0; i < 3; ++i) {
            if (sx + sw_btn > max_x) break;
            push_hit(static_cast<ToolbarBtn>(static_cast<uint8_t>(ToolbarBtn::kSize0) + i), kSizeLbls[i], sx, sy_btn, sw_btn, sh_btn);
            sx += sw_btn + ScaleDip(3.0f);
        }
    }

    // 2. Main action toolbar
    struct Spec { ToolbarBtn id; const wchar_t* label; float dip_w; };
    const bool has_sel = live_text_active_ && ocr_ready_ && !selection_.IsEmpty();
    std::vector<Spec> actions = {
        {ToolbarBtn::kExtractText, live_text_active_ ? L"\u9000\u51FA\u9009\u5B57" : L"\u63D0\u53D6\u6587\u5B57", 62.0f},
        {ToolbarBtn::kAnnotRect, L"\u753B\u6846", 40.0f},
        {ToolbarBtn::kAnnotArrow, L"\u7BAD\u5934", 40.0f},
        {ToolbarBtn::kAnnotBrush, L"\u753B\u7B14", 40.0f},
        {ToolbarBtn::kAnnotText, L"\u6253\u5B57", 40.0f}
    };
    if (annotations_.CanUndo()) {
        actions.push_back({ToolbarBtn::kAnnotUndo, L"\u64A4\u9500", 40.0f});
    }
    if (has_sel) {
        actions.push_back({ToolbarBtn::kCopyAction, L"\u590D\u5236\u9009\u4E2D", 62.0f});
    } else if (!annotations_.Empty()) {
        actions.push_back({ToolbarBtn::kCopyAction, L"\u590D\u5236\u622A\u56FE", 62.0f});
    }

    float total_w = 0.0f;
    for (const auto& s : actions) total_w += ScaleDip(s.dip_w) + gap;
    const bool all_fit = (start_x + total_w + close_w <= max_x + 0.5f);
    const float right_reserve = all_fit ? (close_w + gap) : (more_w + gap + close_w + gap);
    const float limit_x = max_x - right_reserve;

    float x = start_x;
    for (const auto& s : actions) {
        const float bw = ScaleDip(s.dip_w);
        if (x + bw > limit_x + 0.5f) break;
        push_hit(s.id, s.label, x, tb_y + pad_y, bw, tb_h - pad_y * 2.0f);
        x += bw + gap;
    }

    const float close_x = std::max(x, max_x - close_w);
    if (!all_fit) {
        const float more_x = std::max(x, close_x - gap - more_w);
        if (more_x + more_w <= close_x - 1.0f) {
            push_hit(ToolbarBtn::kMore, L"\u22EF", more_x, tb_y + pad_y, more_w, tb_h - pad_y * 2.0f);
        }
    }
    push_hit(ToolbarBtn::kClose, L"\u2715", close_x, tb_y + pad_y, close_w, tb_h - pad_y * 2.0f);
}

void LiveStickyWindow::Render() noexcept {
    if (!EnsureRenderTarget()) {
        return;
    }

    D2D1_RECT_F img_rc{};
    float style_y = 0.0f, style_h = 0.0f, tb_y = 0.0f, tb_h = 0.0f;
    ComputeLayoutMetrics(&img_rc, &style_y, &style_h, &tb_y, &tb_h);
    RebuildToolbarButtons(style_y, style_h, tb_y, static_cast<float>(rt_w_), tb_h);

    rt_->BeginDraw();
    rt_->Clear(Rgba(15, 23, 42));

    // 1. Original high-DPI screenshot bitmap (1:1 aspect ratio)
    if (image_bitmap_) {
        rt_->DrawBitmap(image_bitmap_.Get(), img_rc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    // 2. Vector annotations layer (Rect, Arrow, Brush, Text)
    RenderAnnotationsLayer(rt_.Get(), img_rc);

    // 3. Live Text OCR underlines & drag-selection highlight layer
    if (live_text_active_ && ocr_ready_ && img_w_ > 0 && img_h_ > 0) {
        const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
        const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);

        ComPtr<ID2D1SolidColorBrush> hint_brush;
        rt_->CreateSolidColorBrush(Rgba(20, 184, 166, 0.35f), hint_brush.ReleaseAndGetAddressOf());
        if (hint_brush) {
            for (const auto& line : ocr_doc_.lines) {
                const float lx0 = img_rc.left + static_cast<float>(line.bounds.x) * sx;
                const float lx1 = img_rc.left + static_cast<float>(line.bounds.Right()) * sx;
                const float ly = img_rc.top + static_cast<float>(line.bounds.Bottom()) * sy;
                rt_->DrawLine(D2D1::Point2F(lx0, ly), D2D1::Point2F(lx1, ly), hint_brush.Get(), 1.0f);
            }
        }

        if (!selection_.IsEmpty()) {
            const auto rects = ComputeSelectionHighlightRects(ocr_doc_, selection_);
            ComPtr<ID2D1SolidColorBrush> sel_brush;
            rt_->CreateSolidColorBrush(Rgba(59, 130, 246, 0.38f), sel_brush.ReleaseAndGetAddressOf());
            if (sel_brush) {
                for (const auto& r : rects) {
                    D2D1_RECT_F dr = D2D1::RectF(
                        img_rc.left + static_cast<float>(r.x) * sx,
                        img_rc.top + static_cast<float>(r.y) * sy,
                        img_rc.left + static_cast<float>(r.Right()) * sx,
                        img_rc.top + static_cast<float>(r.Bottom()) * sy);
                    rt_->FillRectangle(dr, sel_brush.Get());
                }
            }
        }
    }

    // 4. Contextual style bar + bottom toolbar + transient status pill
    if (style_h > 4.0f) {
        RenderStyleBar(rt_.Get(), style_y, static_cast<float>(rt_w_), style_h);
    }
    RenderToolbar(rt_.Get(), tb_y, static_cast<float>(rt_w_), tb_h);
    if (status_visible_ && !status_text_.empty()) {
        RenderStatusPill(
            rt_.Get(),
            D2D1::RectF(
                static_cast<float>(kFramePadPx),
                static_cast<float>(kFramePadPx),
                static_cast<float>(rt_w_ - kFramePadPx),
                style_y));
    }

    // 5. Outer accent frame
    const D2D1_COLOR_F border_col = (active_tool_ != AnnotationTool::kNone)
        ? Rgba(239, 68, 68)
        : (live_text_active_ ? Rgba(20, 184, 166) : Rgba(71, 85, 105));
    ComPtr<ID2D1SolidColorBrush> bdr_brush;
    rt_->CreateSolidColorBrush(border_col, bdr_brush.ReleaseAndGetAddressOf());
    if (bdr_brush) {
        rt_->DrawRectangle(
            D2D1::RectF(1.0f, 1.0f, static_cast<float>(rt_w_) - 1.0f, static_cast<float>(rt_h_) - 1.0f),
            bdr_brush.Get(), 2.0f);
    }

    const HRESULT hr = rt_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        DiscardRenderTarget();
    }
}

void LiveStickyWindow::RenderStyleBar(ID2D1HwndRenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, ring_br, btn_bg, btn_act, txt_br;
    rt->CreateSolidColorBrush(Rgba(24, 30, 40), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(248, 250, 252), ring_br.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(38, 49, 66), btn_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(59, 130, 246), btn_act.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(241, 245, 249), txt_br.ReleaseAndGetAddressOf());
    if (bar_bg) {
        rt->FillRectangle(D2D1::RectF(0.0f, top_px, width_px, top_px + height_px), bar_bg.Get());
    }

    ComPtr<IDWriteTextFormat> fmt;
    if (d2d_shared_ != nullptr && d2d_shared_->DWriteFactory() != nullptr) {
        (void)d2d_shared_->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            ScaleDip(10.5f), L"zh-CN", fmt.ReleaseAndGetAddressOf());
        if (fmt) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    for (const auto& hit : toolbar_hits_) {
        const uint8_t code = static_cast<uint8_t>(hit.id);
        if (code >= static_cast<uint8_t>(ToolbarBtn::kColor0) && code <= static_cast<uint8_t>(ToolbarBtn::kColor5)) {
            const int ci = code - static_cast<uint8_t>(ToolbarBtn::kColor0);
            const auto c = kAnnotationPalette[static_cast<size_t>(ci)];
            ComPtr<ID2D1SolidColorBrush> sw;
            rt->CreateSolidColorBrush(Rgba(c.r, c.g, c.b), sw.ReleaseAndGetAddressOf());
            const float cx = (hit.rect.left + hit.rect.right) * 0.5f;
            const float cy = (hit.rect.top + hit.rect.bottom) * 0.5f;
            const float rad = (hit.rect.right - hit.rect.left) * 0.42f;
            if (sw) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), sw.Get());
            if (ci == color_index_ && ring_br) {
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad + 1.8f, rad + 1.8f), ring_br.Get(), 1.8f);
            }
        } else if (code >= static_cast<uint8_t>(ToolbarBtn::kSize0) && code <= static_cast<uint8_t>(ToolbarBtn::kSize2)) {
            const int si = code - static_cast<uint8_t>(ToolbarBtn::kSize0);
            D2D1_RECT_F r = D2D1::RectF(
                static_cast<float>(hit.rect.left), static_cast<float>(hit.rect.top),
                static_cast<float>(hit.rect.right), static_cast<float>(hit.rect.bottom));
            ID2D1SolidColorBrush* fill = (si == size_preset_) ? btn_act.Get() : btn_bg.Get();
            if (fill) rt->FillRoundedRectangle(D2D1::RoundedRect(r, 3.0f, 3.0f), fill);
            if (fmt && txt_br) {
                rt->DrawText(hit.label, static_cast<UINT32>(std::wcslen(hit.label)), fmt.Get(), r, txt_br.Get());
            }
        }
    }
}

void LiveStickyWindow::RenderToolbar(ID2D1HwndRenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, btn_bg, btn_hover, btn_active, btn_annot, btn_copy, txt_br;
    rt->CreateSolidColorBrush(Rgba(18, 22, 29), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(30, 41, 59), btn_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(51, 65, 85), btn_hover.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(20, 184, 166), btn_active.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(220, 38, 38), btn_annot.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(37, 99, 235), btn_copy.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(241, 245, 249), txt_br.ReleaseAndGetAddressOf());
    if (bar_bg) {
        rt->FillRectangle(D2D1::RectF(0.0f, top_px, width_px, top_px + height_px), bar_bg.Get());
    }

    ComPtr<IDWriteTextFormat> fmt;
    if (d2d_shared_ == nullptr ||
        FAILED(d2d_shared_->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            ScaleDip(11.5f), L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
        return;
    }
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    for (const auto& hit : toolbar_hits_) {
        const uint8_t code = static_cast<uint8_t>(hit.id);
        if (code >= static_cast<uint8_t>(ToolbarBtn::kColor0)) continue;

        ID2D1SolidColorBrush* fill = btn_bg.Get();
        if (hit.id == ToolbarBtn::kExtractText && live_text_active_) {
            fill = btn_active.Get();
        } else if ((hit.id == ToolbarBtn::kAnnotRect && active_tool_ == AnnotationTool::kRect) ||
                   (hit.id == ToolbarBtn::kAnnotArrow && active_tool_ == AnnotationTool::kArrow) ||
                   (hit.id == ToolbarBtn::kAnnotBrush && active_tool_ == AnnotationTool::kBrush) ||
                   (hit.id == ToolbarBtn::kAnnotText && active_tool_ == AnnotationTool::kText)) {
            fill = btn_annot.Get();
        } else if (hit.id == ToolbarBtn::kCopyAction) {
            fill = (hover_btn_ == hit.id) ? btn_active.Get() : btn_copy.Get();
        } else if (hover_btn_ == hit.id) {
            fill = btn_hover.Get();
        }
        D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(hit.rect.left), static_cast<float>(hit.rect.top),
            static_cast<float>(hit.rect.right), static_cast<float>(hit.rect.bottom));
        if (fill) rt->FillRoundedRectangle(D2D1::RoundedRect(r, 4.0f, 4.0f), fill);
        if (txt_br) {
            rt->DrawText(hit.label, static_cast<UINT32>(std::wcslen(hit.label)), fmt.Get(), r, txt_br.Get());
        }
    }
}

void LiveStickyWindow::RenderStatusPill(ID2D1HwndRenderTarget* rt, const D2D1_RECT_F& area_rect) noexcept {
    if (d2d_shared_ == nullptr || status_text_.empty()) return;
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(d2d_shared_->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            ScaleDip(12.0f), L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
        return;
    }
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    const float pill_w = std::min(area_rect.right - area_rect.left - 12.0f,
                                  ScaleDip(static_cast<float>(status_text_.size()) * 9.5f + 28.0f));
    const float pill_h = ScaleDip(28.0f);
    const float cx = (area_rect.left + area_rect.right) * 0.5f;
    D2D1_RECT_F pr = D2D1::RectF(cx - pill_w * 0.5f, area_rect.top + 8.0f,
                                 cx + pill_w * 0.5f, area_rect.top + 8.0f + pill_h);

    ComPtr<ID2D1SolidColorBrush> bg, fg;
    rt->CreateSolidColorBrush(Rgba(15, 23, 42, 0.88f), bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(94, 234, 212), fg.ReleaseAndGetAddressOf());
    if (bg) rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 6.0f, 6.0f), bg.Get());
    if (fg) rt->DrawText(status_text_.c_str(), static_cast<UINT32>(status_text_.size()), fmt.Get(), pr, fg.Get());
}

}  // namespace livepin
