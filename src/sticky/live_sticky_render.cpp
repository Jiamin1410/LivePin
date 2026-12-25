#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "livepin/core/i18n.h"
#include "livepin/core/pip_math.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

D2D1_COLOR_F Rgba(float r, float g, float b, float a = 1.0f) noexcept {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

constexpr int kToolbarIconCount = 11;
constexpr int kStyleItemCount = 9;  // 6 colors + 3 sizes

}  // namespace

float LiveStickyWindow::ScaleDip(float dip) const noexcept {
    return dip * static_cast<float>(DpiScaleFactor(dpi_));
}

int32_t LiveStickyWindow::ComputeToolbarHeightPx(int32_t win_w_px) const noexcept {
    if (!toolbar_visible_) return 0;
    const float btn_w = ScaleDip(26.0f);
    const float gap = ScaleDip(3.0f);
    const float pad_x = static_cast<float>(kFramePadPx * 2) + ScaleDip(8.0f);
    const float inner_w = std::max(btn_w, static_cast<float>(win_w_px) - pad_x);
    const int cols = std::max(1, static_cast<int>(std::floor((inner_w + gap) / (btn_w + gap))));
    const int rows = (kToolbarIconCount + cols - 1) / cols;
    return static_cast<int32_t>(std::lround(static_cast<float>(rows) * ScaleDip(static_cast<float>(kToolbarRowHeightDip)) + ScaleDip(6.0f)));
}

int32_t LiveStickyWindow::ComputeStyleBarHeightPx(int32_t win_w_px) const noexcept {
    if (!toolbar_visible_ || active_tool_ == AnnotationTool::kNone) return 0;
    const float item_w = ScaleDip(20.0f);
    const float gap = ScaleDip(4.0f);
    const float pad_x = static_cast<float>(kFramePadPx * 2) + ScaleDip(8.0f);
    const float inner_w = std::max(item_w, static_cast<float>(win_w_px) - pad_x);
    const int cols = std::max(1, static_cast<int>(std::floor((inner_w + gap) / (item_w + gap))));
    const int rows = (kStyleItemCount + cols - 1) / cols;
    return static_cast<int32_t>(std::lround(static_cast<float>(rows) * ScaleDip(static_cast<float>(kStyleBarRowHeightDip)) + ScaleDip(4.0f)));
}

void LiveStickyWindow::ComputeLayoutMetrics(
    D2D1_RECT_F* out_img_rc,
    float* out_style_y,
    float* out_style_h,
    float* out_tb_y,
    float* out_tb_h) const noexcept {
    int32_t cw_i = rt_w_;
    int32_t ch_i = rt_h_;
    if ((cw_i <= 0 || ch_i <= 0) && hwnd_.IsValid()) {
        RECT rc{};
        if (::GetWindowRect(hwnd_.Get(), &rc)) {
            cw_i = rc.right - rc.left;
            ch_i = rc.bottom - rc.top;
        }
    }
    cw_i = std::max<int32_t>(1, cw_i);
    ch_i = std::max<int32_t>(1, ch_i);
    const float cw = static_cast<float>(cw_i);
    const float ch = static_cast<float>(ch_i);
    const float pad = static_cast<float>(kFramePadPx);
    const float tb_h = static_cast<float>(ComputeToolbarHeightPx(cw_i));
    const float style_h = static_cast<float>(ComputeStyleBarHeightPx(cw_i));
    const float chrome_h = tb_h + style_h;

    const float avail_w = std::max(1.0f, cw - pad * 2.0f);
    const float avail_h = std::max(1.0f, ch - pad * 2.0f - chrome_h);
    float draw_w = avail_w;
    float draw_h = avail_h;
    if (img_w_ > 0 && img_h_ > 0) {
        const float fit = std::min(
            avail_w / static_cast<float>(img_w_),
            avail_h / static_cast<float>(img_h_));
        draw_w = std::max(1.0f, std::round(static_cast<float>(img_w_) * fit));
        draw_h = std::max(1.0f, std::round(static_cast<float>(img_h_) * fit));
    }
    const float img_area_top = (toolbar_visible_ && toolbar_above_) ? (pad + chrome_h) : pad;
    const float img_x = pad + std::floor((avail_w - draw_w) * 0.5f);
    const float img_y = img_area_top + std::floor((avail_h - draw_h) * 0.5f);
    if (out_img_rc != nullptr) {
        *out_img_rc = D2D1::RectF(img_x, img_y, img_x + draw_w, img_y + draw_h);
    }

    float style_y = 0.0f;
    float tb_y = 0.0f;
    if (toolbar_visible_) {
        if (toolbar_above_) {
            tb_y = pad;
            style_y = pad + tb_h;
        } else {
            style_y = pad + avail_h;
            tb_y = pad + avail_h + style_h;
        }
    }
    if (out_style_y != nullptr) *out_style_y = style_y;
    if (out_style_h != nullptr) *out_style_h = style_h;
    if (out_tb_y != nullptr) *out_tb_y = tb_y;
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

bool LiveStickyWindow::EnsureBackbuffer(int32_t width_px, int32_t height_px) noexcept {
    if (!hwnd_.IsValid() || d2d_shared_ == nullptr || d2d_shared_->D2dFactory() == nullptr ||
        width_px <= 0 || height_px <= 0) {
        return false;
    }

    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(d2d_shared_->D2dFactory()->CreateDCRenderTarget(&rt_props, rt_.ReleaseAndGetAddressOf()))) {
            return false;
        }
    }

    if (!back_dc_.IsValid()) {
        back_dc_.Reset(::CreateCompatibleDC(nullptr));
        if (!back_dc_.IsValid()) return false;
    }

    if (!back_bmp_.IsValid() || rt_w_ != width_px || rt_h_ != height_px) {
        if (back_old_bmp_ != nullptr) {
            ::SelectObject(back_dc_.Get(), back_old_bmp_);
            back_old_bmp_ = nullptr;
        }
        back_bmp_.Reset();

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width_px;
        bmi.bmiHeader.biHeight = -height_px;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        back_bmp_.Reset(::CreateDIBSection(back_dc_.Get(), &bmi, DIB_RGB_COLORS, &bits, nullptr, 0));
        if (!back_bmp_.IsValid()) {
            rt_w_ = 0;
            rt_h_ = 0;
            return false;
        }
        back_old_bmp_ = ::SelectObject(back_dc_.Get(), back_bmp_.Get());
        rt_w_ = width_px;
        rt_h_ = height_px;
    }

    const RECT bind_rc{0, 0, width_px, height_px};
    if (FAILED(rt_->BindDC(back_dc_.Get(), &bind_rc))) {
        DiscardRenderTarget();
        return false;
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
    if (back_dc_.IsValid() && back_old_bmp_ != nullptr) {
        ::SelectObject(back_dc_.Get(), back_old_bmp_);
        back_old_bmp_ = nullptr;
    }
    back_bmp_.Reset();
    back_dc_.Reset();
    rt_w_ = 0;
    rt_h_ = 0;
}

void LiveStickyWindow::RebuildToolbarButtons(
    float style_y,
    float style_h,
    float tb_y,
    float width_px,
    float /*tb_h*/) noexcept {
    toolbar_hits_.clear();
    if (!toolbar_visible_) {
        return;
    }
    const float start_x = static_cast<float>(kFramePadPx) + ScaleDip(4.0f);
    const float max_x = width_px - static_cast<float>(kFramePadPx) - ScaleDip(4.0f);

    auto push_hit = [&](ToolbarBtn id, const wchar_t* tip, float bx, float by, float bw, float bh) {
        ToolbarHit hit{};
        hit.id = id;
        hit.tooltip = tip;
        hit.rect = RECT{
            static_cast<LONG>(std::lround(bx)),
            static_cast<LONG>(std::lround(by)),
            static_cast<LONG>(std::lround(bx + bw)),
            static_cast<LONG>(std::lround(by + bh))};
        toolbar_hits_.push_back(hit);
    };

    // 1. Auto-wrapping style sub-bar (6 color dots + 3 stroke-size dots)
    if (style_h > 4.0f) {
        const float item_w = ScaleDip(20.0f);
        const float item_h = ScaleDip(20.0f);
        const float gap = ScaleDip(4.0f);
        const float row_h = ScaleDip(static_cast<float>(kStyleBarRowHeightDip));
        float x = start_x;
        float y = style_y + ScaleDip(2.0f) + (row_h - item_h) * 0.5f;

        const wchar_t* kColorTips[6] = {
            Tr(L"\u7EA2\u8272", L"Red"),
            Tr(L"\u9EC4\u8272", L"Yellow"),
            Tr(L"\u7EFF\u8272", L"Green"),
            Tr(L"\u84DD\u8272", L"Blue"),
            Tr(L"\u767D\u8272", L"White"),
            Tr(L"\u9ED1\u8272", L"Black")};
        const wchar_t* kSizeTips[3] = {
            Tr(L"\u7EC6\u7B14\u89E6", L"Thin"),
            Tr(L"\u4E2D\u7B14\u89E6", L"Medium"),
            Tr(L"\u7C97\u7B14\u89E6", L"Thick")};

        for (int i = 0; i < 6; ++i) {
            if (x + item_w > max_x + 0.5f && x > start_x) {
                x = start_x;
                y += row_h;
            }
            push_hit(static_cast<ToolbarBtn>(static_cast<uint8_t>(ToolbarBtn::kColor0) + i), kColorTips[i], x, y, item_w, item_h);
            x += item_w + gap;
        }
        for (int i = 0; i < 3; ++i) {
            if (x + item_w > max_x + 0.5f && x > start_x) {
                x = start_x;
                y += row_h;
            }
            push_hit(static_cast<ToolbarBtn>(static_cast<uint8_t>(ToolbarBtn::kSize0) + i), kSizeTips[i], x, y, item_w, item_h);
            x += item_w + gap;
        }
    }

    // 2. Always-expanded auto-wrapping icon toolbar (ZERO "..." overflow menu!)
    const bool has_sel = live_text_active_ && ocr_ready_ && !selection_.IsEmpty();
    struct IconSpec { ToolbarBtn id; const wchar_t* tip; };
    const IconSpec specs[kToolbarIconCount] = {
        {ToolbarBtn::kExtractText, live_text_active_ ? Tr(L"\u9000\u51FA\u9009\u5B57", L"Exit OCR") : Tr(L"\u63D0\u53D6\u6587\u5B57 (OCR)", L"Extract Text (OCR)")},
        {ToolbarBtn::kAnnotRect, Tr(L"\u753B\u6846", L"Rectangle")},
        {ToolbarBtn::kAnnotArrow, Tr(L"\u7BAD\u5934", L"Arrow")},
        {ToolbarBtn::kAnnotBrush, Tr(L"\u753B\u7B14", L"Brush")},
        {ToolbarBtn::kAnnotText, Tr(L"\u6253\u5B57", L"Text")},
        {ToolbarBtn::kAnnotMosaic, Tr(L"\u9A6C\u8D5B\u514B\u6253\u7801", L"Mosaic")},
        {ToolbarBtn::kAnnotRedact, Tr(L"\u7EAF\u8272\u906E\u6321\uFF08\u9690\u79C1\uFF09", L"Redact")},
        {ToolbarBtn::kAnnotUndo, Tr(L"\u64A4\u9500 (Ctrl+Z)", L"Undo (Ctrl+Z)")},
        {ToolbarBtn::kCopyAction, has_sel ? Tr(L"\u590D\u5236\u9009\u4E2D\u6587\u5B57 (Ctrl+C)", L"Copy Text (Ctrl+C)") : Tr(L"\u590D\u5236\u622A\u56FE (Ctrl+C)", L"Copy Image (Ctrl+C)")},
        {ToolbarBtn::kSaveAction, Tr(L"\u4FDD\u5B58 PNG (Ctrl+S)", L"Save PNG (Ctrl+S)")},
        {ToolbarBtn::kClose, Tr(L"\u5173\u95ED (Esc)", L"Close (Esc)")}
    };

    const float btn_w = ScaleDip(26.0f);
    const float btn_h = ScaleDip(24.0f);
    const float gap = ScaleDip(3.0f);
    const float row_h = ScaleDip(static_cast<float>(kToolbarRowHeightDip));
    float x = start_x;
    float y = tb_y + ScaleDip(3.0f) + (row_h - btn_h) * 0.5f;

    for (const auto& s : specs) {
        if (x + btn_w > max_x + 0.5f && x > start_x) {
            x = start_x;
            y += row_h;
        }
        push_hit(s.id, s.tip, x, y, btn_w, btn_h);
        x += btn_w + gap;
    }
}

void LiveStickyWindow::DrawToolbarIcon(
    ID2D1RenderTarget* rt,
    ToolbarBtn id,
    const D2D1_RECT_F& r,
    ID2D1SolidColorBrush* fg) const noexcept {
    if (rt == nullptr || fg == nullptr) return;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float u = std::min(r.right - r.left, r.bottom - r.top) * 0.30f;
    const float sw = std::max(1.3f, ScaleDip(1.5f));

    switch (id) {
        case ToolbarBtn::kExtractText: {
            // Scan frame corners + text lines (unmistakable OCR / Extract Text icon)
            const float c = u * 0.45f;
            rt->DrawLine(D2D1::Point2F(cx - u, cy - u + c), D2D1::Point2F(cx - u, cy - u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy - u), D2D1::Point2F(cx - u + c, cy - u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u - c, cy - u), D2D1::Point2F(cx + u, cy - u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u, cy - u), D2D1::Point2F(cx + u, cy - u + c), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy + u - c), D2D1::Point2F(cx - u, cy + u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy + u), D2D1::Point2F(cx - u + c, cy + u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u - c, cy + u), D2D1::Point2F(cx + u, cy + u), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u, cy + u), D2D1::Point2F(cx + u, cy + u - c), fg, sw);
            // Inner text lines
            rt->DrawLine(D2D1::Point2F(cx - u * 0.55f, cy - u * 0.30f), D2D1::Point2F(cx + u * 0.55f, cy - u * 0.30f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.55f, cy + u * 0.05f), D2D1::Point2F(cx + u * 0.55f, cy + u * 0.05f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.55f, cy + u * 0.40f), D2D1::Point2F(cx + u * 0.25f, cy + u * 0.40f), fg, sw);
            break;
        }
        case ToolbarBtn::kAnnotRect: {
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - u, cy - u * 0.78f, cx + u, cy + u * 0.78f), 1.5f, 1.5f), fg, sw);
            break;
        }
        case ToolbarBtn::kAnnotArrow: {
            const D2D1_POINT_2F p0 = D2D1::Point2F(cx - u * 0.85f, cy + u * 0.85f);
            const D2D1_POINT_2F p1 = D2D1::Point2F(cx + u * 0.85f, cy - u * 0.85f);
            rt->DrawLine(p0, p1, fg, sw);
            rt->DrawLine(p1, D2D1::Point2F(p1.x - u * 0.75f, p1.y), fg, sw);
            rt->DrawLine(p1, D2D1::Point2F(p1.x, p1.y + u * 0.75f), fg, sw);
            break;
        }
        case ToolbarBtn::kAnnotBrush: {
            // Diagonal pencil body + tip
            rt->DrawLine(D2D1::Point2F(cx - u * 0.55f, cy + u * 0.75f), D2D1::Point2F(cx + u * 0.70f, cy - u * 0.50f), fg, sw * 1.3f);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.85f, cy + u * 0.85f), D2D1::Point2F(cx - u * 0.50f, cy + u * 0.70f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.35f, cy - u * 0.80f), D2D1::Point2F(cx + u * 0.80f, cy - u * 0.35f), fg, sw);
            break;
        }
        case ToolbarBtn::kAnnotText: {
            // Crisp capital T with serifs
            rt->DrawLine(D2D1::Point2F(cx - u * 0.85f, cy - u * 0.80f), D2D1::Point2F(cx + u * 0.85f, cy - u * 0.80f), fg, sw * 1.15f);
            rt->DrawLine(D2D1::Point2F(cx, cy - u * 0.80f), D2D1::Point2F(cx, cy + u * 0.85f), fg, sw * 1.15f);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.35f, cy + u * 0.85f), D2D1::Point2F(cx + u * 0.35f, cy + u * 0.85f), fg, sw);
            break;
        }
        case ToolbarBtn::kAnnotMosaic: {
            // Crisp 3x3 checkerboard grid (universal Mosaic / Pixelate icon)
            const float cell = (u * 1.80f) / 3.0f;
            const float x0 = cx - cell * 1.5f;
            const float y0 = cy - cell * 1.5f;
            for (int gy = 0; gy < 3; ++gy) {
                for (int gx = 0; gx < 3; ++gx) {
                    if (((gx + gy) & 1) == 0) {
                        rt->FillRectangle(
                            D2D1::RectF(x0 + gx * cell, y0 + gy * cell, x0 + (gx + 1) * cell, y0 + (gy + 1) * cell),
                            fg);
                    }
                }
            }
            rt->DrawRectangle(D2D1::RectF(x0, y0, x0 + cell * 3.0f, y0 + cell * 3.0f), fg, sw * 0.7f);
            break;
        }
        case ToolbarBtn::kAnnotRedact: {
            // Solid opaque rounded block (irreversible redaction bar)
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - u * 0.92f, cy - u * 0.68f, cx + u * 0.92f, cy + u * 0.68f), 2.0f, 2.0f),
                fg);
            break;
        }
        case ToolbarBtn::kAnnotUndo: {
            // Curved left-turn undo arrow
            const D2D1_POINT_2F tip = D2D1::Point2F(cx - u * 0.85f, cy - u * 0.20f);
            rt->DrawLine(tip, D2D1::Point2F(tip.x + u * 0.50f, tip.y - u * 0.45f), fg, sw);
            rt->DrawLine(tip, D2D1::Point2F(tip.x + u * 0.50f, tip.y + u * 0.45f), fg, sw);
            rt->DrawLine(tip, D2D1::Point2F(cx + u * 0.45f, cy - u * 0.20f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.45f, cy - u * 0.20f), D2D1::Point2F(cx + u * 0.80f, cy + u * 0.15f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.80f, cy + u * 0.15f), D2D1::Point2F(cx + u * 0.80f, cy + u * 0.65f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.80f, cy + u * 0.65f), D2D1::Point2F(cx + u * 0.20f, cy + u * 0.65f), fg, sw);
            break;
        }
        case ToolbarBtn::kCopyAction: {
            // Two overlapping sheets (universal Copy icon)
            rt->DrawRectangle(D2D1::RectF(cx - u * 0.75f, cy - u * 0.85f, cx + u * 0.35f, cy + u * 0.35f), fg, sw * 0.9f);
            rt->DrawRectangle(D2D1::RectF(cx - u * 0.25f, cy - u * 0.35f, cx + u * 0.85f, cy + u * 0.85f), fg, sw);
            break;
        }
        case ToolbarBtn::kSaveAction: {
            // Downward arrow into tray (Save PNG icon)
            rt->DrawLine(D2D1::Point2F(cx, cy - u * 0.85f), D2D1::Point2F(cx, cy + u * 0.28f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.48f, cy - u * 0.14f), D2D1::Point2F(cx, cy + u * 0.34f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.48f, cy - u * 0.14f), D2D1::Point2F(cx, cy + u * 0.34f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.82f, cy + u * 0.45f), D2D1::Point2F(cx - u * 0.82f, cy + u * 0.82f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.82f, cy + u * 0.82f), D2D1::Point2F(cx + u * 0.82f, cy + u * 0.82f), fg, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.82f, cy + u * 0.45f), D2D1::Point2F(cx + u * 0.82f, cy + u * 0.82f), fg, sw);
            break;
        }
        case ToolbarBtn::kClose: {
            const float d = u * 0.72f;
            rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), fg, sw * 1.1f);
            rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx - d, cy + d), fg, sw * 1.1f);
            break;
        }
        default:
            break;
    }
}

void LiveStickyWindow::Render(const PhysicalRect* new_bounds) noexcept {
    if (!hwnd_.IsValid()) return;
    int32_t target_w = rt_w_;
    int32_t target_h = rt_h_;
    if (new_bounds != nullptr) {
        target_w = std::max<int32_t>(1, new_bounds->width);
        target_h = std::max<int32_t>(1, new_bounds->height);
    } else if (target_w <= 0 || target_h <= 0) {
        RECT rc{};
        ::GetWindowRect(hwnd_.Get(), &rc);
        target_w = std::max<int32_t>(1, rc.right - rc.left);
        target_h = std::max<int32_t>(1, rc.bottom - rc.top);
    }

    if (!EnsureBackbuffer(target_w, target_h)) {
        return;
    }

    D2D1_RECT_F img_rc{};
    float style_y = 0.0f, style_h = 0.0f, tb_y = 0.0f, tb_h = 0.0f;
    ComputeLayoutMetrics(&img_rc, &style_y, &style_h, &tb_y, &tb_h);
    RebuildToolbarButtons(style_y, style_h, tb_y, static_cast<float>(rt_w_), tb_h);

    rt_->BeginDraw();
    rt_->Clear(Rgba(15, 23, 42));

    if (image_bitmap_) {
        rt_->DrawBitmap(image_bitmap_.Get(), img_rc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    RenderAnnotationsLayer(rt_.Get(), img_rc);

    if (live_text_active_ && ocr_ready_ && img_w_ > 0 && img_h_ > 0) {
        const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
        const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);

        ComPtr<ID2D1SolidColorBrush> hint_brush;
        rt_->CreateSolidColorBrush(Rgba(59, 130, 246, 0.38f), hint_brush.ReleaseAndGetAddressOf());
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

    if (toolbar_visible_) {
        if (style_h > 4.0f) {
            RenderStyleBar(rt_.Get(), style_y, static_cast<float>(rt_w_), style_h);
        }
        if (tb_h > 4.0f) {
            RenderToolbar(rt_.Get(), tb_y, static_cast<float>(rt_w_), tb_h);
        }
        ComPtr<ID2D1SolidColorBrush> sep_brush;
        rt_->CreateSolidColorBrush(Rgba(51, 65, 85), sep_brush.ReleaseAndGetAddressOf());
        if (sep_brush) {
            const float sep_y = toolbar_above_
                ? (static_cast<float>(kFramePadPx) + tb_h + style_h)
                : style_y;
            rt_->DrawLine(
                D2D1::Point2F(static_cast<float>(kFramePadPx), sep_y),
                D2D1::Point2F(static_cast<float>(rt_w_ - kFramePadPx), sep_y),
                sep_brush.Get(), 1.0f);
        }
    }

    const float img_area_top = (toolbar_visible_ && toolbar_above_)
        ? (static_cast<float>(kFramePadPx) + tb_h + style_h)
        : static_cast<float>(kFramePadPx);
    const float img_area_bottom = (toolbar_visible_ && !toolbar_above_)
        ? style_y
        : static_cast<float>(rt_h_ - kFramePadPx);
    const D2D1_RECT_F area_rc = D2D1::RectF(
        static_cast<float>(kFramePadPx), img_area_top,
        static_cast<float>(rt_w_ - kFramePadPx), img_area_bottom);
    if (status_visible_ && !status_text_.empty()) {
        RenderStatusPill(rt_.Get(), area_rc);
    }
    if (toolbar_visible_ && hover_btn_ != ToolbarBtn::kNone) {
        RenderHoverTooltip(rt_.Get(), area_rc);
    }

    const D2D1_COLOR_F border_col = (active_tool_ != AnnotationTool::kNone || live_text_active_)
        ? Rgba(59, 130, 246)
        : Rgba(51, 65, 85);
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
        return;
    }

    // Atomic DWM commit: position + size + premultiplied pixels + opacity in one kernel call!
    POINT pt_dst{};
    POINT* pt_dst_ptr = nullptr;
    if (new_bounds != nullptr) {
        pt_dst = POINT{new_bounds->x, new_bounds->y};
        pt_dst_ptr = &pt_dst;
    }
    SIZE sz{rt_w_, rt_h_};
    POINT pt_src{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = OpacityPercentToAlphaByte(opacity_percent_);
    bf.AlphaFormat = AC_SRC_ALPHA;
    ::UpdateLayeredWindow(hwnd_.Get(), nullptr, pt_dst_ptr, &sz, back_dc_.Get(), &pt_src, 0, &bf, ULW_ALPHA);
}

void LiveStickyWindow::RenderStyleBar(ID2D1RenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, ring_br, dot_br, act_bg;
    rt->CreateSolidColorBrush(Rgba(24, 30, 40), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(248, 250, 252), ring_br.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(203, 213, 225), dot_br.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(59, 130, 246), act_bg.ReleaseAndGetAddressOf());
    if (bar_bg) {
        rt->FillRectangle(D2D1::RectF(0.0f, top_px, width_px, top_px + height_px), bar_bg.Get());
    }

    for (const auto& hit : toolbar_hits_) {
        const uint8_t code = static_cast<uint8_t>(hit.id);
        const float cx = (hit.rect.left + hit.rect.right) * 0.5f;
        const float cy = (hit.rect.top + hit.rect.bottom) * 0.5f;
        if (code >= static_cast<uint8_t>(ToolbarBtn::kColor0) && code <= static_cast<uint8_t>(ToolbarBtn::kColor5)) {
            const int ci = code - static_cast<uint8_t>(ToolbarBtn::kColor0);
            const auto c = kAnnotationPalette[static_cast<size_t>(ci)];
            ComPtr<ID2D1SolidColorBrush> sw;
            rt->CreateSolidColorBrush(Rgba(c.r, c.g, c.b), sw.ReleaseAndGetAddressOf());
            const float rad = ScaleDip(6.0f);
            if (sw) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), sw.Get());
            if (ci == color_index_ && ring_br) {
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad + 1.8f, rad + 1.8f), ring_br.Get(), 1.6f);
            }
        } else if (code >= static_cast<uint8_t>(ToolbarBtn::kSize0) && code <= static_cast<uint8_t>(ToolbarBtn::kSize2)) {
            const int si = code - static_cast<uint8_t>(ToolbarBtn::kSize0);
            D2D1_RECT_F r = D2D1::RectF(
                static_cast<float>(hit.rect.left), static_cast<float>(hit.rect.top),
                static_cast<float>(hit.rect.right), static_cast<float>(hit.rect.bottom));
            if (si == size_preset_ && act_bg) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 3.0f, 3.0f), act_bg.Get());
            }
            const float r_dot = ScaleDip((si == 0) ? 2.2f : ((si == 1) ? 3.8f : 5.6f));
            ID2D1SolidColorBrush* dbr = (si == size_preset_) ? ring_br.Get() : dot_br.Get();
            if (dbr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r_dot, r_dot), dbr);
        }
    }
}

void LiveStickyWindow::RenderToolbar(ID2D1RenderTarget* rt, float top_px, float width_px, float height_px) noexcept {
    ComPtr<ID2D1SolidColorBrush> bar_bg, btn_bg, btn_hover, btn_active, btn_copy, fg_on, fg_dim;
    rt->CreateSolidColorBrush(Rgba(15, 23, 42), bar_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(30, 41, 59), btn_bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(51, 65, 85), btn_hover.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(37, 99, 235), btn_active.ReleaseAndGetAddressOf());  // Restrained Cobalt Blue
    rt->CreateSolidColorBrush(Rgba(29, 78, 216), btn_copy.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(241, 245, 249), fg_on.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(100, 116, 139), fg_dim.ReleaseAndGetAddressOf());
    if (bar_bg) {
        rt->FillRectangle(D2D1::RectF(0.0f, top_px, width_px, top_px + height_px), bar_bg.Get());
    }

    const bool has_sel = live_text_active_ && ocr_ready_ && !selection_.IsEmpty();
    for (const auto& hit : toolbar_hits_) {
        const uint8_t code = static_cast<uint8_t>(hit.id);
        if (code >= static_cast<uint8_t>(ToolbarBtn::kColor0)) continue;

        const bool undo_disabled = (hit.id == ToolbarBtn::kAnnotUndo && !annotations_.CanUndo());
        ID2D1SolidColorBrush* fill = btn_bg.Get();
        if (hit.id == ToolbarBtn::kExtractText && live_text_active_) {
            fill = btn_active.Get();
        } else if ((hit.id == ToolbarBtn::kAnnotRect && active_tool_ == AnnotationTool::kRect) ||
                   (hit.id == ToolbarBtn::kAnnotArrow && active_tool_ == AnnotationTool::kArrow) ||
                   (hit.id == ToolbarBtn::kAnnotBrush && active_tool_ == AnnotationTool::kBrush) ||
                   (hit.id == ToolbarBtn::kAnnotText && active_tool_ == AnnotationTool::kText) ||
                   (hit.id == ToolbarBtn::kAnnotMosaic && active_tool_ == AnnotationTool::kMosaic) ||
                   (hit.id == ToolbarBtn::kAnnotRedact && active_tool_ == AnnotationTool::kRedact)) {
            fill = btn_active.Get();
        } else if (hit.id == ToolbarBtn::kCopyAction && (has_sel || !annotations_.Empty())) {
            fill = (hover_btn_ == hit.id) ? btn_active.Get() : btn_copy.Get();
        } else if (hover_btn_ == hit.id && !undo_disabled) {
            fill = btn_hover.Get();
        }
        D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(hit.rect.left), static_cast<float>(hit.rect.top),
            static_cast<float>(hit.rect.right), static_cast<float>(hit.rect.bottom));
        if (fill) rt->FillRoundedRectangle(D2D1::RoundedRect(r, 4.0f, 4.0f), fill);
        DrawToolbarIcon(rt, hit.id, r, undo_disabled ? fg_dim.Get() : fg_on.Get());
    }
}

void LiveStickyWindow::RenderHoverTooltip(ID2D1RenderTarget* rt, const D2D1_RECT_F& area_rect) const noexcept {
    if (d2d_shared_ == nullptr || d2d_shared_->DWriteFactory() == nullptr) return;
    const wchar_t* tip = nullptr;
    for (const auto& hit : toolbar_hits_) {
        if (hit.id == hover_btn_) {
            tip = hit.tooltip;
            break;
        }
    }
    if (tip == nullptr || tip[0] == L'\0') return;
    const size_t tlen = std::wcslen(tip);

    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(d2d_shared_->DWriteFactory()->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr,
            DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            ScaleDip(11.0f), L"zh-CN", fmt.ReleaseAndGetAddressOf()))) {
        return;
    }
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    const float pill_w = std::min(area_rect.right - area_rect.left - 8.0f,
                                  ScaleDip(static_cast<float>(tlen) * 9.5f + 18.0f));
    const float pill_h = ScaleDip(22.0f);
    const float cx = (area_rect.left + area_rect.right) * 0.5f;
    D2D1_RECT_F pr{};
    if (toolbar_above_) {
        const float top = area_rect.top + 4.0f;
        pr = D2D1::RectF(cx - pill_w * 0.5f, top,
                         cx + pill_w * 0.5f, std::min(area_rect.bottom - 2.0f, top + pill_h));
    } else {
        const float bot = area_rect.bottom - 4.0f;
        pr = D2D1::RectF(cx - pill_w * 0.5f, std::max(area_rect.top + 2.0f, bot - pill_h),
                         cx + pill_w * 0.5f, bot);
    }

    ComPtr<ID2D1SolidColorBrush> bg, fg;
    rt->CreateSolidColorBrush(Rgba(15, 23, 42, 0.90f), bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(241, 245, 249), fg.ReleaseAndGetAddressOf());
    if (bg) rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 4.0f, 4.0f), bg.Get());
    if (fg) rt->DrawText(tip, static_cast<UINT32>(tlen), fmt.Get(), pr, fg.Get());
}

void LiveStickyWindow::RenderStatusPill(ID2D1RenderTarget* rt, const D2D1_RECT_F& area_rect) noexcept {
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
    D2D1_RECT_F pr{};
    if (toolbar_above_) {
        const float bot = area_rect.bottom - 8.0f;
        pr = D2D1::RectF(cx - pill_w * 0.5f, std::max(area_rect.top + 4.0f, bot - pill_h),
                         cx + pill_w * 0.5f, bot);
    } else {
        const float top = area_rect.top + 8.0f;
        pr = D2D1::RectF(cx - pill_w * 0.5f, top,
                         cx + pill_w * 0.5f, std::min(area_rect.bottom - 4.0f, top + pill_h));
    }

    ComPtr<ID2D1SolidColorBrush> bg, fg;
    rt->CreateSolidColorBrush(Rgba(15, 23, 42, 0.90f), bg.ReleaseAndGetAddressOf());
    rt->CreateSolidColorBrush(Rgba(147, 197, 253), fg.ReleaseAndGetAddressOf());
    if (bg) rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 6.0f, 6.0f), bg.Get());
    if (fg) rt->DrawText(status_text_.c_str(), static_cast<UINT32>(status_text_.size()), fmt.Get(), pr, fg.Get());
}

}  // namespace livepin
