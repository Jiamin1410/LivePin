#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>

#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

D2D1_COLOR_F Rgba(float r, float g, float b, float a = 1.0f) noexcept {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

ComPtr<IDWriteTextLayout> CreateFittedLayout(
    IDWriteFactory* dwrite,
    const std::wstring& text,
    float max_w,
    float max_h,
    float min_font_px,
    float max_font_px) noexcept {
    if (dwrite == nullptr || text.empty() || max_w <= 2.0f || max_h <= 2.0f) {
        return {};
    }
    float lo = min_font_px;
    float hi = std::max(min_font_px, max_font_px);
    ComPtr<IDWriteTextLayout> best;

    for (int iter = 0; iter < 6; ++iter) {
        const float mid = (lo + hi) * 0.5f;
        ComPtr<IDWriteTextFormat> fmt;
        if (FAILED(dwrite->CreateTextFormat(
                L"Microsoft YaHei UI", nullptr,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                mid, L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
            break;
        }
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()),
                fmt.Get(), max_w, max_h * 2.0f, layout.ReleaseAndGetAddressOf()))) {
            break;
        }
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m)) && m.height <= max_h + 2.0f && m.widthIncludingTrailingWhitespace <= max_w + 2.0f) {
            best = layout;
            lo = mid;
        } else {
            hi = mid;
        }
    }
    if (!best) {
        ComPtr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dwrite->CreateTextFormat(
                L"Microsoft YaHei UI", nullptr,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                min_font_px, L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            (void)dwrite->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()),
                fmt.Get(), max_w, max_h, best.ReleaseAndGetAddressOf());
        }
    }
    return best;
}

}  // namespace

float LiveStickyWindow::ScaleDip(float dip) const noexcept {
    return dip * static_cast<float>(DpiScaleFactor(dpi_));
}

void LiveStickyWindow::ComputeLayoutMetrics(
    D2D1_RECT_F* out_img_rc,
    float* out_tb_y,
    float* out_tb_h,
    float* out_drawer_x,
    float* out_drawer_w) const noexcept {
    const float tb_h = std::round(ScaleDip(static_cast<float>(kToolbarHeightDip)));
    const float drawer_w = show_drawer_ ? std::round(ScaleDip(static_cast<float>(kDrawerWidthDip))) : 0.0f;
    const float cw = static_cast<float>(std::max<int32_t>(1, rt_w_));
    const float ch = static_cast<float>(std::max<int32_t>(1, rt_h_));
    const float pad = static_cast<float>(kFramePadPx);

    const float avail_w = std::max(1.0f, cw - pad * 2.0f - drawer_w);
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
    if (out_drawer_x != nullptr) *out_drawer_x = pad + avail_w;
    if (out_drawer_w != nullptr) *out_drawer_w = drawer_w;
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
    struct Spec { ToolbarBtn id; const wchar_t* label; float dip_w; };
    static const Spec kActions[] = {
        {ToolbarBtn::kLiveText, L"\u6587\u5B57", 44.0f},         // 文字
        {ToolbarBtn::kCopyAllText, L"\u5168\u6587", 44.0f},      // 全文
        {ToolbarBtn::kTableExcel, L"Excel", 48.0f},
        {ToolbarBtn::kTableMarkdown, L"MD", 36.0f},
        {ToolbarBtn::kTranslate, L"\u7FFB\u8BD1", 44.0f},        // 翻译
        {ToolbarBtn::kBilingualDrawer, L"\u5BF9\u7167", 44.0f},  // 对照
        {ToolbarBtn::kCopyImage, L"\u539F\u56FE", 44.0f}         // 原图
    };

    const float gap = ScaleDip(4.0f);
    const float pad_y = ScaleDip(4.0f);
    const float close_w = ScaleDip(26.0f);
    const float more_w = ScaleDip(28.0f);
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

    float total_actions_w = 0.0f;
    for (const auto& s : kActions) {
        total_actions_w += ScaleDip(s.dip_w) + gap;
    }
    const bool all_fit = (start_x + total_actions_w + close_w <= max_x + 0.5f);
    const float right_reserve = all_fit ? (close_w + gap) : (more_w + gap + close_w + gap);
    const float action_limit_x = max_x - right_reserve;

    float x = start_x;
    for (const auto& s : kActions) {
        const float bw = ScaleDip(s.dip_w);
        if (x + bw > action_limit_x + 0.5f) {
            break;
        }
        push_btn(s.id, s.label, x, bw);
        x += bw + gap;
    }

    const float close_x = std::max(x, max_x - close_w);
    if (!all_fit) {
        const float more_x = std::max(x, close_x - gap - more_w);
        if (more_x + more_w <= close_x - 1.0f) {
            push_btn(ToolbarBtn::kMore, L"\u22EF", more_x, more_w);  // ⋯
        }
    }
    push_btn(ToolbarBtn::kClose, L"\u2715", close_x, close_w);
}

void LiveStickyWindow::Render() noexcept {
    if (!EnsureRenderTarget()) {
        return;
    }

    D2D1_RECT_F img_rc{};
    float tb_y = 0.0f, tb_h = 0.0f, drawer_x = 0.0f, drawer_w = 0.0f;
    ComputeLayoutMetrics(&img_rc, &tb_y, &tb_h, &drawer_x, &drawer_w);
    RebuildToolbarButtons(tb_y, static_cast<float>(rt_w_), tb_h);

    rt_->BeginDraw();
    rt_->Clear(Rgba(15, 23, 42));

    // 1. Original high-DPI screenshot bitmap
    if (image_bitmap_) {
        rt_->DrawBitmap(image_bitmap_.Get(), img_rc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    // 2. Live Text OCR underlines & drag-selection highlight layer
    if (live_text_active_ && ocr_ready_ && (!show_translation_ || peek_original_) && img_w_ > 0 && img_h_ > 0) {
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

    // 3. In-place overlay translation layer (hold Space to peek original!)
    if (translation_ready_ && show_translation_ && !peek_original_) {
        RenderTranslationOverlay(rt_.Get(), img_rc);
    }

    // 4. Optional side bilingual drawer
    if (show_drawer_ && drawer_w > 10.0f) {
        RenderBilingualDrawer(
            rt_.Get(), drawer_x, static_cast<float>(kFramePadPx),
            drawer_w, std::max(1.0f, tb_y - static_cast<float>(kFramePadPx)));
    }

    // 5. Compact bottom toolbar & transient status pill
    RenderToolbar(rt_.Get(), tb_y, static_cast<float>(rt_w_), tb_h);
    if (status_visible_ && !status_text_.empty()) {
        RenderStatusPill(
            rt_.Get(),
            D2D1::RectF(
                static_cast<float>(kFramePadPx),
                static_cast<float>(kFramePadPx),
                drawer_x,
                tb_y));
    }

    // 6. Outer accent frame
    const D2D1_COLOR_F border_col = (translation_ready_ && show_translation_)
        ? Rgba(99, 102, 241)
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

void LiveStickyWindow::RenderTranslationOverlay(ID2D1HwndRenderTarget* rt, const D2D1_RECT_F& img_rc) noexcept {
    if (img_w_ <= 0 || img_h_ <= 0 || d2d_shared_ == nullptr) return;
    const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
    const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);

    rt->PushAxisAlignedClip(img_rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (const auto& para : paragraphs_) {
        if (para.translated_text.empty()) continue;
        const float pad = 2.0f;
        D2D1_RECT_F box = D2D1::RectF(
            std::max(img_rc.left, img_rc.left + static_cast<float>(para.bounds.x) * sx - pad),
            std::max(img_rc.top, img_rc.top + static_cast<float>(para.bounds.y) * sy - pad),
            std::min(img_rc.right, img_rc.left + static_cast<float>(para.bounds.Right()) * sx + pad),
            std::min(img_rc.bottom, img_rc.top + static_cast<float>(para.bounds.Bottom()) * sy + pad));
        const float bw = box.right - box.left;
        const float bh = box.bottom - box.top;
        if (bw < 6.0f || bh < 6.0f) continue;

        ComPtr<ID2D1SolidColorBrush> bg_br, fg_br;
        rt->CreateSolidColorBrush(Rgba(para.bg_color.r, para.bg_color.g, para.bg_color.b, 0.96f), bg_br.ReleaseAndGetAddressOf());
        rt->CreateSolidColorBrush(Rgba(para.fg_color.r, para.fg_color.g, para.fg_color.b, 1.0f), fg_br.ReleaseAndGetAddressOf());
        if (bg_br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 3.0f, 3.0f), bg_br.Get());
        }
        if (fg_br) {
            const std::wstring wtxt = Utf8ToWideLossy(para.translated_text);
            auto layout = CreateFittedLayout(
                d2d_shared_->DWriteFactory(), wtxt,
                std::max(4.0f, bw - 4.0f), std::max(4.0f, bh - 2.0f),
                ScaleDip(9.0f), std::min(ScaleDip(32.0f), bh * 0.85f));
            if (layout) {
                rt->DrawTextLayout(D2D1::Point2F(box.left + 2.0f, box.top + 1.0f), layout.Get(), fg_br.Get());
            }
        }
    }
    rt->PopAxisAlignedClip();
}

void LiveStickyWindow::RenderBilingualDrawer(
    ID2D1HwndRenderTarget* rt, float left_px, float top_px, float width_px, float height_px) noexcept {
    D2D1_RECT_F panel = D2D1::RectF(left_px, top_px, left_px + width_px, top_px + height_px);
    ComPtr<ID2D1SolidColorBrush> bg, sep, src_br, tr_br;
    rt->CreateSolidColorBrush(Rgba(18, 24, 38), bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(51, 65, 85), sep.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(148, 163, 184), src_br.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(241, 245, 249), tr_br.ReleaseAndGetAddressOf());
    if (bg) rt->FillRectangle(panel, bg.Get());
    if (sep) rt->DrawLine(D2D1::Point2F(left_px, top_px), D2D1::Point2F(left_px, top_px + height_px), sep.Get(), 1.0f);

    if (d2d_shared_ == nullptr) return;
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(d2d_shared_->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            ScaleDip(12.0f), L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
        return;
    }
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

    rt->PushAxisAlignedClip(panel, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float pad = ScaleDip(10.0f);
    const float inner_w = std::max(20.0f, width_px - pad * 2.0f);
    float y = top_px + pad;

    if (paragraphs_.empty()) {
        const std::wstring tip = L"\u70B9\u51FB\u4E0B\u65B9\u300C\u7FFB\u8BD1\u300D\u6216\u6309 T \u952E\u751F\u6210\u53CC\u8BED\u5BF9\u7167";
        D2D1_RECT_F tr = D2D1::RectF(left_px + pad, y, left_px + width_px - pad, y + ScaleDip(60.0f));
        if (src_br) rt->DrawText(tip.c_str(), static_cast<UINT32>(tip.size()), fmt.Get(), tr, src_br.Get());
    } else {
        for (const auto& p : paragraphs_) {
            if (y > top_px + height_px - pad) break;
            const std::wstring ws = Utf8ToWideLossy(p.source_text);
            ComPtr<IDWriteTextLayout> ls;
            if (SUCCEEDED(d2d_shared_->DWriteFactory()->CreateTextLayout(
                    ws.c_str(), static_cast<UINT32>(ws.size()), fmt.Get(), inner_w, 200.0f, ls.ReleaseAndGetAddressOf()))) {
                DWRITE_TEXT_METRICS m{};
                ls->GetMetrics(&m);
                if (src_br) rt->DrawTextLayout(D2D1::Point2F(left_px + pad, y), ls.Get(), src_br.Get());
                y += m.height + ScaleDip(3.0f);
            }
            if (!p.translated_text.empty()) {
                const std::wstring wt = Utf8ToWideLossy(p.translated_text);
                ComPtr<IDWriteTextLayout> lt;
                if (SUCCEEDED(d2d_shared_->DWriteFactory()->CreateTextLayout(
                        wt.c_str(), static_cast<UINT32>(wt.size()), fmt.Get(), inner_w, 200.0f, lt.ReleaseAndGetAddressOf()))) {
                    DWRITE_TEXT_METRICS m{};
                    lt->GetMetrics(&m);
                    if (tr_br) rt->DrawTextLayout(D2D1::Point2F(left_px + pad, y), lt.Get(), tr_br.Get());
                    y += m.height + ScaleDip(10.0f);
                }
            } else {
                y += ScaleDip(8.0f);
            }
        }
    }
    rt->PopAxisAlignedClip();
}

void LiveStickyWindow::RenderToolbar(ID2D1HwndRenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, btn_bg, btn_hover, btn_active, txt_br;
    rt->CreateSolidColorBrush(Rgba(18, 22, 29), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(30, 41, 59), btn_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(51, 65, 85), btn_hover.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(20, 184, 166), btn_active.ReleaseAndGetAddressOf());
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
        const bool is_active =
            (hit.id == ToolbarBtn::kLiveText && live_text_active_) ||
            (hit.id == ToolbarBtn::kTranslate && show_translation_ && translation_ready_) ||
            (hit.id == ToolbarBtn::kBilingualDrawer && show_drawer_);
        ID2D1SolidColorBrush* fill = is_active ? btn_active.Get()
                                               : ((hover_btn_ == hit.id) ? btn_hover.Get() : btn_bg.Get());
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

void LiveStickyWindow::RenderStatusPill(ID2D1HwndRenderTarget* rt, const D2D1_RECT_F& img_rc) noexcept {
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

    const float pill_w = std::min(img_rc.right - img_rc.left - 12.0f, ScaleDip(static_cast<float>(status_text_.size()) * 9.5f + 28.0f));
    const float pill_h = ScaleDip(28.0f);
    const float cx = (img_rc.left + img_rc.right) * 0.5f;
    D2D1_RECT_F pr = D2D1::RectF(cx - pill_w * 0.5f, img_rc.top + 8.0f, cx + pill_w * 0.5f, img_rc.top + 8.0f + pill_h);

    ComPtr<ID2D1SolidColorBrush> bg, fg;
    rt->CreateSolidColorBrush(Rgba(15, 23, 42, 0.88f), bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(94, 234, 212), fg.ReleaseAndGetAddressOf());
    if (bg) rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 6.0f, 6.0f), bg.Get());
    if (fg) rt->DrawText(status_text_.c_str(), static_cast<UINT32>(status_text_.size()), fmt.Get(), pr, fg.Get());
}

}  // namespace livepin
