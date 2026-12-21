#include "livepin/core/selector_model.h"

#include <algorithm>
#include <cstdlib>

namespace livepin {
namespace {

constexpr int32_t kMinDragThresholdPx = 3;
constexpr int32_t kBaseHandleHalfPx = 4;
constexpr int32_t kBaseHandleHitPadPx = 4;

}  // namespace

void SelectorStateMachine::BeginSession(
    SelectorEntryIntent intent,
    const PhysicalRect& desktop_bounds,
    std::vector<SnapWindowCandidate> snap_candidates,
    PhysicalPoint initial_cursor) {
    intent_ = intent;
    phase_ = SelectorPhase::kHoverSnapping;
    desktop_bounds_ = desktop_bounds;
    candidates_ = std::move(snap_candidates);

    cursor_ = initial_cursor;
    hovered_candidate_idx_ = -1;
    bound_window_id_ = 0;
    bound_window_bounds_ = PhysicalRect{};
    drag_origin_ = initial_cursor;
    drag_anchor_rect_ = PhysicalRect{};
    active_drag_handle_ = ResizeHandle::kNone;
    pressed_toolbar_action_ = SelectorAction::kNone;
    selection_rect_ = PhysicalRect{};
    outcome_ = SelectionOutcome{};

    UpdateHoveredSnapWindow();
}

void SelectorStateMachine::UpdateHoveredSnapWindow() noexcept {
    hovered_candidate_idx_ = HitTestTopmostSnapWindow(
        cursor_,
        candidates_.data(),
        candidates_.size());
    if (hovered_candidate_idx_ >= 0) {
        const auto& c = candidates_[static_cast<size_t>(hovered_candidate_idx_)];
        bound_window_id_ = c.root_window_id;
        bound_window_bounds_ = c.root_bounds;
    } else {
        bound_window_id_ = 0;
        bound_window_bounds_ = PhysicalRect{};
    }
}

void SelectorStateMachine::OnMouseMove(PhysicalPoint cursor_pt) noexcept {
    cursor_ = cursor_pt;

    switch (phase_) {
        case SelectorPhase::kHoverSnapping:
            UpdateHoveredSnapWindow();
            break;

        case SelectorPhase::kDraggingNew: {
            const int32_t dx = std::abs(cursor_.x - drag_origin_.x);
            const int32_t dy = std::abs(cursor_.y - drag_origin_.y);
            if (dx >= kMinDragThresholdPx || dy >= kMinDragThresholdPx || !selection_rect_.IsEmpty()) {
                const PhysicalRect raw = NormalizeRectFromPoints(drag_origin_, cursor_);
                selection_rect_ = IntersectRects(raw, desktop_bounds_);
            }
            break;
        }

        case SelectorPhase::kMovingSelection:
        case SelectorPhase::kResizingSelection: {
            const int32_t dx = cursor_.x - drag_origin_.x;
            const int32_t dy = cursor_.y - drag_origin_.y;
            selection_rect_ = ApplySelectionDrag(
                drag_anchor_rect_,
                active_drag_handle_,
                dx,
                dy,
                desktop_bounds_);
            break;
        }

        default:
            break;
    }
}

void SelectorStateMachine::OnLeftButtonDown(PhysicalPoint cursor_pt, float active_dpi_scale) noexcept {
    cursor_ = cursor_pt;
    pressed_toolbar_action_ = SelectorAction::kNone;

    if (phase_ == SelectorPhase::kHoverSnapping) {
        UpdateHoveredSnapWindow();
        drag_origin_ = cursor_pt;
        selection_rect_ = PhysicalRect{};
        phase_ = SelectorPhase::kDraggingNew;
        return;
    }

    if (phase_ == SelectorPhase::kAdjusting) {
        const FloatingToolbarLayout toolbar = ComputeFloatingToolbarLayout(
            selection_rect_,
            desktop_bounds_,
            active_dpi_scale);
        const SelectorAction tb_hit = HitTestFloatingToolbar(cursor_pt, toolbar);
        if (tb_hit != SelectorAction::kNone) {
            pressed_toolbar_action_ = tb_hit;
            return;
        }

        const int32_t scale_half = std::max(
            kBaseHandleHalfPx,
            static_cast<int32_t>(static_cast<float>(kBaseHandleHalfPx) * active_dpi_scale));
        const int32_t scale_pad = std::max(
            kBaseHandleHitPadPx,
            static_cast<int32_t>(static_cast<float>(kBaseHandleHitPadPx) * active_dpi_scale));

        const ResizeHandle handle = HitTestSelectionHandles(
            cursor_pt,
            selection_rect_,
            scale_half,
            scale_pad);
        if (handle == ResizeHandle::kMoveInterior) {
            drag_origin_ = cursor_pt;
            drag_anchor_rect_ = selection_rect_;
            active_drag_handle_ = handle;
            phase_ = SelectorPhase::kMovingSelection;
        } else if (handle != ResizeHandle::kNone) {
            drag_origin_ = cursor_pt;
            drag_anchor_rect_ = selection_rect_;
            active_drag_handle_ = handle;
            phase_ = SelectorPhase::kResizingSelection;
        } else {
            // Clicking outside existing selection begins a fresh drag selection
            UpdateHoveredSnapWindow();
            drag_origin_ = cursor_pt;
            selection_rect_ = PhysicalRect{};
            phase_ = SelectorPhase::kDraggingNew;
        }
    }
}

void SelectorStateMachine::OnLeftButtonUp(PhysicalPoint cursor_pt, bool hold_shift_to_adjust) noexcept {
    cursor_ = cursor_pt;

    if (phase_ == SelectorPhase::kAdjusting && pressed_toolbar_action_ != SelectorAction::kNone) {
        const SelectorAction act = pressed_toolbar_action_;
        pressed_toolbar_action_ = SelectorAction::kNone;
        if (act == SelectorAction::kCancel) {
            CancelSession();
        } else {
            ConfirmWithAction(act);
        }
        return;
    }

    if (phase_ == SelectorPhase::kDraggingNew) {
        if (selection_rect_.IsEmpty()) {
            // Single click without drag: adopt hovered snapped window/sub-pane if available!
            if (hovered_candidate_idx_ >= 0) {
                const auto& c = candidates_[static_cast<size_t>(hovered_candidate_idx_)];
                selection_rect_ = IntersectRects(c.snap_bounds, desktop_bounds_);
                bound_window_id_ = c.root_window_id;
                bound_window_bounds_ = c.root_bounds;
            }
        } else {
            // Custom dragged region: bind underlying window at drag center for Live PiP projection
            const PhysicalPoint center{
                selection_rect_.x + selection_rect_.width / 2,
                selection_rect_.y + selection_rect_.height / 2};
            const int hit_idx = HitTestTopmostSnapWindow(center, candidates_.data(), candidates_.size());
            if (hit_idx >= 0) {
                bound_window_id_ = candidates_[static_cast<size_t>(hit_idx)].root_window_id;
                bound_window_bounds_ = candidates_[static_cast<size_t>(hit_idx)].root_bounds;
            }
        }

        if (selection_rect_.IsEmpty()) {
            phase_ = SelectorPhase::kHoverSnapping;
            UpdateHoveredSnapWindow();
            return;
        }

        if (intent_ != SelectorEntryIntent::kUnifiedPrompt && !hold_shift_to_adjust) {
            ConfirmWithAction(DefaultConfirmActionForIntent());
            return;
        }
        phase_ = SelectorPhase::kAdjusting;
        return;
    }

    if (phase_ == SelectorPhase::kMovingSelection || phase_ == SelectorPhase::kResizingSelection) {
        active_drag_handle_ = ResizeHandle::kNone;
        // Re-bind target window under adjusted selection center
        const PhysicalPoint center{
            selection_rect_.x + selection_rect_.width / 2,
            selection_rect_.y + selection_rect_.height / 2};
        const int hit_idx = HitTestTopmostSnapWindow(center, candidates_.data(), candidates_.size());
        if (hit_idx >= 0) {
            bound_window_id_ = candidates_[static_cast<size_t>(hit_idx)].root_window_id;
            bound_window_bounds_ = candidates_[static_cast<size_t>(hit_idx)].root_bounds;
        }
        phase_ = SelectorPhase::kAdjusting;
    }
}

void SelectorStateMachine::OnRightButtonUp() noexcept {
    if (phase_ == SelectorPhase::kAdjusting ||
        phase_ == SelectorPhase::kDraggingNew ||
        phase_ == SelectorPhase::kMovingSelection ||
        phase_ == SelectorPhase::kResizingSelection) {
        // First right-click resets current selection back to live window hover-snapping
        selection_rect_ = PhysicalRect{};
        active_drag_handle_ = ResizeHandle::kNone;
        pressed_toolbar_action_ = SelectorAction::kNone;
        phase_ = SelectorPhase::kHoverSnapping;
        UpdateHoveredSnapWindow();
        return;
    }
    CancelSession();
}

void SelectorStateMachine::NudgeSelection(int32_t dx_px, int32_t dy_px, bool resize_edges) noexcept {
    if (phase_ != SelectorPhase::kAdjusting || selection_rect_.IsEmpty()) {
        return;
    }
    const ResizeHandle handle = resize_edges ? ResizeHandle::kBottomRight : ResizeHandle::kMoveInterior;
    selection_rect_ = ApplySelectionDrag(selection_rect_, handle, dx_px, dy_px, desktop_bounds_);
}

SelectorAction SelectorStateMachine::DefaultConfirmActionForIntent() const noexcept {
    switch (intent_) {
        case SelectorEntryIntent::kDirectLivePip:
            return SelectorAction::kConfirmLivePip;
        case SelectorEntryIntent::kDirectInstantGif:
            return SelectorAction::kConfirmInstantGif;
        case SelectorEntryIntent::kDirectLiveSticky:
        case SelectorEntryIntent::kUnifiedPrompt:
        default:
            return SelectorAction::kConfirmLiveSticky;
    }
}

void SelectorStateMachine::ConfirmWithAction(SelectorAction action) noexcept {
    if (action == SelectorAction::kCancel || action == SelectorAction::kNone) {
        CancelSession();
        return;
    }
    if (selection_rect_.IsEmpty() && phase_ == SelectorPhase::kHoverSnapping && hovered_candidate_idx_ >= 0) {
        const auto& c = candidates_[static_cast<size_t>(hovered_candidate_idx_)];
        selection_rect_ = IntersectRects(c.snap_bounds, desktop_bounds_);
        bound_window_id_ = c.root_window_id;
        bound_window_bounds_ = c.root_bounds;
    }
    if (selection_rect_.IsEmpty()) {
        return;
    }
    FinalizeSelection(action);
}

void SelectorStateMachine::CancelSession() noexcept {
    phase_ = SelectorPhase::kCancelled;
    outcome_ = SelectionOutcome{};
    outcome_.action = SelectorAction::kCancel;
}

void SelectorStateMachine::FinalizeSelection(SelectorAction action) noexcept {
    phase_ = SelectorPhase::kCompleted;
    outcome_.action = action;
    outcome_.selection_rect = selection_rect_;
    outcome_.target_window_id = bound_window_id_;
    outcome_.target_window_bounds = bound_window_bounds_;

    if (bound_window_id_ != 0 && !bound_window_bounds_.IsEmpty()) {
        const PhysicalRect clipped = IntersectRects(selection_rect_, bound_window_bounds_);
        if (!clipped.IsEmpty()) {
            outcome_.window_relative_rect = PhysicalRect{
                clipped.x - bound_window_bounds_.x,
                clipped.y - bound_window_bounds_.y,
                clipped.width,
                clipped.height};
        } else {
            outcome_.window_relative_rect = PhysicalRect{};
        }
    } else {
        outcome_.window_relative_rect = PhysicalRect{};
    }
}

PhysicalRect SelectorStateMachine::ActiveRect() const noexcept {
    if (phase_ == SelectorPhase::kHoverSnapping) {
        if (hovered_candidate_idx_ >= 0) {
            return IntersectRects(
                candidates_[static_cast<size_t>(hovered_candidate_idx_)].snap_bounds,
                desktop_bounds_);
        }
        return PhysicalRect{};
    }
    return selection_rect_;
}

bool SelectorStateMachine::HasActiveSelection() const noexcept {
    return !ActiveRect().IsEmpty();
}

bool SelectorStateMachine::ShouldShowMagnifier() const noexcept {
    return phase_ == SelectorPhase::kHoverSnapping ||
           phase_ == SelectorPhase::kDraggingNew ||
           phase_ == SelectorPhase::kResizingSelection;
}

SelectorAction SelectorStateMachine::HoveredToolbarAction(const FloatingToolbarLayout& toolbar) const noexcept {
    if (phase_ != SelectorPhase::kAdjusting) {
        return SelectorAction::kNone;
    }
    return HitTestFloatingToolbar(cursor_, toolbar);
}

ResizeHandle SelectorStateMachine::ActiveHoverHandle(int32_t handle_half_px, int32_t hit_pad_px) const noexcept {
    if (phase_ == SelectorPhase::kResizingSelection || phase_ == SelectorPhase::kMovingSelection) {
        return active_drag_handle_;
    }
    if (phase_ == SelectorPhase::kAdjusting) {
        return HitTestSelectionHandles(cursor_, selection_rect_, handle_half_px, hit_pad_px);
    }
    return ResizeHandle::kNone;
}

}  // namespace livepin
