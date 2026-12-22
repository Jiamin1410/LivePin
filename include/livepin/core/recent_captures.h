#ifndef LIVEPIN_CORE_RECENT_CAPTURES_H_
#define LIVEPIN_CORE_RECENT_CAPTURES_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"

namespace livepin {

struct RecentCaptureItem {
    uint32_t id = 0;
    std::string timestamp_utf8;   // e.g. "19:42:08"
    std::string source_tag_utf8;  // e.g. "框选复制" / "贴纸" / "画中画"
    PhysicalRect source_rect;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> bgra_pixels;  // top-down width * height * 4

    size_t PixelBytes() const noexcept { return bgra_pixels.size(); }
};

// Pure in-memory FIFO/LRU screenshot buffer (never touches disk).
// Enforces both max_items (default 10) and max_total_bytes (default 32 MiB).
// Keeps 0 bytes allocated when empty or disabled.
class RecentCaptureStore {
public:
    static constexpr size_t kDefaultMaxItems = 10u;
    static constexpr size_t kDefaultMaxTotalBytes = 32u * 1024u * 1024u;

    explicit RecentCaptureStore(
        size_t max_items = kDefaultMaxItems,
        size_t max_total_bytes = kDefaultMaxTotalBytes) noexcept;

    void SetEnabled(bool enabled) noexcept;
    bool IsEnabled() const noexcept { return enabled_; }

    // Stores a new capture (newest at front). Returns assigned id, or 0 if disabled/invalid.
    uint32_t Push(
        std::string timestamp_utf8,
        std::string source_tag_utf8,
        const PhysicalRect& source_rect,
        int32_t width,
        int32_t height,
        std::vector<uint8_t> bgra_pixels);

    bool UpdatePixelsById(
        uint32_t id,
        int32_t width,
        int32_t height,
        std::vector<uint8_t> bgra_pixels) noexcept;
    bool RemoveById(uint32_t id) noexcept;
    void Clear() noexcept;

    const RecentCaptureItem* Latest() const noexcept;
    const RecentCaptureItem* FindById(uint32_t id) const noexcept;
    const std::vector<RecentCaptureItem>& Items() const noexcept { return items_; }

    size_t Count() const noexcept { return items_.size(); }
    bool Empty() const noexcept { return items_.empty(); }
    size_t TotalBytes() const noexcept { return total_bytes_; }
    size_t MaxItems() const noexcept { return max_items_; }
    size_t MaxTotalBytes() const noexcept { return max_total_bytes_; }

private:
    void EnforceBudgets() noexcept;

    size_t max_items_ = kDefaultMaxItems;
    size_t max_total_bytes_ = kDefaultMaxTotalBytes;
    bool enabled_ = true;
    uint32_t next_id_ = 1;
    size_t total_bytes_ = 0;
    std::vector<RecentCaptureItem> items_;  // newest first (index 0)
};

}  // namespace livepin

#endif  // LIVEPIN_CORE_RECENT_CAPTURES_H_
