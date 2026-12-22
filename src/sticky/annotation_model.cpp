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

int32_t MosaicBlockSizeForPreset(int preset_index) noexcept {
    switch (preset_index) {
        case 0: return 8;
        case 2: return 20;
        default: return 13;
    }
}

bool IsPrivacyAnnotationTool(AnnotationTool tool) noexcept {
    return tool == AnnotationTool::kMosaic || tool == AnnotationTool::kRedact;
}

void ApplyMosaicRectToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    AnnotationPoint start,
    AnnotationPoint end,
    int32_t block_size_px) noexcept {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) return;
    const int32_t x0 = std::clamp(static_cast<int32_t>(std::floor(std::min(start.x, end.x))), 0, width);
    const int32_t y0 = std::clamp(static_cast<int32_t>(std::floor(std::min(start.y, end.y))), 0, height);
    const int32_t x1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(start.x, end.x))), 0, width);
    const int32_t y1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(start.y, end.y))), 0, height);
    if (x1 <= x0 || y1 <= y0) return;

    const int32_t bs = std::clamp(block_size_px, 4, 64);
    for (int32_t by = y0; by < y1; by += bs) {
        const int32_t by_end = std::min(y1, by + bs);
        for (int32_t bx = x0; bx < x1; bx += bs) {
            const int32_t bx_end = std::min(x1, bx + bs);
            uint64_t sum_b = 0, sum_g = 0, sum_r = 0;
            uint64_t count = 0;
            for (int32_t y = by; y < by_end; ++y) {
                const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
                for (int32_t x = bx; x < bx_end; ++x) {
                    const uint8_t* p = row + static_cast<size_t>(x) * 4u;
                    sum_b += p[0];
                    sum_g += p[1];
                    sum_r += p[2];
                    ++count;
                }
            }
            if (count == 0) continue;
            const uint8_t avg_b = static_cast<uint8_t>(sum_b / count);
            const uint8_t avg_g = static_cast<uint8_t>(sum_g / count);
            const uint8_t avg_r = static_cast<uint8_t>(sum_r / count);
            for (int32_t y = by; y < by_end; ++y) {
                uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
                for (int32_t x = bx; x < bx_end; ++x) {
                    uint8_t* p = row + static_cast<size_t>(x) * 4u;
                    p[0] = avg_b;
                    p[1] = avg_g;
                    p[2] = avg_r;
                    p[3] = 255u;
                }
            }
        }
    }
}

void ApplyRedactRectToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    AnnotationPoint start,
    AnnotationPoint end,
    AnnotationColor color) noexcept {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) return;
    const int32_t x0 = std::clamp(static_cast<int32_t>(std::floor(std::min(start.x, end.x))), 0, width);
    const int32_t y0 = std::clamp(static_cast<int32_t>(std::floor(std::min(start.y, end.y))), 0, height);
    const int32_t x1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(start.x, end.x))), 0, width);
    const int32_t y1 = std::clamp(static_cast<int32_t>(std::ceil(std::max(start.y, end.y))), 0, height);
    if (x1 <= x0 || y1 <= y0) return;

    for (int32_t y = y0; y < y1; ++y) {
        uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
        for (int32_t x = x0; x < x1; ++x) {
            uint8_t* p = row + static_cast<size_t>(x) * 4u;
            p[0] = color.b;
            p[1] = color.g;
            p[2] = color.r;
            p[3] = 255u;
        }
    }
}

void ApplyPrivacyAnnotationsToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    const std::vector<AnnotationItem>& items) noexcept {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return;
    }
    for (const auto& item : items) {
        if (item.tool == AnnotationTool::kMosaic) {
            const int32_t bs = std::clamp(static_cast<int32_t>(std::lround(item.stroke_width)), 4, 64);
            ApplyMosaicRectToBgra(bgra, width, height, stride_bytes, item.start, item.end, bs);
        } else if (item.tool == AnnotationTool::kRedact) {
            ApplyRedactRectToBgra(bgra, width, height, stride_bytes, item.start, item.end, item.color);
        }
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

int HitTestTextAnnotation(
    const std::vector<AnnotationItem>& items,
    float img_x,
    float img_y) noexcept {
    constexpr float kPadPx = 5.0f;
    for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i) {
        const auto& item = items[static_cast<size_t>(i)];
        if (item.tool != AnnotationTool::kText || item.text.empty()) {
            continue;
        }
        const float fsize = std::max(10.0f, item.font_size_px);
        float units = 0.0f;
        for (size_t k = 0; k < item.text.size();) {
            const uint8_t b = static_cast<uint8_t>(item.text[k]);
            if (b < 0x80u) {
                units += 0.62f;
                k += 1u;
            } else if ((b & 0xE0u) == 0xC0u) {
                units += 0.75f;
                k += 2u;
            } else if ((b & 0xF0u) == 0xE0u) {
                units += 1.05f;
                k += 3u;
            } else {
                units += 1.05f;
                k += 4u;
            }
        }
        const float est_w = std::max(fsize * 1.6f, units * fsize);
        const float est_h = fsize * 1.45f;
        const float x0 = item.start.x - kPadPx;
        const float y0 = item.start.y - kPadPx;
        const float x1 = item.start.x + est_w + kPadPx;
        const float y1 = item.start.y + est_h + kPadPx;
        if (img_x >= x0 && img_x <= x1 && img_y >= y0 && img_y <= y1) {
            return i;
        }
    }
    return -1;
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
        case AnnotationTool::kMosaic:
        case AnnotationTool::kRedact:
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

bool AnnotationDocument::UpdateItemText(size_t index, std::string new_text) {
    if (index >= items_.size() || items_[index].tool != AnnotationTool::kText || new_text.empty()) {
        return false;
    }
    items_[index].text = std::move(new_text);
    redo_stack_.clear();
    return true;
}

bool AnnotationDocument::RemoveItemAt(size_t index) noexcept {
    if (index >= items_.size()) {
        return false;
    }
    items_.erase(items_.begin() + static_cast<ptrdiff_t>(index));
    redo_stack_.clear();
    return true;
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

bool AnnotationDocument::HasPrivacyAnnotations() const noexcept {
    if (has_draft_ && IsPrivacyAnnotationTool(draft_.tool)) {
        return true;
    }
    for (const auto& item : items_) {
        if (IsPrivacyAnnotationTool(item.tool)) {
            return true;
        }
    }
    return false;
}

}  // namespace livepin
