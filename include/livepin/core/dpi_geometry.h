#ifndef LIVEPIN_CORE_DPI_GEOMETRY_H_
#define LIVEPIN_CORE_DPI_GEOMETRY_H_

#include <cstddef>
#include <cstdint>

namespace livepin {

constexpr uint32_t kStandardDpi = 96;

struct PhysicalPoint {
    int32_t x = 0;
    int32_t y = 0;

    constexpr bool operator==(const PhysicalPoint& other) const noexcept {
        return x == other.x && y == other.y;
    }
    constexpr bool operator!=(const PhysicalPoint& other) const noexcept {
        return !(*this == other);
    }
};

struct PhysicalSize {
    int32_t width = 0;
    int32_t height = 0;

    constexpr bool IsEmpty() const noexcept {
        return width <= 0 || height <= 0;
    }
};

struct PhysicalRect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;

    constexpr int32_t Left() const noexcept { return x; }
    constexpr int32_t Top() const noexcept { return y; }
    constexpr int32_t Right() const noexcept { return x + width; }
    constexpr int32_t Bottom() const noexcept { return y + height; }

    constexpr bool IsEmpty() const noexcept {
        return width <= 0 || height <= 0;
    }

    constexpr bool Contains(PhysicalPoint pt) const noexcept {
        return !IsEmpty() &&
               pt.x >= x && pt.x < Right() &&
               pt.y >= y && pt.y < Bottom();
    }

    constexpr int64_t Area() const noexcept {
        return IsEmpty() ? 0 : static_cast<int64_t>(width) * static_cast<int64_t>(height);
    }

    constexpr bool operator==(const PhysicalRect& other) const noexcept {
        return x == other.x && y == other.y &&
               width == other.width && height == other.height;
    }
    constexpr bool operator!=(const PhysicalRect& other) const noexcept {
        return !(*this == other);
    }
};

struct LogicalPoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct LogicalSize {
    float width = 0.0f;
    float height = 0.0f;
};

struct LogicalRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    constexpr float Right() const noexcept { return x + width; }
    constexpr float Bottom() const noexcept { return y + height; }
};

struct MonitorDescriptor {
    PhysicalRect bounds;
    PhysicalRect work_area;
    uint32_t dpi_x = kStandardDpi;
    uint32_t dpi_y = kStandardDpi;
    bool is_primary = false;
};

// Returns normalizedDPI / 96.0f (falls back to 1.0f if dpi == 0).
float DpiScaleFactor(uint32_t dpi) noexcept;

// Single-axis coordinate conversions between physical pixels and 96-DPI DIPs.
float PhysicalToLogicalCoord(int32_t physical_px, uint32_t dpi) noexcept;
int32_t LogicalToPhysicalCoord(float logical_dip, uint32_t dpi) noexcept;

// Monitor-relative conversion: converts a global physical rect into monitor-local
// Direct2D logical DIPs (and back) without cross-monitor drift on mixed-DPI setups.
LogicalRect PhysicalToMonitorLocalLogicalRect(
    const PhysicalRect& screen_rect,
    const MonitorDescriptor& monitor) noexcept;

PhysicalRect MonitorLocalLogicalToPhysicalRect(
    const LogicalRect& local_dip_rect,
    const MonitorDescriptor& monitor) noexcept;

// Geometry helpers for region selection, virtual desktop, and PiP window snapping.
PhysicalRect NormalizeRectFromPoints(PhysicalPoint p1, PhysicalPoint p2) noexcept;
PhysicalRect IntersectRects(const PhysicalRect& a, const PhysicalRect& b) noexcept;
PhysicalRect UnionRects(const PhysicalRect& a, const PhysicalRect& b) noexcept;
PhysicalRect ClampRectToBounds(const PhysicalRect& rect, const PhysicalRect& bounds) noexcept;

// Computes virtual desktop bounding box across multiple monitors (supports negative coords).
PhysicalRect ComputeVirtualDesktopBounds(
    const MonitorDescriptor* monitors,
    size_t count) noexcept;

// Returns index of best matching monitor (or -1 if count == 0).
int FindMonitorIndexForPoint(
    PhysicalPoint pt,
    const MonitorDescriptor* monitors,
    size_t count) noexcept;

int FindMonitorIndexForRect(
    const PhysicalRect& rect,
    const MonitorDescriptor* monitors,
    size_t count) noexcept;

// Snaps a floating window rect to monitor work_area edges within threshold_px.
PhysicalRect SnapRectToWorkAreaEdges(
    const PhysicalRect& window_rect,
    const PhysicalRect& work_area,
    int32_t threshold_px) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_CORE_DPI_GEOMETRY_H_
