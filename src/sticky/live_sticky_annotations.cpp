#include "livepin/sticky/live_sticky_window.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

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
    for (const auto& item : annotations_.Items()) {
        RenderSingleAnnotation(rt, item, img_rc, sx, sy);
    }
    if (annotations_.HasDraft()) {
        RenderSingleAnnotation(rt, annotations_.Draft(), img_rc, sx, sy);
    }
    rt->PopAxisAlignedClip();
}

void LiveStickyWindow::SetActiveAnnotationTool(AnnotationTool tool) noexcept {
    CommitInlineTextInput();
    const bool was_annot = (active_tool_ != AnnotationTool::kNone);
    active_tool_ = (active_tool_ == tool) ? AnnotationTool::kNone : tool;
    if (active_tool_ != AnnotationTool::kNone) {
        live_text_active_ = false;
        selection_.Clear();
    }
    const bool now_annot = (active_tool_ != AnnotationTool::kNone);
    if (was_annot != now_annot) {
        ResizeWindowForLayout(
            static_cast<int32_t>(std::lround(static_cast<double>(img_w_) * scale_)),
            static_cast<int32_t>(std::lround(static_cast<double>(img_h_) * scale_)));
    } else {
        Render();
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

void LiveStickyWindow::BeginInlineTextInput(float img_x, float img_y) noexcept {
    CommitInlineTextInput();
    if (!hwnd_.IsValid() || img_w_ <= 0 || img_h_ <= 0) return;

    D2D1_RECT_F img_rc{};
    ComputeLayoutMetrics(&img_rc, nullptr, nullptr, nullptr, nullptr);
    const float sx = (img_rc.right - img_rc.left) / static_cast<float>(img_w_);
    const float sy = (img_rc.bottom - img_rc.top) / static_cast<float>(img_h_);
    const float fsize = std::max(12.0f, AnnotationFontSizeForPreset(size_preset_) * (sx + sy) * 0.5f);

    inline_text_pos_ = AnnotationPoint{img_x, img_y};
    const int ex = static_cast<int>(std::lround(img_rc.left + img_x * sx));
    const int ey = static_cast<int>(std::lround(img_rc.top + img_y * sy));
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
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"EDIT", L"",
        WS_POPUP | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        scr_pt.x, scr_pt.y, ew, eh,
        hwnd_.Get(), nullptr, hinstance_, nullptr);
    if (edit == nullptr) return;

    inline_edit_.Reset(edit);
    if (inline_edit_font_.IsValid()) {
        ::SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(inline_edit_font_.Get()), TRUE);
    }
    ::SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    orig_edit_proc_ = reinterpret_cast<WNDPROC>(
        ::SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&LiveStickyWindow::InlineEditProc)));
    ::SetFocus(edit);
}

void LiveStickyWindow::CommitInlineTextInput() noexcept {
    if (!inline_edit_.IsValid()) return;
    HWND edit = inline_edit_.Get();
    // Prevent re-entry via WM_KILLFOCUS during DestroyWindow
    ::SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
    if (orig_edit_proc_ != nullptr) {
        ::SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig_edit_proc_));
        orig_edit_proc_ = nullptr;
    }

    const int len = ::GetWindowTextLengthW(edit);
    if (len > 0) {
        std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
        const int got = ::GetWindowTextW(edit, buf.data(), len + 1);
        buf.resize(static_cast<size_t>(std::max(0, got)));
        const std::string utf8 = WideToUtf8Lossy(buf);
        if (!utf8.empty()) {
            AnnotationItem item{};
            item.tool = AnnotationTool::kText;
            item.color = kAnnotationPalette[static_cast<size_t>(std::clamp(color_index_, 0, 5))];
            item.stroke_width = AnnotationStrokeForPreset(size_preset_);
            item.font_size_px = AnnotationFontSizeForPreset(size_preset_);
            item.start = inline_text_pos_;
            item.text = utf8;
            annotations_.AddItem(std::move(item));
        }
    }
    inline_edit_.Reset();
    inline_edit_font_.Reset();
    Render();
}

void LiveStickyWindow::CancelInlineTextInput() noexcept {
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
}

void LiveStickyWindow::CopyAnnotatedImageToClipboard() noexcept {
    CommitInlineTextInput();
    if (img_w_ <= 0 || img_h_ <= 0 || image_bgra_.empty()) return;

    if (annotations_.Empty() || d2d_shared_ == nullptr || d2d_shared_->D2dFactory() == nullptr) {
        if (WriteStickyImageToClipboard(hwnd_.Get(), image_bgra_.data(), img_w_, img_h_, img_w_ * 4).ok()) {
            ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u622A\u56FE\u5230\u526A\u8D34\u677F");
        }
        return;
    }

    // Bake vector annotations onto a 1:1 top-down DIB via ID2D1DCRenderTarget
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
        return;
    }
    HGDIOBJ old_bmp = ::SelectObject(dc.Get(), dib.Get());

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
            (void)dc_rt->EndDraw();
        }
    }
    ::GdiFlush();
    if (WriteStickyImageToClipboard(hwnd_.Get(), static_cast<const uint8_t*>(bits), img_w_, img_h_, img_w_ * 4).ok()) {
        ShowBannerStatus(L"\u2713 \u5DF2\u590D\u5236\u5E26\u6807\u6CE8\u622A\u56FE\u5230\u526A\u8D34\u677F");
    }
    ::SelectObject(dc.Get(), old_bmp);
}

}  // namespace livepin
