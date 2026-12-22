#include "livepin/overlay/region_selector_overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"

namespace livepin {
namespace {

constexpr HRESULT kD2dErrRecreateTarget = static_cast<HRESULT>(0x8899000CL);

D2D1_COLOR_F MakeColor(float r, float g, float b, float a = 1.0f) noexcept {
    return D2D1_COLOR_F{r, g, b, a};
}

D2D1_COLOR_F MakeByteColor(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) noexcept {
    return D2D1_COLOR_F{
        static_cast<float>(r) / 255.0f,
        static_cast<float>(g) / 255.0f,
        static_cast<float>(b) / 255.0f,
        a};
}

const wchar_t* ToolbarButtonLabel(SelectorAction action) noexcept {
    switch (action) {
        case SelectorAction::kConfirmLivePip:
            return Tr(L"\u753B\u4E2D\u753B", L"PiP");
        case SelectorAction::kConfirmInstantGif:
            return Tr(L"\u5F55 GIF", L"GIF");
        case SelectorAction::kConfirmLiveSticky:
            return Tr(L"\u7F6E\u9876", L"Pin");
        case SelectorAction::kConfirmSaveImage:
            return Tr(L"\u4FDD\u5B58", L"Save");
        case SelectorAction::kConfirmCopyImage:
            return Tr(L"\u590D\u5236", L"Copy");
        case SelectorAction::kCancel:
            return Tr(L"\u53D6\u6D88", L"Cancel");
        default:
            return L"";
    }
}

void DrawSelectorActionIcon(
    ID2D1HwndRenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    SelectorAction action,
    float cx,
    float cy,
    float u,
    float sw) noexcept {
    switch (action) {
        case SelectorAction::kConfirmLivePip: {
            // Outer monitor frame + bottom-right filled miniature PiP pin box
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(cx - u, cy - u * 0.78f, cx + u, cy + u * 0.78f), 1.5f, 1.5f),
                brush, sw);
            rt->FillRectangle(
                D2D1::RectF(cx + u * 0.05f, cy + u * 0.02f, cx + u * 0.78f, cy + u * 0.56f),
                brush);
            break;
        }
        case SelectorAction::kConfirmInstantGif: {
            // Concentric record ring + inner dot
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), u * 0.85f, u * 0.85f), brush, sw);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), u * 0.40f, u * 0.40f), brush);
            break;
        }
        case SelectorAction::kConfirmLiveSticky: {
            // Viewfinder crop corners + crisp center dot (Screenshot icon)
            const float c = u * 0.48f;
            rt->DrawLine(D2D1::Point2F(cx - u, cy - u + c), D2D1::Point2F(cx - u, cy - u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy - u), D2D1::Point2F(cx - u + c, cy - u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u - c, cy - u), D2D1::Point2F(cx + u, cy - u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u, cy - u), D2D1::Point2F(cx + u, cy - u + c), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy + u - c), D2D1::Point2F(cx - u, cy + u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u, cy + u), D2D1::Point2F(cx - u + c, cy + u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u - c, cy + u), D2D1::Point2F(cx + u, cy + u), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u, cy + u), D2D1::Point2F(cx + u, cy + u - c), brush, sw);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), u * 0.34f, u * 0.34f), brush, sw);
            break;
        }
        case SelectorAction::kConfirmSaveImage: {
            // Downward arrow into tray (Save PNG icon)
            rt->DrawLine(D2D1::Point2F(cx, cy - u * 0.85f), D2D1::Point2F(cx, cy + u * 0.30f), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.45f, cy - u * 0.12f), D2D1::Point2F(cx, cy + u * 0.35f), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.45f, cy - u * 0.12f), D2D1::Point2F(cx, cy + u * 0.35f), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.85f, cy + u * 0.45f), D2D1::Point2F(cx - u * 0.85f, cy + u * 0.82f), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx - u * 0.85f, cy + u * 0.82f), D2D1::Point2F(cx + u * 0.85f, cy + u * 0.82f), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + u * 0.85f, cy + u * 0.45f), D2D1::Point2F(cx + u * 0.85f, cy + u * 0.82f), brush, sw);
            break;
        }
        case SelectorAction::kConfirmCopyImage: {
            // Overlapping sheets (Copy to Clipboard icon)
            rt->DrawRectangle(D2D1::RectF(cx - u * 0.78f, cy - u * 0.82f, cx + u * 0.30f, cy + u * 0.32f), brush, sw * 0.9f);
            rt->DrawRectangle(D2D1::RectF(cx - u * 0.28f, cy - u * 0.32f, cx + u * 0.80f, cy + u * 0.82f), brush, sw);
            break;
        }
        case SelectorAction::kCancel: {
            const float d = u * 0.68f;
            rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), brush, sw);
            rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx - d, cy + d), brush, sw);
            break;
        }
        default:
            break;
    }
}

}  // namespace

Status RegionSelectorOverlay::EnsureRenderTarget(int32_t width_px, int32_t height_px) noexcept {
    if (!overlay_hwnd_.IsValid() || width_px <= 0 || height_px <= 0) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid overlay dimensions for Direct2D");
    }

    // Note: Never call ID2D1RenderTarget::GetPixelSize()/GetSize() under MinGW-w64 x64 due to
    // GCC vs MSVC COM C++ aggregate-return RDX register ABI mismatch; track pixel size directly.
    if (render_target_ && (rt_width_px_ != width_px || rt_height_px_ != height_px)) {
        desktop_bitmap_.Reset();
        bmp_width_px_ = 0;
        bmp_height_px_ = 0;
        const D2D1_SIZE_U new_sz{static_cast<UINT32>(width_px), static_cast<UINT32>(height_px)};
        if (FAILED(render_target_->Resize(&new_sz))) {
            brush_.Reset();
            render_target_.Reset();
            rt_width_px_ = 0;
            rt_height_px_ = 0;
        } else {
            rt_width_px_ = width_px;
            rt_height_px_ = height_px;
        }
    }

    if (!render_target_) {
        D2D1_RENDER_TARGET_PROPERTIES rt_props{};
        rt_props.type = D2D1_RENDER_TARGET_TYPE_HARDWARE;
        rt_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        rt_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        // Lock Direct2D DPI to 96.0f so 1.0f unit == 1 exact PhysicalPx across mixed-DPI monitors
        rt_props.dpiX = 96.0f;
        rt_props.dpiY = 96.0f;
        rt_props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
        rt_props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;

        D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props{};
        hwnd_props.hwnd = overlay_hwnd_.Get();
        hwnd_props.pixelSize = D2D1_SIZE_U{
            static_cast<UINT32>(width_px),
            static_cast<UINT32>(height_px)};
        hwnd_props.presentOptions = D2D1_PRESENT_OPTIONS_IMMEDIATELY;

        ID2D1HwndRenderTarget* raw_rt = nullptr;
        HRESULT hr = d2d_shared_.D2dFactory()->CreateHwndRenderTarget(
            rt_props,
            hwnd_props,
            &raw_rt);
        if (FAILED(hr) || raw_rt == nullptr) {
            // Automatic fallback to DEFAULT (WARP software rasterizer) on headless/VM adapters
            rt_props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
            hr = d2d_shared_.D2dFactory()->CreateHwndRenderTarget(rt_props, hwnd_props, &raw_rt);
        }
        if (FAILED(hr) || raw_rt == nullptr) {
            LIVEPIN_LOG_HRESULT("Overlay", "CreateHwndRenderTarget", hr);
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "CreateHwndRenderTarget failed",
                static_cast<uint32_t>(hr));
        }
        render_target_.Attach(raw_rt);
        render_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_width_px_ = width_px;
        rt_height_px_ = height_px;

        ID2D1SolidColorBrush* raw_brush = nullptr;
        const HRESULT brush_hr = render_target_->CreateSolidColorBrush(
            MakeColor(1.0f, 1.0f, 1.0f, 1.0f),
            &raw_brush);
        if (FAILED(brush_hr) || raw_brush == nullptr) {
            render_target_.Reset();
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "CreateSolidColorBrush failed",
                static_cast<uint32_t>(brush_hr));
        }
        brush_.Attach(raw_brush);
    }

    if (snapshot_.IsValid()) {
        const int32_t sw = snapshot_.VirtualBounds().width;
        const int32_t sh = snapshot_.VirtualBounds().height;

        if (desktop_bitmap_ && bmp_width_px_ == sw && bmp_height_px_ == sh) {
            const HRESULT copy_hr = desktop_bitmap_->CopyFromMemory(
                nullptr,
                snapshot_.Pixels(),
                snapshot_.PitchBytes());
            if (SUCCEEDED(copy_hr)) {
                return Status::Ok();
            }
            desktop_bitmap_.Reset();
        }

        desktop_bitmap_.Reset();
        D2D1_BITMAP_PROPERTIES bmp_props{};
        bmp_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        bmp_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        bmp_props.dpiX = 96.0f;
        bmp_props.dpiY = 96.0f;

        const D2D1_SIZE_U bmp_size{static_cast<UINT32>(sw), static_cast<UINT32>(sh)};
        ID2D1Bitmap* raw_bmp = nullptr;
        const HRESULT bmp_hr = render_target_->CreateBitmap(
            bmp_size,
            snapshot_.Pixels(),
            snapshot_.PitchBytes(),
            bmp_props,
            &raw_bmp);
        if (FAILED(bmp_hr) || raw_bmp == nullptr) {
            LIVEPIN_LOG_HRESULT("Overlay", "CreateBitmap(DesktopSnapshot)", bmp_hr);
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "Failed to upload desktop snapshot to Direct2D bitmap",
                static_cast<uint32_t>(bmp_hr));
        }
        desktop_bitmap_.Attach(raw_bmp);
        bmp_width_px_ = sw;
        bmp_height_px_ = sh;
    }

    return Status::Ok();
}

void RegionSelectorOverlay::RenderFrame() noexcept {
    if (!session_active_ || virtual_bounds_.IsEmpty()) {
        return;
    }
    if (!render_target_ || !desktop_bitmap_ || !brush_) {
        if (!EnsureRenderTarget(virtual_bounds_.width, virtual_bounds_.height).ok()) {
            return;
        }
    }

    const float canvas_w = static_cast<float>(virtual_bounds_.width);
    const float canvas_h = static_cast<float>(virtual_bounds_.height);
    const float dpi_scale = ActiveCursorDpiScale();
    const MonitorDescriptor& active_mon = ActiveCursorMonitor();
    d2d_shared_.UpdateCachedFormatsForScale(dpi_scale);

    render_target_->BeginDraw();

    // 1. Blit 1:1 frozen physical desktop snapshot
    const D2D1_RECT_F full_rect{0.0f, 0.0f, canvas_w, canvas_h};
    render_target_->DrawBitmap(
        desktop_bitmap_.Get(),
        full_rect,
        1.0f,
        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
        full_rect);

    // 2. Dim background outside active selection/snapped window using 4 non-overlapping bands
    const PhysicalRect active_rect = state_.ActiveRect();
    brush_->SetColor(MakeColor(0.04f, 0.06f, 0.09f, 0.48f));
    if (active_rect.IsEmpty()) {
        render_target_->FillRectangle(full_rect, brush_.Get());
    } else {
        const D2D1_RECT_F sel = ScreenToClientD2dRect(active_rect);
        if (sel.top > 0.0f) {
            render_target_->FillRectangle(D2D1_RECT_F{0.0f, 0.0f, canvas_w, sel.top}, brush_.Get());
        }
        if (sel.bottom < canvas_h) {
            render_target_->FillRectangle(D2D1_RECT_F{0.0f, sel.bottom, canvas_w, canvas_h}, brush_.Get());
        }
        if (sel.left > 0.0f) {
            render_target_->FillRectangle(D2D1_RECT_F{0.0f, sel.top, sel.left, sel.bottom}, brush_.Get());
        }
        if (sel.right < canvas_w) {
            render_target_->FillRectangle(D2D1_RECT_F{sel.right, sel.top, canvas_w, sel.bottom}, brush_.Get());
        }

        // 3. Selection / Window-Snap accent border & 8 fine-tuning handles
        const bool is_hover = (state_.Phase() == SelectorPhase::kHoverSnapping);
        const float border_w = (is_hover ? 2.5f : 1.8f) * std::max(1.0f, dpi_scale * 0.85f);
        brush_->SetColor(MakeByteColor(59, 130, 246, 1.0f));  // Restrained Azure Blue #3B82F6
        render_target_->DrawRectangle(sel, brush_.Get(), border_w);

        if (!is_hover) {
            const int32_t half_px = std::max(4, static_cast<int32_t>(std::lround(4.0f * dpi_scale)));
            const auto handles = ComputeResizeHandleRects(active_rect, half_px);
            for (const auto& h_rect : handles) {
                const D2D1_RECT_F hf = ScreenToClientD2dRect(h_rect);
                brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 1.0f));
                render_target_->FillRectangle(hf, brush_.Get());
                brush_->SetColor(MakeByteColor(37, 99, 235, 1.0f));  // Cobalt Blue #2563EB
                render_target_->DrawRectangle(hf, brush_.Get(), 1.5f);
            }
        }

        // Dimension badge ("W × H") above top-left of selection
        wchar_t dim_text[48]{};
        std::swprintf(
            dim_text,
            sizeof(dim_text) / sizeof(dim_text[0]),
            L"%d \u00D7 %d px",
            static_cast<int>(active_rect.width),
            static_cast<int>(active_rect.height));
        const float badge_w = 108.0f * dpi_scale;
        const float badge_h = 22.0f * dpi_scale;
        float badge_y = sel.top - badge_h - 4.0f * dpi_scale;
        if (badge_y < 4.0f) {
            badge_y = sel.top + 4.0f * dpi_scale;
        }
        const D2D1_ROUNDED_RECT badge_rr{
            D2D1_RECT_F{sel.left, badge_y, sel.left + badge_w, badge_y + badge_h},
            4.0f * dpi_scale,
            4.0f * dpi_scale};
        brush_->SetColor(MakeColor(0.08f, 0.10f, 0.14f, 0.90f));
        render_target_->FillRoundedRectangle(badge_rr, brush_.Get());

        if (IDWriteTextFormat* badge_fmt = d2d_shared_.BadgeTextFormat()) {
            brush_->SetColor(MakeColor(0.95f, 0.98f, 1.0f, 1.0f));
            render_target_->DrawText(
                dim_text,
                static_cast<UINT32>(std::wcslen(dim_text)),
                badge_fmt,
                badge_rr.rect,
                brush_.Get());
        }
    }

    // 4. Floating Shortcut Action Bar ([画中画置顶] [极速录 GIF] [活贴纸截图] [取消])
    PhysicalRect avoid_toolbar{};
    if (state_.ShouldShowToolbar() && !active_rect.IsEmpty()) {
        current_toolbar_ = ComputeFloatingToolbarLayout(active_rect, active_mon.bounds, dpi_scale);
        avoid_toolbar = current_toolbar_.panel_bounds;
        const SelectorAction hovered_btn = state_.HoveredToolbarAction(current_toolbar_);
        RenderFloatingToolbar(current_toolbar_, hovered_btn, dpi_scale);
    } else {
        current_toolbar_ = FloatingToolbarLayout{};
    }

    // 5. Cursor-Following Pixel Crosshair Magnifier (W × H + RGB/HEX)
    if (state_.ShouldShowMagnifier() &&
        (avoid_toolbar.IsEmpty() || !avoid_toolbar.Contains(state_.Cursor()))) {
        const MagnifierLayout mag = ComputeMagnifierLayout(
            state_.Cursor(),
            active_mon.bounds,
            avoid_toolbar,
            dpi_scale);
        RenderCrosshairMagnifier(mag, state_.Cursor(), dpi_scale);
    }

    const HRESULT end_hr = render_target_->EndDraw();
    if (end_hr == kD2dErrRecreateTarget) {
        desktop_bitmap_.Reset();
        brush_.Reset();
        render_target_.Reset();
        rt_width_px_ = 0;
        rt_height_px_ = 0;
        bmp_width_px_ = 0;
        bmp_height_px_ = 0;
    }
}

void RegionSelectorOverlay::RenderFloatingToolbar(
    const FloatingToolbarLayout& toolbar,
    SelectorAction hovered_action,
    float dpi_scale) noexcept {
    const D2D1_RECT_F panel_rc = ScreenToClientD2dRect(toolbar.panel_bounds);
    const D2D1_ROUNDED_RECT panel_rr{panel_rc, 7.0f * dpi_scale, 7.0f * dpi_scale};

    brush_->SetColor(MakeColor(0.09f, 0.11f, 0.15f, 0.95f));
    render_target_->FillRoundedRectangle(panel_rr, brush_.Get());

    brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.16f));
    render_target_->DrawRoundedRectangle(panel_rr, brush_.Get(), 1.0f);

    IDWriteTextFormat* btn_fmt = d2d_shared_.ToolbarTextFormat();

    for (const auto& btn : toolbar.buttons) {
        const D2D1_RECT_F brc = ScreenToClientD2dRect(btn.bounds);
        const D2D1_ROUNDED_RECT brr{brc, 5.0f * dpi_scale, 5.0f * dpi_scale};
        const bool is_hovered = (btn.action == hovered_action && hovered_action != SelectorAction::kNone);

        if (is_hovered) {
            if (btn.action == SelectorAction::kCancel) {
                brush_->SetColor(MakeByteColor(220, 38, 38, 0.90f));
            } else {
                brush_->SetColor(MakeByteColor(37, 99, 235, 0.96f));  // Restrained Cobalt Blue #2563EB
            }
            render_target_->FillRoundedRectangle(brr, brush_.Get());
        } else if (btn.action == SelectorAction::kConfirmCopyImage) {
            brush_->SetColor(MakeByteColor(29, 78, 216, 0.82f));  // Subtle primary CTA for 1-click Copy
            render_target_->FillRoundedRectangle(brr, brush_.Get());
        } else {
            brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.06f));
            render_target_->FillRoundedRectangle(brr, brush_.Get());
        }

        const float btn_h = brc.bottom - brc.top;
        const float icon_u = std::max(4.5f, btn_h * 0.23f);
        const float icon_sw = std::max(1.2f, 1.35f * dpi_scale);
        const float icon_cx = brc.left + 14.0f * dpi_scale;
        const float icon_cy = (brc.top + brc.bottom) * 0.5f;

        brush_->SetColor(
            (btn.action == SelectorAction::kCancel && !is_hovered)
                ? MakeByteColor(203, 213, 225, 1.0f)
                : MakeColor(0.96f, 0.98f, 1.0f, 1.0f));
        DrawSelectorActionIcon(render_target_.Get(), brush_.Get(), btn.action, icon_cx, icon_cy, icon_u, icon_sw);

        if (btn_fmt != nullptr) {
            const wchar_t* label = ToolbarButtonLabel(btn.action);
            const D2D1_RECT_F text_rc{brc.left + 22.0f * dpi_scale, brc.top, brc.right - 4.0f * dpi_scale, brc.bottom};
            render_target_->DrawText(
                label,
                static_cast<UINT32>(std::wcslen(label)),
                btn_fmt,
                text_rc,
                brush_.Get());
        }
    }
}

void RegionSelectorOverlay::RenderCrosshairMagnifier(
    const MagnifierLayout& mag,
    PhysicalPoint cursor_screen,
    float dpi_scale) noexcept {
    const D2D1_RECT_F panel_rc = ScreenToClientD2dRect(mag.panel_bounds);
    const D2D1_ROUNDED_RECT panel_rr{panel_rc, 6.0f * dpi_scale, 6.0f * dpi_scale};

    brush_->SetColor(MakeColor(0.07f, 0.09f, 0.12f, 0.95f));
    render_target_->FillRoundedRectangle(panel_rr, brush_.Get());

    const D2D1_RECT_F grid_rc = ScreenToClientD2dRect(mag.grid_bounds);
    const int32_t half_cells = MagnifierLayout::kGridSampleCount / 2;
    const float cell_f = static_cast<float>(mag.cell_size_px);

    // Draw zoomed 11x11 physical pixel cells directly from DesktopSnapshot buffer
    for (int32_t gy = -half_cells; gy <= half_cells; ++gy) {
        for (int32_t gx = -half_cells; gx <= half_cells; ++gx) {
            const RgbColor px = snapshot_.SamplePixel({cursor_screen.x + gx, cursor_screen.y + gy});
            const float x0 = grid_rc.left + static_cast<float>(gx + half_cells) * cell_f;
            const float y0 = grid_rc.top + static_cast<float>(gy + half_cells) * cell_f;
            brush_->SetColor(MakeByteColor(px.r, px.g, px.b, 1.0f));
            render_target_->FillRectangle(D2D1_RECT_F{x0, y0, x0 + cell_f, y0 + cell_f}, brush_.Get());
        }
    }

    // Subtle pixel grid lines
    brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.14f));
    for (int32_t i = 1; i < MagnifierLayout::kGridSampleCount; ++i) {
        const float pos = static_cast<float>(i) * cell_f;
        render_target_->DrawLine(
            D2D1_POINT_2F{grid_rc.left + pos, grid_rc.top},
            D2D1_POINT_2F{grid_rc.left + pos, grid_rc.bottom},
            brush_.Get(),
            1.0f);
        render_target_->DrawLine(
            D2D1_POINT_2F{grid_rc.left, grid_rc.top + pos},
            D2D1_POINT_2F{grid_rc.right, grid_rc.top + pos},
            brush_.Get(),
            1.0f);
    }

    // Crosshair highlight arms + center pixel reticle
    const float cx0 = grid_rc.left + static_cast<float>(half_cells) * cell_f;
    const float cy0 = grid_rc.top + static_cast<float>(half_cells) * cell_f;
    brush_->SetColor(MakeByteColor(59, 130, 246, 0.28f));
    render_target_->FillRectangle(D2D1_RECT_F{cx0, grid_rc.top, cx0 + cell_f, cy0}, brush_.Get());
    render_target_->FillRectangle(D2D1_RECT_F{cx0, cy0 + cell_f, cx0 + cell_f, grid_rc.bottom}, brush_.Get());
    render_target_->FillRectangle(D2D1_RECT_F{grid_rc.left, cy0, cx0, cy0 + cell_f}, brush_.Get());
    render_target_->FillRectangle(D2D1_RECT_F{cx0 + cell_f, cy0, grid_rc.right, cy0 + cell_f}, brush_.Get());

    brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 1.0f));
    render_target_->DrawRectangle(D2D1_RECT_F{cx0, cy0, cx0 + cell_f, cy0 + cell_f}, brush_.Get(), 2.0f);
    brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.22f));
    render_target_->DrawRectangle(grid_rc, brush_.Get(), 1.0f);

    // Footer readout: Line 1 = physical W × H (or X, Y), Line 2 = color swatch + #HEX + RGB
    const RgbColor center_rgb = snapshot_.SamplePixel(cursor_screen);
    const std::string hex_str = FormatColorHex(center_rgb);
    const PhysicalRect active_rect = state_.ActiveRect();

    wchar_t line1[64]{};
    if (!active_rect.IsEmpty()) {
        std::swprintf(
            line1,
            64,
            L"%d \u00D7 %d  (%d,%d)",
            static_cast<int>(active_rect.width),
            static_cast<int>(active_rect.height),
            static_cast<int>(cursor_screen.x),
            static_cast<int>(cursor_screen.y));
    } else {
        std::swprintf(
            line1,
            64,
            L"XY (%d, %d)",
            static_cast<int>(cursor_screen.x),
            static_cast<int>(cursor_screen.y));
    }

    wchar_t line2[64]{};
    std::swprintf(
        line2,
        64,
        L"%hs (%u,%u,%u)",
        hex_str.c_str(),
        static_cast<unsigned>(center_rgb.r),
        static_cast<unsigned>(center_rgb.g),
        static_cast<unsigned>(center_rgb.b));

    const D2D1_RECT_F foot_rc = ScreenToClientD2dRect(mag.footer_bounds);
    const float mid_y = (foot_rc.top + foot_rc.bottom) * 0.5f;

    if (IDWriteTextFormat* mono_fmt = d2d_shared_.MagnifierTextFormat()) {
        brush_->SetColor(MakeByteColor(147, 197, 253, 1.0f));
        render_target_->DrawText(
            line1,
            static_cast<UINT32>(std::wcslen(line1)),
            mono_fmt,
            D2D1_RECT_F{foot_rc.left, foot_rc.top, foot_rc.right, mid_y},
            brush_.Get());

        const float swatch = 11.0f * dpi_scale;
        const float sy = mid_y + ((foot_rc.bottom - mid_y) - swatch) * 0.5f;
        const D2D1_RECT_F swatch_rc{foot_rc.left, sy, foot_rc.left + swatch, sy + swatch};
        brush_->SetColor(MakeByteColor(center_rgb.r, center_rgb.g, center_rgb.b, 1.0f));
        render_target_->FillRectangle(swatch_rc, brush_.Get());
        brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.7f));
        render_target_->DrawRectangle(swatch_rc, brush_.Get(), 1.0f);

        brush_->SetColor(MakeColor(0.92f, 0.95f, 0.98f, 1.0f));
        render_target_->DrawText(
            line2,
            static_cast<UINT32>(std::wcslen(line2)),
            mono_fmt,
            D2D1_RECT_F{foot_rc.left + swatch + 5.0f * dpi_scale, mid_y, foot_rc.right, foot_rc.bottom},
            brush_.Get());
    }

    brush_->SetColor(MakeColor(1.0f, 1.0f, 1.0f, 0.18f));
    render_target_->DrawRoundedRectangle(panel_rr, brush_.Get(), 1.0f);
}

}  // namespace livepin
