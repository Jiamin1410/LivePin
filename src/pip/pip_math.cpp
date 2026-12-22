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

double ComputeBgraRegionChangeRatio(
    const uint8_t* prev_bgra,
    const uint8_t* curr_bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    int32_t channel_delta_threshold) noexcept {
    if (prev_bgra == nullptr || curr_bgra == nullptr ||
        width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return 0.0;
    }
    const int32_t step = (width >= 64 && height >= 64) ? 2 : 1;
    const int32_t thr = std::max<int32_t>(1, channel_delta_threshold);
    uint64_t total = 0;
    uint64_t changed = 0;
    for (int32_t y = 0; y < height; y += step) {
        const uint8_t* r0 = prev_bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
        const uint8_t* r1 = curr_bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
        for (int32_t x = 0; x < width; x += step) {
            const uint8_t* p0 = r0 + static_cast<size_t>(x) * 4u;
            const uint8_t* p1 = r1 + static_cast<size_t>(x) * 4u;
            const int32_t db = std::abs(static_cast<int32_t>(p0[0]) - static_cast<int32_t>(p1[0]));
            const int32_t dg = std::abs(static_cast<int32_t>(p0[1]) - static_cast<int32_t>(p1[1]));
            const int32_t dr = std::abs(static_cast<int32_t>(p0[2]) - static_cast<int32_t>(p1[2]));
            if (db > thr || dg > thr || dr > thr) {
                ++changed;
            }
            ++total;
        }
    }
    return (total > 0) ? (static_cast<double>(changed) / static_cast<double>(total)) : 0.0;
}

void DownsampleBgraSubRect(
    const uint8_t* src_bgra,
    int32_t src_width,
    int32_t src_height,
    int32_t src_stride_bytes,
    const PhysicalRect& crop_rect,
    int32_t max_dim,
    int32_t* out_width,
    int32_t* out_height,
    std::vector<uint8_t>* out_bgra) {
    if (out_width == nullptr || out_height == nullptr || out_bgra == nullptr) {
        return;
    }
    *out_width = 0;
    *out_height = 0;
    out_bgra->clear();

    if (src_bgra == nullptr || src_width <= 0 || src_height <= 0 ||
        src_stride_bytes < src_width * 4 || max_dim <= 0) {
        return;
    }

    const PhysicalRect bounds{0, 0, src_width, src_height};
    const PhysicalRect clipped = IntersectRects(crop_rect, bounds);
    if (clipped.IsEmpty()) {
        return;
    }

    int32_t dst_w = clipped.width;
    int32_t dst_h = clipped.height;
    if (dst_w > max_dim || dst_h > max_dim) {
        const double scale = static_cast<double>(max_dim) /
                             static_cast<double>(std::max(dst_w, dst_h));
        dst_w = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(dst_w) * scale)));
        dst_h = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(dst_h) * scale)));
    }

    out_bgra->resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u);
    for (int32_t dy = 0; dy < dst_h; ++dy) {
        const int32_t sy = clipped.y + std::min<int32_t>(
            clipped.height - 1,
            static_cast<int32_t>((static_cast<int64_t>(dy) * 2 + 1) * clipped.height / (static_cast<int64_t>(dst_h) * 2)));
        const uint8_t* src_row = src_bgra + static_cast<size_t>(sy) * static_cast<size_t>(src_stride_bytes);
        uint8_t* dst_row = out_bgra->data() + static_cast<size_t>(dy) * static_cast<size_t>(dst_w) * 4u;
        for (int32_t dx = 0; dx < dst_w; ++dx) {
            const int32_t sx = clipped.x + std::min<int32_t>(
                clipped.width - 1,
                static_cast<int32_t>((static_cast<int64_t>(dx) * 2 + 1) * clipped.width / (static_cast<int64_t>(dst_w) * 2)));
            const uint8_t* sp = src_row + static_cast<size_t>(sx) * 4u;
            uint8_t* dp = dst_row + static_cast<size_t>(dx) * 4u;
            dp[0] = sp[0];
            dp[1] = sp[1];
            dp[2] = sp[2];
            dp[3] = 255u;
        }
    }

    *out_width = dst_w;
    *out_height = dst_h;
}

void RegionWatchDetector::Configure(
    PipWatchMode mode,
    double change_ratio_threshold,
    uint32_t cooldown_ms,
    uint32_t idle_settle_ms) noexcept {
    mode_ = mode;
    change_threshold_ = std::clamp(change_ratio_threshold, 0.0005, 1.0);
    cooldown_ms_ = std::max<uint32_t>(500, cooldown_ms);
    idle_settle_ms_ = std::max<uint32_t>(500, idle_settle_ms);
    Reset();
}

void RegionWatchDetector::Reset() noexcept {
    last_alert_ms_ = 0;
    has_alerted_ = false;
    saw_activity_ = false;
    last_activity_ms_ = 0;
}

RegionWatchEvent RegionWatchDetector::OnFrameDiff(double changed_ratio, uint64_t now_ms) noexcept {
    if (mode_ == PipWatchMode::kOff) {
        return RegionWatchEvent::kNone;
    }

    const bool active_change = (changed_ratio >= change_threshold_);
    if (mode_ == PipWatchMode::kAlertOnChange) {
        if (active_change && (!has_alerted_ || now_ms >= last_alert_ms_ + cooldown_ms_)) {
            has_alerted_ = true;
            last_alert_ms_ = now_ms;
            return RegionWatchEvent::kChanged;
        }
        return RegionWatchEvent::kNone;
    }

    // kAlertOnIdle: wait for observed activity, then fire once quiet for >= idle_settle_ms_
    if (active_change) {
        saw_activity_ = true;
        last_activity_ms_ = now_ms;
        return RegionWatchEvent::kNone;
    }
    if (saw_activity_ && now_ms >= last_activity_ms_ + idle_settle_ms_) {
        saw_activity_ = false;
        has_alerted_ = true;
        last_alert_ms_ = now_ms;
        return RegionWatchEvent::kBecameIdle;
    }
    return RegionWatchEvent::kNone;
}

}  // namespace livepin
