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
    float* out_tb_y,
    float* out_tb_h) const noexcept {
    const float tb_h = std::round(ScaleDip(static_cast<float>(kToolbarHeightDip)));
    const float cw = static_cast<float>(std::max<int32_t>(1, rt_w_));
    const float ch = static_cast<float>(std::max<int32_t>(1, rt_h_));
    const float pad = static_cast<float>(kFramePadPx);

    const float avail_w = std::max(1.0f, cw - pad * 2.0f);
    const float avail_h = std::max(1.0f, ch - pad * 2.0f - tb_h);
    float draw_w = avail_w;
    float draw_h = avail_h;
    if (img_w_ > 0 && img_h_ > 0) {
        // Strictly preserve aspect ratio so narrow or tiny captures are never stretched.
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
    if (out_tb_y != nullptr) *out_tb_y = pad + avail_h;
    if (out_tb_h != nullptr) *out_tb_h = tb_h;
}

bool LiveStickyWindow::ScreenToImageCoords(int32_t client_x, int32_t client_y, float* out_ix, float* out_iy) const noexcept {
    D2D1_RECT_F img_rc{};
    ComputeLayoutMetrics(&img_rc, nullptr, nullptr);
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
            96.0f, 96.0f);  // 1:1 physical pixels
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

void LiveStickyWindow::RebuildToolbarButtons(float top_px, float width_px, float height_px) noexcept {
    toolbar_hits_.clear();
    const float gap = ScaleDip(6.0f);
    const float pad_y = ScaleDip(4.0f);
    const float close_w = ScaleDip(26.0f);
    const float start_x = static_cast<float>(kFramePadPx) + ScaleDip(6.0f);
    const float max_x = width_px - static_cast<float>(kFramePadPx) - ScaleDip(4.0f);

    auto push_btn = [&](ToolbarBtn id, const wchar_t* label, float bx, float bw) {
        ToolbarHit hit{};
        hit.id = id;
        hit.label = label;
        hit.rect = RECT{
            static_cast<LONG>(std::lround(bx)),
            static_cast<LONG>(std::lround(top_px + pad_y)),
            static_cast<LONG>(std::lround(bx + bw)),
            static_cast<LONG>(std::lround(top_px + height_px - pad_y))};
        toolbar_hits_.push_back(hit);
    };

    const float close_x = std::max(start_x, max_x - close_w);
    const float action_limit_x = close_x - gap;

    // Primary action: clearly named "提取文字" (toggles to "退出选字" when active)
    const wchar_t* extract_lbl = live_text_active_ ? L"\u9000\u51FA\u9009\u5B57" : L"\u63D0\u53D6\u6587\u5B57";
    const float extract_w = std::min(ScaleDip(68.0f), std::max(ScaleDip(54.0f), action_limit_x - start_x));
    float x = start_x;
    if (x + extract_w <= action_limit_x + 1.0f) {
        push_btn(ToolbarBtn::kExtractText, extract_lbl, x, extract_w);
        x += extract_w + gap;
    }

    // Contextual "复制选中" button appears only when text is highlighted
    if (live_text_active_ && ocr_ready_ && !selection_.IsEmpty()) {
        const float copy_w = ScaleDip(68.0f);
        if (x + copy_w <= action_limit_x + 1.0f) {
            push_btn(ToolbarBtn::kCopySelection, L"\u590D\u5236\u9009\u4E2D", x, copy_w);
        }
    }

    push_btn(ToolbarBtn::kClose, L"\u2715", close_x, close_w);
}

void LiveStickyWindow::Render() noexcept {
    if (!EnsureRenderTarget()) {
        return;
    }

    D2D1_RECT_F img_rc{};
    float tb_y = 0.0f, tb_h = 0.0f;
    ComputeLayoutMetrics(&img_rc, &tb_y, &tb_h);
    RebuildToolbarButtons(tb_y, static_cast<float>(rt_w_), tb_h);

    rt_->BeginDraw();
    rt_->Clear(Rgba(15, 23, 42));

    // 1. Original high-DPI screenshot bitmap (1:1 aspect ratio)
    if (image_bitmap_) {
        rt_->DrawBitmap(image_bitmap_.Get(), img_rc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    // 2. Live Text OCR underlines & drag-selection highlight layer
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

    // 3. Minimal bottom toolbar & transient status pill
    RenderToolbar(rt_.Get(), tb_y, static_cast<float>(rt_w_), tb_h);
    if (status_visible_ && !status_text_.empty()) {
        RenderStatusPill(
            rt_.Get(),
            D2D1::RectF(
                static_cast<float>(kFramePadPx),
                static_cast<float>(kFramePadPx),
                static_cast<float>(rt_w_ - kFramePadPx),
                tb_y));
    }

    // 4. Outer accent frame
    const D2D1_COLOR_F border_col = live_text_active_ ? Rgba(20, 184, 166) : Rgba(71, 85, 105);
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

void LiveStickyWindow::RenderToolbar(ID2D1HwndRenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, btn_bg, btn_hover, btn_active, btn_copy, txt_br;
    rt->CreateSolidColorBrush(Rgba(18, 22, 29), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(30, 41, 59), btn_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(51, 65, 85), btn_hover.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(20, 184, 166), btn_active.ReleaseAndGetAddressOf());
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
        ID2D1SolidColorBrush* fill = btn_bg.Get();
        if (hit.id == ToolbarBtn::kExtractText && live_text_active_) {
            fill = btn_active.Get();
        } else if (hit.id == ToolbarBtn::kCopySelection) {
            fill = (hover_btn_ == hit.id) ? btn_active.Get() : btn_copy.Get();
        } else if (hover_btn_ == hit.id) {
            fill = btn_hover.Get();
        }
        D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(hit.rect.left), static_cast<float>(hit.rect.top),
            static_cast<float>(hit.rect.right), static_cast<float>(hit.rect.bottom));
        if (fill) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 4.0f, 4.0f), fill);
        }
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
