#include "livepin/core/annotation_model.h"

#include <algorithm>
#include <cmath>

namespace livepin {

float AnnotationStrokeForPreset(int preset_index) noexcept {
    switch (preset_index) {
        case 0: return 2.0f;
        case 2: return 7.0f;
        default: return 4.0f;
    }
}

float AnnotationFontSizeForPreset(int preset_index) noexcept {
    switch (preset_index) {
        case 0: return 16.0f;
        case 2: return 30.0f;
        default: return 22.0f;
    }
}

std::vector<AnnotationPoint> ComputeTaperedArrowPolygon(
    AnnotationPoint start,
    AnnotationPoint end,
    float stroke_width) {
    const float dx = end.x - start.x;
    const float dy = end.y - start.y;
    const float len = std::hypot(dx, dy);
    if (len < 4.0f) {
        return {};
    }

    const float ux = dx / len;
    const float uy = dy / len;
    const float px = -uy;
    const float py = ux;

    const float w = std::clamp(stroke_width, 1.5f, 16.0f);
    const float head_len = std::min(len * 0.45f, std::max(14.0f, w * 4.2f));
    const float head_half_w = std::max(6.5f, w * 2.1f);
    const float neck_half_w = std::max(1.8f, w * 0.62f);
    const float tail_half_w = std::max(0.8f, w * 0.22f);

    const float neck_x = end.x - ux * head_len;
    const float neck_y = end.y - uy * head_len;

    return {
        {start.x + px * tail_half_w, start.y + py * tail_half_w},
        {neck_x + px * neck_half_w, neck_y + py * neck_half_w},
        {neck_x + px * head_half_w, neck_y + py * head_half_w},
        {end.x, end.y},
        {neck_x - px * head_half_w, neck_y - py * head_half_w},
        {neck_x - px * neck_half_w, neck_y - py * neck_half_w},
        {start.x - px * tail_half_w, start.y - py * tail_half_w}
    };
}

bool AppendBrushPointDecimated(
    std::vector<AnnotationPoint>& points,
    AnnotationPoint pt,
    float min_dist_px) {
    if (!points.empty()) {
        const float dx = pt.x - points.back().x;
        const float dy = pt.y - points.back().y;
        if (dx * dx + dy * dy < min_dist_px * min_dist_px) {
            return false;
        }
    }
    points.push_back(pt);
    return true;
}

void AnnotationDocument::BeginDraft(AnnotationItem draft) {
    draft_ = std::move(draft);
    has_draft_ = true;
}

void AnnotationDocument::UpdateDraftEnd(AnnotationPoint pt) noexcept {
    if (!has_draft_) return;
    draft_.end = pt;
}

void AnnotationDocument::AppendDraftBrushPoint(AnnotationPoint pt) {
    if (!has_draft_ || draft_.tool != AnnotationTool::kBrush) return;
    (void)AppendBrushPointDecimated(draft_.points, pt);
}

bool AnnotationDocument::CommitDraft() {
    if (!has_draft_) return false;
    has_draft_ = false;

    bool valid = false;
    switch (draft_.tool) {
        case AnnotationTool::kRect:
            valid = (std::fabs(draft_.end.x - draft_.start.x) >= 3.0f ||
                     std::fabs(draft_.end.y - draft_.start.y) >= 3.0f);
            break;
        case AnnotationTool::kArrow:
            valid = (std::hypot(draft_.end.x - draft_.start.x, draft_.end.y - draft_.start.y) >= 5.0f);
            break;
        case AnnotationTool::kBrush:
            valid = (draft_.points.size() >= 2u);
            break;
        case AnnotationTool::kText:
            valid = !draft_.text.empty();
            break;
        case AnnotationTool::kNone:
            valid = false;
            break;
    }

    if (!valid) {
        draft_ = AnnotationItem{};
        return false;
    }
    items_.push_back(std::move(draft_));
    draft_ = AnnotationItem{};
    redo_stack_.clear();
    return true;
}

void AnnotationDocument::CancelDraft() noexcept {
    has_draft_ = false;
    draft_ = AnnotationItem{};
}

void AnnotationDocument::AddItem(AnnotationItem item) {
    items_.push_back(std::move(item));
    redo_stack_.clear();
}

bool AnnotationDocument::Undo() noexcept {
    if (items_.empty()) return false;
    redo_stack_.push_back(std::move(items_.back()));
    items_.pop_back();
    return true;
}

bool AnnotationDocument::Redo() noexcept {
    if (redo_stack_.empty()) return false;
    items_.push_back(std::move(redo_stack_.back()));
    redo_stack_.pop_back();
    return true;
}

void AnnotationDocument::Clear() noexcept {
    items_.clear();
    redo_stack_.clear();
    CancelDraft();
}

}  // namespace livepin
