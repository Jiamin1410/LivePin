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

PhysicalRect ComputeNonOverlappingPipBounds(
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& current_pip_bounds,
    const PhysicalRect& monitor_work_area,
    int32_t gap_px) noexcept {
    if (source_screen_rect.IsEmpty() ||
        current_pip_bounds.IsEmpty() ||
        monitor_work_area.IsEmpty()) {
        return current_pip_bounds;
    }

    const int32_t w = current_pip_bounds.width;
    const int32_t h = current_pip_bounds.height;
    const int32_t max_x = std::max(monitor_work_area.Left(), monitor_work_area.Right() - w);
    const int32_t max_y = std::max(monitor_work_area.Top(), monitor_work_area.Bottom() - h);
    const int32_t clamped_x = std::clamp(source_screen_rect.x, monitor_work_area.Left(), max_x);
    const int32_t clamped_y = std::clamp(source_screen_rect.y, monitor_work_area.Top(), max_y);

    const int32_t gaps[2] = {std::max<int32_t>(0, gap_px), 0};
    for (int gi = 0; gi < 2; ++gi) {
        if (gi == 1 && gaps[0] == 0) {
            break;
        }
        const int32_t g = gaps[gi];
        const PhysicalRect candidates[4] = {
            PhysicalRect{source_screen_rect.Right() + g, clamped_y, w, h},     // Right
            PhysicalRect{source_screen_rect.Left() - g - w, clamped_y, w, h},  // Left
            PhysicalRect{clamped_x, source_screen_rect.Bottom() + g, w, h},    // Bottom
            PhysicalRect{clamped_x, source_screen_rect.Top() - g - h, w, h},   // Top
        };
        for (const auto& cand : candidates) {
            const bool fits =
                cand.Left() >= monitor_work_area.Left() &&
                cand.Top() >= monitor_work_area.Top() &&
                cand.Right() <= monitor_work_area.Right() &&
                cand.Bottom() <= monitor_work_area.Bottom();
            if (fits && IntersectRects(cand, source_screen_rect).IsEmpty()) {
                return cand;
            }
        }
    }
    return current_pip_bounds;
}

namespace {

inline const uint8_t* BgraPixelAt(const uint8_t* buf, int32_t frame_w, int32_t x, int32_t y) noexcept {
    return buf + (static_cast<size_t>(y) * static_cast<size_t>(frame_w) + static_cast<size_t>(x)) * 4u;
}

inline bool BgraPixelMatchesBorder(
    const uint8_t* px,
    uint32_t rgb,
    const uint8_t* base_px,
    uint8_t alpha) noexcept {
    const int32_t tr = static_cast<int32_t>((rgb >> 16) & 0xFFu);
    const int32_t tg = static_cast<int32_t>((rgb >> 8) & 0xFFu);
    const int32_t tb = static_cast<int32_t>(rgb & 0xFFu);
    int32_t er = tr;
    int32_t eg = tg;
    int32_t eb = tb;
    int32_t tol = 4;
    if (alpha < 255u && base_px != nullptr) {
        const int32_t a = static_cast<int32_t>(alpha);
        const int32_t inv_a = 255 - a;
        er = (tr * a + static_cast<int32_t>(base_px[2]) * inv_a + 127) / 255;
        eg = (tg * a + static_cast<int32_t>(base_px[1]) * inv_a + 127) / 255;
        eb = (tb * a + static_cast<int32_t>(base_px[0]) * inv_a + 127) / 255;
        tol = 6;
    }
    return std::abs(static_cast<int32_t>(px[2]) - er) <= tol &&
           std::abs(static_cast<int32_t>(px[1]) - eg) <= tol &&
           std::abs(static_cast<int32_t>(px[0]) - eb) <= tol;
}

inline bool BaselineAlreadyHasBorderPair(
    const uint8_t* baseline_bgra,
    int32_t frame_w,
    int32_t ox,
    int32_t oy,
    int32_t ix,
    int32_t iy,
    uint32_t outer_rgb,
    uint32_t inner_rgb) noexcept {
    if (baseline_bgra == nullptr) {
        return false;
    }
    const uint8_t* bo = BgraPixelAt(baseline_bgra, frame_w, ox, oy);
    const uint8_t* bi = BgraPixelAt(baseline_bgra, frame_w, ix, iy);
    return BgraPixelMatchesBorder(bo, outer_rgb, nullptr, 255u) &&
           BgraPixelMatchesBorder(bi, inner_rgb, nullptr, 255u);
}

bool CheckHorizontalSelfBorderEdge(
    const uint8_t* bgra_pixels,
    const uint8_t* baseline_bgra,
    int32_t frame_w,
    int32_t frame_h,
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& pip_window_rect,
    int32_t ry_out,
    int32_t ry_in,
    uint32_t outer_rgb,
    uint32_t inner_rgb,
    uint8_t window_alpha) noexcept {
    constexpr int32_t kMinEligibleSamples = 12;
    if (ry_out < 0 || ry_out >= frame_h || ry_in < 0 || ry_in >= frame_h) {
        return false;
    }
    const int32_t x0 = std::max<int32_t>(0, pip_window_rect.x - source_screen_rect.x + 2);
    const int32_t x1 = std::min<int32_t>(frame_w, pip_window_rect.Right() - source_screen_rect.x - 2);
    if (x1 - x0 < kMinEligibleSamples) {
        return false;
    }
    int32_t eligible = 0;
    int32_t matched = 0;
    for (int32_t x = x0; x < x1; ++x) {
        if (BaselineAlreadyHasBorderPair(baseline_bgra, frame_w, x, ry_out, x, ry_in, outer_rgb, inner_rgb)) {
            continue;
        }
        ++eligible;
        const uint8_t* po = BgraPixelAt(bgra_pixels, frame_w, x, ry_out);
        const uint8_t* pi = BgraPixelAt(bgra_pixels, frame_w, x, ry_in);
        const uint8_t* bo = (baseline_bgra != nullptr) ? BgraPixelAt(baseline_bgra, frame_w, x, ry_out) : nullptr;
        const uint8_t* bi = (baseline_bgra != nullptr) ? BgraPixelAt(baseline_bgra, frame_w, x, ry_in) : nullptr;
        if (BgraPixelMatchesBorder(po, outer_rgb, bo, window_alpha) &&
            BgraPixelMatchesBorder(pi, inner_rgb, bi, window_alpha)) {
            ++matched;
        }
    }
    return eligible >= kMinEligibleSamples && matched * 100 >= eligible * 85;
}

bool CheckVerticalSelfBorderEdge(
    const uint8_t* bgra_pixels,
    const uint8_t* baseline_bgra,
    int32_t frame_w,
    int32_t frame_h,
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& pip_window_rect,
    int32_t rx_out,
    int32_t rx_in,
    uint32_t outer_rgb,
    uint32_t inner_rgb,
    uint8_t window_alpha) noexcept {
    constexpr int32_t kMinEligibleSamples = 12;
    if (rx_out < 0 || rx_out >= frame_w || rx_in < 0 || rx_in >= frame_w) {
        return false;
    }
    const int32_t y0 = std::max<int32_t>(0, pip_window_rect.y - source_screen_rect.y + 2);
    const int32_t y1 = std::min<int32_t>(frame_h, pip_window_rect.Bottom() - source_screen_rect.y - 2);
    if (y1 - y0 < kMinEligibleSamples) {
        return false;
    }
    int32_t eligible = 0;
    int32_t matched = 0;
    for (int32_t y = y0; y < y1; ++y) {
        if (BaselineAlreadyHasBorderPair(baseline_bgra, frame_w, rx_out, y, rx_in, y, outer_rgb, inner_rgb)) {
            continue;
        }
        ++eligible;
        const uint8_t* po = BgraPixelAt(bgra_pixels, frame_w, rx_out, y);
        const uint8_t* pi = BgraPixelAt(bgra_pixels, frame_w, rx_in, y);
        const uint8_t* bo = (baseline_bgra != nullptr) ? BgraPixelAt(baseline_bgra, frame_w, rx_out, y) : nullptr;
        const uint8_t* bi = (baseline_bgra != nullptr) ? BgraPixelAt(baseline_bgra, frame_w, rx_in, y) : nullptr;
        if (BgraPixelMatchesBorder(po, outer_rgb, bo, window_alpha) &&
            BgraPixelMatchesBorder(pi, inner_rgb, bi, window_alpha)) {
            ++matched;
        }
    }
    return eligible >= kMinEligibleSamples && matched * 100 >= eligible * 85;
}

}  // namespace

bool DetectSelfBorderInCapturedFrame(
    const uint8_t* bgra_pixels,
    int32_t frame_w,
    int32_t frame_h,
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& pip_window_rect,
    uint32_t outer_rgb,
    uint32_t inner_rgb,
    const uint8_t* baseline_bgra,
    uint8_t window_alpha) noexcept {
    if (bgra_pixels == nullptr ||
        frame_w <= 0 || frame_h <= 0 ||
        source_screen_rect.width != frame_w || source_screen_rect.height != frame_h ||
        pip_window_rect.width < 16 || pip_window_rect.height < 16 ||
        window_alpha == 0 ||
        IntersectRects(source_screen_rect, pip_window_rect).IsEmpty()) {
        return false;
    }

    const int32_t top_y = pip_window_rect.y - source_screen_rect.y;
    const int32_t bot_y = pip_window_rect.Bottom() - 1 - source_screen_rect.y;
    const int32_t left_x = pip_window_rect.x - source_screen_rect.x;
    const int32_t right_x = pip_window_rect.Right() - 1 - source_screen_rect.x;

    return CheckHorizontalSelfBorderEdge(
               bgra_pixels, baseline_bgra, frame_w, frame_h,
               source_screen_rect, pip_window_rect,
               top_y, top_y + 1, outer_rgb, inner_rgb, window_alpha) ||
           CheckHorizontalSelfBorderEdge(
               bgra_pixels, baseline_bgra, frame_w, frame_h,
               source_screen_rect, pip_window_rect,
               bot_y, bot_y - 1, outer_rgb, inner_rgb, window_alpha) ||
           CheckVerticalSelfBorderEdge(
               bgra_pixels, baseline_bgra, frame_w, frame_h,
               source_screen_rect, pip_window_rect,
               left_x, left_x + 1, outer_rgb, inner_rgb, window_alpha) ||
           CheckVerticalSelfBorderEdge(
               bgra_pixels, baseline_bgra, frame_w, frame_h,
               source_screen_rect, pip_window_rect,
               right_x, right_x - 1, outer_rgb, inner_rgb, window_alpha);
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
