#ifndef LIVEPIN_CORE_PIP_MATH_H_
#define LIVEPIN_CORE_PIP_MATH_H_

#include <cstdint>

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

}  // namespace livepin

#endif  // LIVEPIN_CORE_PIP_MATH_H_
