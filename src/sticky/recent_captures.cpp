#include "livepin/core/recent_captures.h"

#include <algorithm>

namespace livepin {

RecentCaptureStore::RecentCaptureStore(size_t max_items, size_t max_total_bytes) noexcept
    : max_items_(std::max<size_t>(1u, max_items)),
      max_total_bytes_(std::max<size_t>(1024u, max_total_bytes)) {}

void RecentCaptureStore::SetEnabled(bool enabled) noexcept {
    enabled_ = enabled;
    if (!enabled_) {
        Clear();
    }
}

uint32_t RecentCaptureStore::Push(
    std::string timestamp_utf8,
    std::string source_tag_utf8,
    const PhysicalRect& source_rect,
    int32_t width,
    int32_t height,
    std::vector<uint8_t> bgra_pixels) {
    if (!enabled_ || width <= 0 || height <= 0) {
        return 0;
    }
    const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (bgra_pixels.size() < expected) {
        return 0;
    }
    if (bgra_pixels.size() > expected) {
        bgra_pixels.resize(expected);
    }

    RecentCaptureItem item{};
    item.id = next_id_++;
    item.timestamp_utf8 = std::move(timestamp_utf8);
    item.source_tag_utf8 = std::move(source_tag_utf8);
    item.source_rect = source_rect;
    item.width = width;
    item.height = height;
    item.bgra_pixels = std::move(bgra_pixels);

    total_bytes_ += item.PixelBytes();
    items_.insert(items_.begin(), std::move(item));
    EnforceBudgets();
    return items_.empty() ? 0 : items_.front().id;
}

bool RecentCaptureStore::UpdatePixelsById(
    uint32_t id,
    int32_t width,
    int32_t height,
    std::vector<uint8_t> bgra_pixels) noexcept {
    if (id == 0 || width <= 0 || height <= 0) {
        return false;
    }
    const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    if (bgra_pixels.size() < expected) {
        return false;
    }
    if (bgra_pixels.size() > expected) {
        bgra_pixels.resize(expected);
    }

    const auto it = std::find_if(
        items_.begin(),
        items_.end(),
        [id](const RecentCaptureItem& item) { return item.id == id; });
    if (it == items_.end()) {
        return false;
    }
    const size_t old_bytes = it->PixelBytes();
    total_bytes_ = (total_bytes_ >= old_bytes) ? (total_bytes_ - old_bytes) : 0u;
    it->width = width;
    it->height = height;
    it->bgra_pixels = std::move(bgra_pixels);
    total_bytes_ += it->PixelBytes();
    EnforceBudgets();
    return true;
}

bool RecentCaptureStore::RemoveById(uint32_t id) noexcept {
    const auto it = std::find_if(
        items_.begin(),
        items_.end(),
        [id](const RecentCaptureItem& item) { return item.id == id; });
    if (it == items_.end()) {
        return false;
    }
    total_bytes_ = (total_bytes_ >= it->PixelBytes()) ? (total_bytes_ - it->PixelBytes()) : 0u;
    items_.erase(it);
    if (items_.empty()) {
        std::vector<RecentCaptureItem>().swap(items_);
    }
    return true;
}

void RecentCaptureStore::Clear() noexcept {
    std::vector<RecentCaptureItem>().swap(items_);
    total_bytes_ = 0;
}

const RecentCaptureItem* RecentCaptureStore::Latest() const noexcept {
    return items_.empty() ? nullptr : &items_.front();
}

const RecentCaptureItem* RecentCaptureStore::FindById(uint32_t id) const noexcept {
    for (const auto& item : items_) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

void RecentCaptureStore::EnforceBudgets() noexcept {
    // Always keep at least the single newest item so even a 4K screenshot is recoverable,
    // while evicting older entries whenever item count or byte budget is exceeded.
    while (items_.size() > max_items_ || (items_.size() > 1u && total_bytes_ > max_total_bytes_)) {
        const size_t back_bytes = items_.back().PixelBytes();
        total_bytes_ = (total_bytes_ >= back_bytes) ? (total_bytes_ - back_bytes) : 0u;
        items_.pop_back();
    }
}

}  // namespace livepin
