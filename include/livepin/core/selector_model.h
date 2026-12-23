#ifndef LIVEPIN_CORE_SELECTOR_MODEL_H_
#define LIVEPIN_CORE_SELECTOR_MODEL_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"

namespace livepin {

struct RgbColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;

    constexpr bool operator==(const RgbColor& other) const noexcept {
        return r == other.r && g == other.g && b == other.b;
    }
};

// Formats "#RRGGBB" (uppercase hex) and "RGB(r, g, b)" without heap locale overhead.
std::string FormatColorHex(RgbColor color);
std::string FormatColorRgbDecimal(RgbColor color);

enum class SelectorEntryIntent : uint8_t {
    kUnifiedPrompt = 0,     // Ctrl+Shift+A: select -> fine-tune + pick toolbar button
    kDirectLiveSticky = 1,  // Alt+1: direct dispatch to Live Sticky on mouse release
    kDirectLivePip = 2,     // Alt+2: direct dispatch to Live PiP on mouse release
    kDirectInstantGif = 3   // Alt+3: direct dispatch to Instant GIF on mouse release
};

enum class SelectorPhase : uint8_t {
    kIdle = 0,
    kHoverSnapping = 1,
    kDraggingNew = 2,
    kMovingSelection = 3,
    kResizingSelection = 4,
    kAdjusting = 5,
    kCompleted = 6,
    kCancelled = 7
};

enum class SelectorAction : uint8_t {
    kNone = 0,
    kConfirmLivePip = 1,
    kConfirmInstantGif = 2,
    kConfirmLiveSticky = 3,
    kCancel = 4,
    kConfirmCopyImage = 5,
    kConfirmSaveImage = 6
};

enum class ResizeHandle : uint8_t {
    kNone = 0,
    kTopLeft = 1,
    kTop = 2,
    kTopRight = 3,
    kRight = 4,
    kBottomRight = 5,
    kBottom = 6,
    kBottomLeft = 7,
    kLeft = 8,
    kMoveInterior = 9
};

struct SnapWindowCandidate {
    // Opaque numeric HWND identifiers so core remains free of <windows.h>.
    uint64_t root_window_id = 0;
    uint64_t sub_window_id = 0;
    PhysicalRect root_bounds;
    PhysicalRect snap_bounds;
};

struct ToolbarButtonSpec {
    SelectorAction action = SelectorAction::kNone;
    PhysicalRect bounds;
};

struct FloatingToolbarLayout {
    static constexpr size_t kButtonCount = 6;
    PhysicalRect panel_bounds;
    std::array<ToolbarButtonSpec, kButtonCount> buttons;
};

struct MagnifierLayout {
    static constexpr int32_t kGridSampleCount = 11;  // 11x11 odd grid centered on cursor
    PhysicalRect panel_bounds;
    PhysicalRect grid_bounds;
    PhysicalRect footer_bounds;
    int32_t cell_size_px = 10;
};

struct SelectionOutcome {
    SelectorAction action = SelectorAction::kNone;
    PhysicalRect selection_rect;
    uint64_t target_window_id = 0;
    PhysicalRect target_window_bounds;
    PhysicalRect window_relative_rect;
    // Frozen BGRA32 pixels (top-down, tightly packed stride = width * 4) cropped from the
    // desktop snapshot captured when the selector was activated. Populated for still-image
    // actions so transient on-screen content is preserved even if it disappears before confirm.
    std::vector<uint8_t> captured_bgra;
    int32_t captured_width = 0;
    int32_t captured_height = 0;

    bool HasCapturedImage() const noexcept {
        return captured_width > 0 &&
               captured_height > 0 &&
               captured_bgra.size() ==
                   static_cast<size_t>(captured_width) * static_cast<size_t>(captured_height) * 4u;
    }
};

// Returns index into `candidates` (ordered front-to-back in Z-order) respecting
// foreground top-level window occlusion, or -1 if no candidate contains `cursor_pt`.
int HitTestTopmostSnapWindow(
    PhysicalPoint cursor_pt,
    const SnapWindowCandidate* candidates,
    size_t count) noexcept;

// Returns index of the candidate whose top-level root window covers the largest
// unoccluded visible area within `selection_rect` (falling back to center hit-test
// on ties), or -1 if no candidate intersects `selection_rect`.
int FindBestWindowForSelectionRect(
    const PhysicalRect& selection_rect,
    const SnapWindowCandidate* candidates,
    size_t count) noexcept;

// Computes the 8 anchor handle squares around `selection_rect` (in physical pixels).
std::array<PhysicalRect, 8> ComputeResizeHandleRects(
    const PhysicalRect& selection_rect,
    int32_t handle_half_size_px) noexcept;

// Hit-tests the 8 resize handles first (with `hit_padding_px`), then interior move area.
ResizeHandle HitTestSelectionHandles(
    PhysicalPoint cursor_pt,
    const PhysicalRect& selection_rect,
    int32_t handle_half_size_px,
    int32_t hit_padding_px) noexcept;

// Applies dragging delta from `anchor_rect` for any of the 8 handles or interior move,
// automatically normalizing inverted drags and clamping to `desktop_bounds`.
PhysicalRect ApplySelectionDrag(
    const PhysicalRect& anchor_rect,
    ResizeHandle handle,
    int32_t dx_px,
    int32_t dy_px,
    const PhysicalRect& desktop_bounds) noexcept;

// Positions the 4-button action bar below selection_rect, flipping above or docking
// inside bottom-right when constrained by `monitor_bounds`.
FloatingToolbarLayout ComputeFloatingToolbarLayout(
    const PhysicalRect& selection_rect,
    const PhysicalRect& monitor_bounds,
    float dpi_scale) noexcept;

SelectorAction HitTestFloatingToolbar(
    PhysicalPoint cursor_pt,
    const FloatingToolbarLayout& layout) noexcept;

// Positions the cursor-following crosshair magnifier around `cursor_pt`, flipping
// quadrants near monitor edges and avoiding overlap with `avoid_toolbar_rect`.
MagnifierLayout ComputeMagnifierLayout(
    PhysicalPoint cursor_pt,
    const PhysicalRect& monitor_bounds,
    const PhysicalRect& avoid_toolbar_rect,
    float dpi_scale) noexcept;

// Pure deterministic state machine driving the region selector lifecycle.
class SelectorStateMachine {
public:
    void BeginSession(
        SelectorEntryIntent intent,
        const PhysicalRect& desktop_bounds,
        std::vector<SnapWindowCandidate> snap_candidates,
        PhysicalPoint initial_cursor);

    void OnMouseMove(PhysicalPoint cursor_pt) noexcept;
    void OnLeftButtonDown(PhysicalPoint cursor_pt, float active_dpi_scale) noexcept;
    void OnLeftButtonUp(PhysicalPoint cursor_pt, bool hold_shift_to_adjust = false) noexcept;
    // Right-click cancels adjusting selection back to hover-snapping, or cancels session if already hovering.
    void OnRightButtonUp() noexcept;

    // Keyboard micro-adjustments (arrow keys move by step_px, or resize bottom/right if resize_mode).
    void NudgeSelection(int32_t dx_px, int32_t dy_px, bool resize_edges) noexcept;
    void ConfirmWithAction(SelectorAction action) noexcept;
    void CancelSession() noexcept;

    SelectorEntryIntent Intent() const noexcept { return intent_; }
    SelectorPhase Phase() const noexcept { return phase_; }
    PhysicalPoint Cursor() const noexcept { return cursor_; }
    PhysicalRect ActiveRect() const noexcept;
    bool HasActiveSelection() const noexcept;
    bool ShouldShowToolbar() const noexcept { return phase_ == SelectorPhase::kAdjusting; }
    bool ShouldShowMagnifier() const noexcept;
    SelectorAction HoveredToolbarAction(const FloatingToolbarLayout& toolbar) const noexcept;
    ResizeHandle ActiveHoverHandle(int32_t handle_half_px, int32_t hit_pad_px) const noexcept;

    const SelectionOutcome& Outcome() const noexcept { return outcome_; }

private:
    void UpdateHoveredSnapWindow() noexcept;
    void FinalizeSelection(SelectorAction action) noexcept;
    SelectorAction DefaultConfirmActionForIntent() const noexcept;

    SelectorEntryIntent intent_ = SelectorEntryIntent::kUnifiedPrompt;
    SelectorPhase phase_ = SelectorPhase::kIdle;
    PhysicalRect desktop_bounds_;
    std::vector<SnapWindowCandidate> candidates_;

    PhysicalPoint cursor_;
    int hovered_candidate_idx_ = -1;
    uint64_t bound_window_id_ = 0;
    PhysicalRect bound_window_bounds_;

    PhysicalPoint drag_origin_;
    PhysicalRect drag_anchor_rect_;
    ResizeHandle active_drag_handle_ = ResizeHandle::kNone;
    SelectorAction pressed_toolbar_action_ = SelectorAction::kNone;

    PhysicalRect selection_rect_;
    SelectionOutcome outcome_;
};

}  // namespace livepin

#endif  // LIVEPIN_CORE_SELECTOR_MODEL_H_
