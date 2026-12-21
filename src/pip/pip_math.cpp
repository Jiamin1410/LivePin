#include "livepin/core/pip_math.h"

#include <algorithm>
#include <cmath>

namespace livepin {

NormalizedSubRect ComputeNormalizedWindowCrop(
    const PhysicalRect& selection_screen_rect,
    const PhysicalRect& full_window_screen_rect) noexcept {
    if (selection_screen_rect.IsEmpty() || full_window_screen_rect.IsEmpty()) {
        return NormalizedSubRect{0.0, 0.0, 1.0, 1.0};
    }

    const PhysicalRect clipped = IntersectRects(selection_screen_rect, full_window_screen_rect);
    if (clipped.IsEmpty()) {
        return NormalizedSubRect{0.0, 0.0, 1.0, 1.0};
    }

    const double win_w = static_cast<double>(full_window_screen_rect.width);
    const double win_h = static_cast<double>(full_window_screen_rect.height);

    NormalizedSubRect norm{};
    norm.x_ratio = std::clamp(
        static_cast<double>(clipped.x - full_window_screen_rect.x) / win_w,
        0.0,
        1.0);
    norm.y_ratio = std::clamp(
        static_cast<double>(clipped.y - full_window_screen_rect.y) / win_h,
        0.0,
        1.0);
    norm.w_ratio = std::clamp(
        static_cast<double>(clipped.width) / win_w,
        0.0,
        1.0 - norm.x_ratio);
    norm.h_ratio = std::clamp(
        static_cast<double>(clipped.height) / win_h,
        0.0,
        1.0 - norm.y_ratio);

    if (norm.w_ratio <= 0.0 || norm.h_ratio <= 0.0) {
        return NormalizedSubRect{0.0, 0.0, 1.0, 1.0};
    }
    return norm;
}

PhysicalRect ResolveDwmSourceRectFromNormalized(
    const NormalizedSubRect& norm,
    PhysicalSize current_dwm_source_size) noexcept {
    if (current_dwm_source_size.IsEmpty()) {
        return PhysicalRect{};
    }

    const double sw = static_cast<double>(current_dwm_source_size.width);
    const double sh = static_cast<double>(current_dwm_source_size.height);

    int32_t left = static_cast<int32_t>(std::lround(norm.x_ratio * sw));
    int32_t top = static_cast<int32_t>(std::lround(norm.y_ratio * sh));
    int32_t width = static_cast<int32_t>(std::lround(norm.w_ratio * sw));
    int32_t height = static_cast<int32_t>(std::lround(norm.h_ratio * sh));

    left = std::clamp(left, 0, current_dwm_source_size.width - 1);
    top = std::clamp(top, 0, current_dwm_source_size.height - 1);
    width = std::clamp(width, 1, current_dwm_source_size.width - left);
    height = std::clamp(height, 1, current_dwm_source_size.height - top);

    return PhysicalRect{left, top, width, height};
}

PhysicalRect ComputeZoomedPipBounds(
    const PhysicalRect& current_bounds,
    PhysicalSize base_size,
    float current_scale,
    int wheel_notches,
    const PhysicalRect& work_area,
    float* out_new_scale) noexcept {
    if (base_size.IsEmpty() || current_bounds.IsEmpty()) {
        if (out_new_scale != nullptr) {
            *out_new_scale = current_scale;
        }
        return current_bounds;
    }

    const float min_scale_w = static_cast<float>(kPipMinWidthPx) / static_cast<float>(base_size.width);
    const float min_scale_h = static_cast<float>(kPipMinHeightPx) / static_cast<float>(base_size.height);
    const float effective_min_scale = std::min(
        kPipMaxScale,
        std::max({kPipMinScale, min_scale_w, min_scale_h}));

    float target_scale = current_scale + static_cast<float>(wheel_notches) * kPipWheelScaleStep;
    target_scale = std::clamp(target_scale, effective_min_scale, kPipMaxScale);

    const int32_t new_w = std::max(
        kPipMinWidthPx,
        static_cast<int32_t>(std::lround(static_cast<double>(base_size.width) * target_scale)));
    const int32_t new_h = std::max(
        kPipMinHeightPx,
        static_cast<int32_t>(std::lround(static_cast<double>(base_size.height) * target_scale)));

    const int32_t center_x = current_bounds.x + current_bounds.width / 2;
    const int32_t center_y = current_bounds.y + current_bounds.height / 2;

    PhysicalRect zoomed{
        center_x - new_w / 2,
        center_y - new_h / 2,
        new_w,
        new_h};

    if (!work_area.IsEmpty()) {
        if (zoomed.width <= work_area.width) {
            const int32_t max_x = work_area.Right() - zoomed.width;
            zoomed.x = std::clamp(zoomed.x, work_area.x, max_x);
        }
        if (zoomed.height <= work_area.height) {
            const int32_t max_y = work_area.Bottom() - zoomed.height;
            zoomed.y = std::clamp(zoomed.y, work_area.y, max_y);
        }
    }

    if (out_new_scale != nullptr) {
        *out_new_scale = target_scale;
    }
    return zoomed;
}

int32_t StepPipOpacityPercent(int32_t current_percent, int wheel_notches) noexcept {
    const int32_t next = current_percent + wheel_notches * kPipOpacityWheelStepPercent;
    return std::clamp(next, kPipMinOpacityPercent, kPipMaxOpacityPercent);
}

uint8_t OpacityPercentToAlphaByte(int32_t opacity_percent) noexcept {
    const int32_t clamped = std::clamp(opacity_percent, kPipMinOpacityPercent, kPipMaxOpacityPercent);
    const int32_t alpha = (clamped * 255 + 50) / 100;
    return static_cast<uint8_t>(std::clamp(alpha, 1, 255));
}

PhysicalRect ComputeInitialPipWindowBounds(
    const PhysicalRect& selection_screen_rect,
    const PhysicalRect& monitor_work_area,
    int32_t border_thickness_px) noexcept {
    if (selection_screen_rect.IsEmpty()) {
        return PhysicalRect{};
    }
    const int32_t b = std::max(0, border_thickness_px);
    const int32_t w = std::max(kPipMinWidthPx, selection_screen_rect.width + b * 2);
    const int32_t h = std::max(kPipMinHeightPx, selection_screen_rect.height + b * 2);

    // Subtle +16px pop-out offset so the newly spawned floating PiP card is immediately
    // distinguishable from the underlying source region at 1:1 scale.
    constexpr int32_t kPopOutOffsetPx = 16;
    PhysicalRect candidate{
        selection_screen_rect.x - b + kPopOutOffsetPx,
        selection_screen_rect.y - b + kPopOutOffsetPx,
        w,
        h};

    if (!monitor_work_area.IsEmpty()) {
        candidate = ClampRectToBounds(candidate, monitor_work_area);
    }
    return candidate;
}

}  // namespace livepin
