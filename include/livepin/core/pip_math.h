#ifndef LIVEPIN_CORE_PIP_MATH_H_
#define LIVEPIN_CORE_PIP_MATH_H_

#include <cstdint>
#include <vector>

#include "livepin/core/dpi_geometry.h"

namespace livepin {

constexpr float kPipMinScale = 0.25f;
constexpr float kPipMaxScale = 4.00f;
constexpr float kPipWheelScaleStep = 0.10f;
constexpr int32_t kPipMinWidthPx = 48;
constexpr int32_t kPipMinHeightPx = 32;

constexpr int32_t kPipMinOpacityPercent = 15;
constexpr int32_t kPipMaxOpacityPercent = 100;
constexpr int32_t kPipOpacityWheelStepPercent = 8;

struct NormalizedSubRect {
    double x_ratio = 0.0;
    double y_ratio = 0.0;
    double w_ratio = 1.0;
    double h_ratio = 1.0;
};

// Computes normalized [0..1] crop ratios of `selection_screen_rect` relative to
// `full_window_screen_rect` (GetWindowRect, which matches DWM thumbnail surface origin
// including Windows 10/11 invisible resize shadow borders).
NormalizedSubRect ComputeNormalizedWindowCrop(
    const PhysicalRect& selection_screen_rect,
    const PhysicalRect& full_window_screen_rect) noexcept;

// Reconstructs exact physical DWM rcSource crop inside `current_dwm_source_size`,
// preserving sub-region ratios when the target window resizes and clamping safely.
PhysicalRect ResolveDwmSourceRectFromNormalized(
    const NormalizedSubRect& norm,
    PhysicalSize current_dwm_source_size) noexcept;

// Computes proportional wheel-zoomed PiP window bounds (25%..400%) anchored around
// the center of `current_bounds` and clamped within `work_area` if non-empty.
PhysicalRect ComputeZoomedPipBounds(
    const PhysicalRect& current_bounds,
    PhysicalSize base_size,
    float current_scale,
    int wheel_notches,
    const PhysicalRect& work_area,
    float* out_new_scale) noexcept;

// Adjusts opacity percentage within [15%, 100%] and converts to Win32 [38..255] alpha byte.
int32_t StepPipOpacityPercent(int32_t current_percent, int wheel_notches) noexcept;
uint8_t OpacityPercentToAlphaByte(int32_t opacity_percent) noexcept;

// Computes initial topmost floating window rectangle for a newly created PiP card.
PhysicalRect ComputeInitialPipWindowBounds(
    const PhysicalRect& selection_screen_rect,
    const PhysicalRect& monitor_work_area,
    int32_t border_thickness_px) noexcept;

// Computes a non-overlapping placement adjacent to `source_screen_rect` inside
// `monitor_work_area` for fallback PiP windows when OS capture exclusion is unavailable.
// Returns `current_pip_bounds` unchanged if no non-overlapping spot fits.
PhysicalRect ComputeNonOverlappingPipBounds(
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& current_pip_bounds,
    const PhysicalRect& monitor_work_area,
    int32_t gap_px = 16) noexcept;

// Inspects a top-down BGRA32 screen capture of `source_screen_rect` along the visible
// 2px perimeter edges of `pip_window_rect` to detect whether the capture erroneously
// included the PiP window's own outer/inner border (self-capture recursion).
// `outer_rgb` and `inner_rgb` are packed 0x00RRGGBB values.
bool DetectSelfBorderInCapturedFrame(
    const uint8_t* bgra_pixels,
    int32_t frame_w,
    int32_t frame_h,
    const PhysicalRect& source_screen_rect,
    const PhysicalRect& pip_window_rect,
    uint32_t outer_rgb,
    uint32_t inner_rgb,
    const uint8_t* baseline_bgra = nullptr,
    uint8_t window_alpha = 255) noexcept;

enum class PipWatchMode : uint8_t {
    kOff = 0,
    kAlertOnChange = 1,  // Alert when region pixels change significantly
    kAlertOnIdle = 2     // Alert once an active region stays quiet for idle_settle_ms
};

enum class RegionWatchEvent : uint8_t {
    kNone = 0,
    kChanged = 1,
    kBecameIdle = 2
};

// Fast 2x2-strided BGRA frame-change detector returning fraction [0.0, 1.0] of changed samples.
double ComputeBgraRegionChangeRatio(
    const uint8_t* prev_bgra,
    const uint8_t* curr_bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    int32_t channel_delta_threshold = 18) noexcept;

// Extracts a compact downsampled BGRA sample (longest side <= max_dim) from crop_rect inside
// a top-down 32-bit BGRA frame for low-memory Smart Watch diffing.
void DownsampleBgraSubRect(
    const uint8_t* src_bgra,
    int32_t src_width,
    int32_t src_height,
    int32_t src_stride_bytes,
    const PhysicalRect& crop_rect,
    int32_t max_dim,
    int32_t* out_width,
    int32_t* out_height,
    std::vector<uint8_t>* out_bgra);

// Pure deterministic state machine for PiP Smart Watch ("On Change" & "On Idle/Done").
class RegionWatchDetector {
public:
    void Configure(
        PipWatchMode mode,
        double change_ratio_threshold = 0.015,
        uint32_t cooldown_ms = 5000,
        uint32_t idle_settle_ms = 3000) noexcept;
    void Reset() noexcept;

    PipWatchMode Mode() const noexcept { return mode_; }
    RegionWatchEvent OnFrameDiff(double changed_ratio, uint64_t now_ms) noexcept;

private:
    PipWatchMode mode_ = PipWatchMode::kOff;
    double change_threshold_ = 0.015;
    uint32_t cooldown_ms_ = 5000;
    uint32_t idle_settle_ms_ = 3000;
    uint64_t last_alert_ms_ = 0;
    bool has_alerted_ = false;
    bool saw_activity_ = false;
    uint64_t last_activity_ms_ = 0;
};

}  // namespace livepin

#endif  // LIVEPIN_CORE_PIP_MATH_H_
