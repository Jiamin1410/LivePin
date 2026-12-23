#include "livepin/core/selector_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace livepin {
namespace {

int32_t ScaleMetric(int32_t base_px, float dpi_scale) noexcept {
    const float clamped = (dpi_scale < 0.75f) ? 1.0f : std::min(dpi_scale, 4.0f);
    return std::max(1, static_cast<int32_t>(std::lround(static_cast<float>(base_px) * clamped)));
}

bool RectsOverlap(const PhysicalRect& a, const PhysicalRect& b) noexcept {
    return !IntersectRects(a, b).IsEmpty();
}

}  // namespace

std::string FormatColorHex(RgbColor color) {
    char buf[16];
    std::snprintf(
        buf,
        sizeof(buf),
        "#%02X%02X%02X",
        static_cast<unsigned>(color.r),
        static_cast<unsigned>(color.g),
        static_cast<unsigned>(color.b));
    return std::string(buf);
}

std::string FormatColorRgbDecimal(RgbColor color) {
    char buf[32];
    std::snprintf(
        buf,
        sizeof(buf),
        "RGB(%u, %u, %u)",
        static_cast<unsigned>(color.r),
        static_cast<unsigned>(color.g),
        static_cast<unsigned>(color.b));
    return std::string(buf);
}

int HitTestTopmostSnapWindow(
    PhysicalPoint cursor_pt,
    const SnapWindowCandidate* candidates,
    size_t count) noexcept {
    if (candidates == nullptr || count == 0) {
        return -1;
    }

    // Step 1: Identify the frontmost unoccluded top-level window containing cursor_pt.
    uint64_t winning_root_id = 0;
    bool found_root = false;
    for (size_t i = 0; i < count; ++i) {
        if (candidates[i].root_bounds.Contains(cursor_pt)) {
            winning_root_id = candidates[i].root_window_id;
            found_root = true;
            break;
        }
    }
    if (!found_root) {
        return -1;
    }

    // Step 2: Within that frontmost top-level window only, select the tightest visible
    // sub-pane/window containing cursor_pt (preventing background occluded windows from bleeding through).
    int best_idx = -1;
    int64_t smallest_area = 0;
    for (size_t i = 0; i < count; ++i) {
        if (candidates[i].root_window_id != winning_root_id) {
            continue;
        }
        if (!candidates[i].snap_bounds.Contains(cursor_pt)) {
            continue;
        }
        const int64_t area = candidates[i].snap_bounds.Area();
        if (area <= 0) {
            continue;
        }
        if (best_idx < 0 || area < smallest_area) {
            best_idx = static_cast<int>(i);
            smallest_area = area;
        }
    }
    return best_idx;
}

int FindBestWindowForSelectionRect(
    const PhysicalRect& selection_rect,
    const SnapWindowCandidate* candidates,
    size_t count) noexcept {
    if (selection_rect.IsEmpty() || candidates == nullptr || count == 0) {
        return -1;
    }

    struct UniqueRoot {
        uint64_t root_id = 0;
        int first_idx = -1;
        PhysicalRect root_bounds;
        int visible_hits = 0;
    };

    constexpr size_t kMaxRoots = 64;
    UniqueRoot roots[kMaxRoots]{};
    size_t root_count = 0;

    for (size_t i = 0; i < count && root_count < kMaxRoots; ++i) {
        const uint64_t rid = candidates[i].root_window_id;
        if (rid == 0 || candidates[i].root_bounds.IsEmpty()) {
            continue;
        }
        bool seen = false;
        for (size_t r = 0; r < root_count; ++r) {
            if (roots[r].root_id == rid) {
                seen = true;
                break;
            }
        }
        if (!seen && !IntersectRects(selection_rect, candidates[i].root_bounds).IsEmpty()) {
            roots[root_count].root_id = rid;
            roots[root_count].first_idx = static_cast<int>(i);
            roots[root_count].root_bounds = candidates[i].root_bounds;
            roots[root_count].visible_hits = 0;
            ++root_count;
        }
    }
    if (root_count == 0) {
        return -1;
    }

    // Sample a deterministic 9x9 interior grid respecting front-to-back Z-order occlusion.
    constexpr int32_t kGridN = 9;
    int center_root_slot = -1;
    for (int32_t gy = 0; gy < kGridN; ++gy) {
        const int32_t py = selection_rect.y +
            static_cast<int32_t>((static_cast<int64_t>(gy) * 2 + 1) * selection_rect.height / (kGridN * 2));
        for (int32_t gx = 0; gx < kGridN; ++gx) {
            const int32_t px = selection_rect.x +
                static_cast<int32_t>((static_cast<int64_t>(gx) * 2 + 1) * selection_rect.width / (kGridN * 2));
            const PhysicalPoint pt{px, py};
            for (size_t r = 0; r < root_count; ++r) {
                if (roots[r].root_bounds.Contains(pt)) {
                    ++roots[r].visible_hits;
                    if (gx == kGridN / 2 && gy == kGridN / 2) {
                        center_root_slot = static_cast<int>(r);
                    }
                    break;
                }
            }
        }
    }

    int best_slot = -1;
    int best_hits = 0;
    for (size_t r = 0; r < root_count; ++r) {
        if (roots[r].visible_hits > best_hits ||
            (roots[r].visible_hits == best_hits && best_hits > 0 &&
             static_cast<int>(r) == center_root_slot)) {
            best_hits = roots[r].visible_hits;
            best_slot = static_cast<int>(r);
        }
    }
    return (best_slot >= 0) ? roots[static_cast<size_t>(best_slot)].first_idx : -1;
}

std::array<PhysicalRect, 8> ComputeResizeHandleRects(
    const PhysicalRect& selection_rect,
    int32_t handle_half_size_px) noexcept {
    const int32_t h = std::max(2, handle_half_size_px);
    const int32_t d = h * 2;
    const int32_t left = selection_rect.Left();
    const int32_t right = selection_rect.Right();
    const int32_t top = selection_rect.Top();
    const int32_t bottom = selection_rect.Bottom();
    const int32_t mid_x = left + selection_rect.width / 2;
    const int32_t mid_y = top + selection_rect.height / 2;

    // Order matches ResizeHandle::kTopLeft (1) .. kLeft (8)
    return {{
        PhysicalRect{left - h, top - h, d, d},
        PhysicalRect{mid_x - h, top - h, d, d},
        PhysicalRect{right - h, top - h, d, d},
        PhysicalRect{right - h, mid_y - h, d, d},
        PhysicalRect{right - h, bottom - h, d, d},
        PhysicalRect{mid_x - h, bottom - h, d, d},
        PhysicalRect{left - h, bottom - h, d, d},
        PhysicalRect{left - h, mid_y - h, d, d},
    }};
}

ResizeHandle HitTestSelectionHandles(
    PhysicalPoint cursor_pt,
    const PhysicalRect& selection_rect,
    int32_t handle_half_size_px,
    int32_t hit_padding_px) noexcept {
    if (selection_rect.IsEmpty()) {
        return ResizeHandle::kNone;
    }
    const int32_t effective_half = std::max(2, handle_half_size_px) + std::max(0, hit_padding_px);
    const auto handles = ComputeResizeHandleRects(selection_rect, effective_half);
    for (size_t i = 0; i < handles.size(); ++i) {
        if (handles[i].Contains(cursor_pt)) {
            return static_cast<ResizeHandle>(i + 1);
        }
    }
    if (selection_rect.Contains(cursor_pt)) {
        return ResizeHandle::kMoveInterior;
    }
    return ResizeHandle::kNone;
}

PhysicalRect ApplySelectionDrag(
    const PhysicalRect& anchor_rect,
    ResizeHandle handle,
    int32_t dx_px,
    int32_t dy_px,
    const PhysicalRect& desktop_bounds) noexcept {
    if (anchor_rect.IsEmpty() || desktop_bounds.IsEmpty()) {
        return anchor_rect;
    }

    if (handle == ResizeHandle::kMoveInterior) {
        PhysicalRect moved = anchor_rect;
        moved.x += dx_px;
        moved.y += dy_px;
        return ClampRectToBounds(moved, desktop_bounds);
    }

    int32_t left = anchor_rect.Left();
    int32_t top = anchor_rect.Top();
    int32_t right = anchor_rect.Right();
    int32_t bottom = anchor_rect.Bottom();

    switch (handle) {
        case ResizeHandle::kTopLeft:
            left += dx_px;
            top += dy_px;
            break;
        case ResizeHandle::kTop:
            top += dy_px;
            break;
        case ResizeHandle::kTopRight:
            right += dx_px;
            top += dy_px;
            break;
        case ResizeHandle::kRight:
            right += dx_px;
            break;
        case ResizeHandle::kBottomRight:
            right += dx_px;
            bottom += dy_px;
            break;
        case ResizeHandle::kBottom:
            bottom += dy_px;
            break;
        case ResizeHandle::kBottomLeft:
            left += dx_px;
            bottom += dy_px;
            break;
        case ResizeHandle::kLeft:
            left += dx_px;
            break;
        default:
            return anchor_rect;
    }

    int32_t norm_left = std::min(left, right);
    int32_t norm_right = std::max(left, right);
    int32_t norm_top = std::min(top, bottom);
    int32_t norm_bottom = std::max(top, bottom);

    norm_left = std::clamp(norm_left, desktop_bounds.Left(), desktop_bounds.Right() - 1);
    norm_top = std::clamp(norm_top, desktop_bounds.Top(), desktop_bounds.Bottom() - 1);
    norm_right = std::clamp(norm_right, norm_left + 1, desktop_bounds.Right());
    norm_bottom = std::clamp(norm_bottom, norm_top + 1, desktop_bounds.Bottom());

    return PhysicalRect{
        norm_left,
        norm_top,
        norm_right - norm_left,
        norm_bottom - norm_top};
}

FloatingToolbarLayout ComputeFloatingToolbarLayout(
    const PhysicalRect& selection_rect,
    const PhysicalRect& monitor_bounds,
    float dpi_scale) noexcept {
    FloatingToolbarLayout layout{};
    if (selection_rect.IsEmpty() || monitor_bounds.IsEmpty()) {
        return layout;
    }

    const int32_t pad = ScaleMetric(6, dpi_scale);
    const int32_t gap = ScaleMetric(6, dpi_scale);
    const int32_t btn_h = ScaleMetric(30, dpi_scale);
    const int32_t margin_y = ScaleMetric(10, dpi_scale);
    const int32_t margin_edge = ScaleMetric(8, dpi_scale);

    const std::array<int32_t, 6> btn_widths = {
        ScaleMetric(80, dpi_scale),   // [画中画]
        ScaleMetric(80, dpi_scale),   // [录 GIF]
        ScaleMetric(72, dpi_scale),   // [置顶]
        ScaleMetric(72, dpi_scale),   // [保存]
        ScaleMetric(72, dpi_scale),   // [复制]
        ScaleMetric(58, dpi_scale)};  // [取消]

    const std::array<SelectorAction, 6> actions = {
        SelectorAction::kConfirmLivePip,
        SelectorAction::kConfirmInstantGif,
        SelectorAction::kConfirmLiveSticky,
        SelectorAction::kConfirmSaveImage,
        SelectorAction::kConfirmCopyImage,
        SelectorAction::kCancel};

    int32_t total_w = pad * 2 + gap * static_cast<int32_t>(FloatingToolbarLayout::kButtonCount - 1u);
    for (int32_t w : btn_widths) {
        total_w += w;
    }
    const int32_t total_h = pad * 2 + btn_h;

    // Right-align with selection_rect, clamped horizontally within monitor_bounds.
    int32_t panel_x = selection_rect.Right() - total_w;
    const int32_t min_x = monitor_bounds.Left() + margin_edge;
    const int32_t max_x = std::max(min_x, monitor_bounds.Right() - margin_edge - total_w);
    panel_x = std::clamp(panel_x, min_x, max_x);

    // Prefer below selection; flip above if clipped at bottom; dock inside if fullscreen.
    int32_t panel_y = selection_rect.Bottom() + margin_y;
    if (panel_y + total_h > monitor_bounds.Bottom() - margin_edge) {
        const int32_t above_y = selection_rect.Top() - margin_y - total_h;
        if (above_y >= monitor_bounds.Top() + margin_edge) {
            panel_y = above_y;
        } else {
            panel_y = std::min(
                selection_rect.Bottom() - margin_y - total_h,
                monitor_bounds.Bottom() - margin_edge - total_h);
            panel_y = std::max(panel_y, monitor_bounds.Top() + margin_edge);
        }
    }

    layout.panel_bounds = PhysicalRect{panel_x, panel_y, total_w, total_h};

    int32_t cur_x = panel_x + pad;
    const int32_t btn_y = panel_y + pad;
    for (size_t i = 0; i < FloatingToolbarLayout::kButtonCount; ++i) {
        layout.buttons[i] = ToolbarButtonSpec{
            actions[i],
            PhysicalRect{cur_x, btn_y, btn_widths[i], btn_h}};
        cur_x += btn_widths[i] + gap;
    }
    return layout;
}

SelectorAction HitTestFloatingToolbar(
    PhysicalPoint cursor_pt,
    const FloatingToolbarLayout& layout) noexcept {
    if (!layout.panel_bounds.Contains(cursor_pt)) {
        return SelectorAction::kNone;
    }
    for (const auto& btn : layout.buttons) {
        if (btn.bounds.Contains(cursor_pt)) {
            return btn.action;
        }
    }
    return SelectorAction::kNone;
}

MagnifierLayout ComputeMagnifierLayout(
    PhysicalPoint cursor_pt,
    const PhysicalRect& monitor_bounds,
    const PhysicalRect& avoid_toolbar_rect,
    float dpi_scale) noexcept {
    MagnifierLayout mag{};
    const int32_t cell = std::max(8, ScaleMetric(11, dpi_scale));
    const int32_t grid_side = cell * MagnifierLayout::kGridSampleCount;
    const int32_t pad = ScaleMetric(8, dpi_scale);
    const int32_t footer_h = ScaleMetric(52, dpi_scale);
    const int32_t offset = ScaleMetric(22, dpi_scale);

    const int32_t panel_w = grid_side + pad * 2;
    const int32_t panel_h = grid_side + footer_h + pad * 2;

    // Candidate quadrants relative to cursor: Bottom-Right, Bottom-Left, Top-Right, Top-Left
    const std::array<PhysicalPoint, 4> candidates = {{
        PhysicalPoint{cursor_pt.x + offset, cursor_pt.y + offset},
        PhysicalPoint{cursor_pt.x - offset - panel_w, cursor_pt.y + offset},
        PhysicalPoint{cursor_pt.x + offset, cursor_pt.y - offset - panel_h},
        PhysicalPoint{cursor_pt.x - offset - panel_w, cursor_pt.y - offset - panel_h},
    }};

    PhysicalRect chosen{candidates[0].x, candidates[0].y, panel_w, panel_h};
    if (!monitor_bounds.IsEmpty()) {
        for (const auto& pt : candidates) {
            const PhysicalRect trial{pt.x, pt.y, panel_w, panel_h};
            const bool fits_monitor =
                trial.Left() >= monitor_bounds.Left() &&
                trial.Top() >= monitor_bounds.Top() &&
                trial.Right() <= monitor_bounds.Right() &&
                trial.Bottom() <= monitor_bounds.Bottom();
            const bool hits_toolbar =
                !avoid_toolbar_rect.IsEmpty() && RectsOverlap(trial, avoid_toolbar_rect);
            if (fits_monitor && !hits_toolbar) {
                chosen = trial;
                break;
            }
        }
        chosen = ClampRectToBounds(chosen, monitor_bounds);
    }

    mag.panel_bounds = chosen;
    mag.grid_bounds = PhysicalRect{chosen.x + pad, chosen.y + pad, grid_side, grid_side};
    mag.footer_bounds = PhysicalRect{
        chosen.x + pad,
        chosen.y + pad + grid_side + ScaleMetric(4, dpi_scale),
        grid_side,
        footer_h - ScaleMetric(4, dpi_scale)};
    mag.cell_size_px = cell;
    return mag;
}

}  // namespace livepin
