#include "livepin/core/dpi_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace livepin {
namespace {

int64_t SquaredDistancePointToRect(PhysicalPoint pt, const PhysicalRect& rect) noexcept {
    if (rect.IsEmpty()) {
        return std::numeric_limits<int64_t>::max();
    }
    int64_t dx = 0;
    if (pt.x < rect.Left()) {
        dx = static_cast<int64_t>(rect.Left()) - static_cast<int64_t>(pt.x);
    } else if (pt.x >= rect.Right()) {
        dx = static_cast<int64_t>(pt.x) - static_cast<int64_t>(rect.Right() - 1);
    }

    int64_t dy = 0;
    if (pt.y < rect.Top()) {
        dy = static_cast<int64_t>(rect.Top()) - static_cast<int64_t>(pt.y);
    } else if (pt.y >= rect.Bottom()) {
        dy = static_cast<int64_t>(pt.y) - static_cast<int64_t>(rect.Bottom() - 1);
    }
    return dx * dx + dy * dy;
}

}  // namespace

float DpiScaleFactor(uint32_t dpi) noexcept {
    if (dpi == 0) {
        return 1.0f;
    }
    return static_cast<float>(dpi) / static_cast<float>(kStandardDpi);
}

float PhysicalToLogicalCoord(int32_t physical_px, uint32_t dpi) noexcept {
    const uint32_t effective_dpi = (dpi == 0) ? kStandardDpi : dpi;
    if (effective_dpi == kStandardDpi) {
        return static_cast<float>(physical_px);
    }
    return static_cast<float>(
        static_cast<double>(physical_px) * static_cast<double>(kStandardDpi) /
        static_cast<double>(effective_dpi));
}

int32_t LogicalToPhysicalCoord(float logical_dip, uint32_t dpi) noexcept {
    const uint32_t effective_dpi = (dpi == 0) ? kStandardDpi : dpi;
    const double scaled = static_cast<double>(logical_dip) *
                          static_cast<double>(effective_dpi) /
                          static_cast<double>(kStandardDpi);
    return static_cast<int32_t>(std::lround(scaled));
}

LogicalRect PhysicalToMonitorLocalLogicalRect(
    const PhysicalRect& screen_rect,
    const MonitorDescriptor& monitor) noexcept {
    const int32_t local_left = screen_rect.x - monitor.bounds.x;
    const int32_t local_top = screen_rect.y - monitor.bounds.y;
    const int32_t local_right = screen_rect.Right() - monitor.bounds.x;
    const int32_t local_bottom = screen_rect.Bottom() - monitor.bounds.y;

    const float dip_left = PhysicalToLogicalCoord(local_left, monitor.dpi_x);
    const float dip_top = PhysicalToLogicalCoord(local_top, monitor.dpi_y);
    const float dip_right = PhysicalToLogicalCoord(local_right, monitor.dpi_x);
    const float dip_bottom = PhysicalToLogicalCoord(local_bottom, monitor.dpi_y);

    return LogicalRect{
        dip_left,
        dip_top,
        dip_right - dip_left,
        dip_bottom - dip_top};
}

PhysicalRect MonitorLocalLogicalToPhysicalRect(
    const LogicalRect& local_dip_rect,
    const MonitorDescriptor& monitor) noexcept {
    const int32_t local_left = LogicalToPhysicalCoord(local_dip_rect.x, monitor.dpi_x);
    const int32_t local_top = LogicalToPhysicalCoord(local_dip_rect.y, monitor.dpi_y);
    const int32_t local_right = LogicalToPhysicalCoord(local_dip_rect.Right(), monitor.dpi_x);
    const int32_t local_bottom = LogicalToPhysicalCoord(local_dip_rect.Bottom(), monitor.dpi_y);

    return PhysicalRect{
        monitor.bounds.x + local_left,
        monitor.bounds.y + local_top,
        local_right - local_left,
        local_bottom - local_top};
}

PhysicalRect NormalizeRectFromPoints(PhysicalPoint p1, PhysicalPoint p2) noexcept {
    const int32_t left = std::min(p1.x, p2.x);
    const int32_t top = std::min(p1.y, p2.y);
    const int32_t right = std::max(p1.x, p2.x);
    const int32_t bottom = std::max(p1.y, p2.y);
    return PhysicalRect{left, top, right - left, bottom - top};
}

PhysicalRect IntersectRects(const PhysicalRect& a, const PhysicalRect& b) noexcept {
    if (a.IsEmpty() || b.IsEmpty()) {
        return PhysicalRect{};
    }
    const int32_t left = std::max(a.Left(), b.Left());
    const int32_t top = std::max(a.Top(), b.Top());
    const int32_t right = std::min(a.Right(), b.Right());
    const int32_t bottom = std::min(a.Bottom(), b.Bottom());
    if (right <= left || bottom <= top) {
        return PhysicalRect{};
    }
    return PhysicalRect{left, top, right - left, bottom - top};
}

PhysicalRect UnionRects(const PhysicalRect& a, const PhysicalRect& b) noexcept {
    if (a.IsEmpty()) {
        return b.IsEmpty() ? PhysicalRect{} : b;
    }
    if (b.IsEmpty()) {
        return a;
    }
    const int32_t left = std::min(a.Left(), b.Left());
    const int32_t top = std::min(a.Top(), b.Top());
    const int32_t right = std::max(a.Right(), b.Right());
    const int32_t bottom = std::max(a.Bottom(), b.Bottom());
    return PhysicalRect{left, top, right - left, bottom - top};
}

PhysicalRect ClampRectToBounds(const PhysicalRect& rect, const PhysicalRect& bounds) noexcept {
    if (rect.IsEmpty() || bounds.IsEmpty()) {
        return PhysicalRect{};
    }
    PhysicalRect result = rect;
    if (result.width > bounds.width) {
        result.width = bounds.width;
    }
    if (result.height > bounds.height) {
        result.height = bounds.height;
    }
    if (result.x < bounds.Left()) {
        result.x = bounds.Left();
    } else if (result.Right() > bounds.Right()) {
        result.x = bounds.Right() - result.width;
    }
    if (result.y < bounds.Top()) {
        result.y = bounds.Top();
    } else if (result.Bottom() > bounds.Bottom()) {
        result.y = bounds.Bottom() - result.height;
    }
    return result;
}

PhysicalRect ComputeVirtualDesktopBounds(
    const MonitorDescriptor* monitors,
    size_t count) noexcept {
    if (monitors == nullptr || count == 0) {
        return PhysicalRect{};
    }
    PhysicalRect acc{};
    for (size_t i = 0; i < count; ++i) {
        acc = UnionRects(acc, monitors[i].bounds);
    }
    return acc;
}

int FindMonitorIndexForPoint(
    PhysicalPoint pt,
    const MonitorDescriptor* monitors,
    size_t count) noexcept {
    if (monitors == nullptr || count == 0) {
        return -1;
    }
    for (size_t i = 0; i < count; ++i) {
        if (monitors[i].bounds.Contains(pt)) {
            return static_cast<int>(i);
        }
    }
    int best_idx = 0;
    int64_t best_dist = SquaredDistancePointToRect(pt, monitors[0].bounds);
    for (size_t i = 1; i < count; ++i) {
        const int64_t dist = SquaredDistancePointToRect(pt, monitors[i].bounds);
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = static_cast<int>(i);
        }
    }
    return best_idx;
}

int FindMonitorIndexForRect(
    const PhysicalRect& rect,
    const MonitorDescriptor* monitors,
    size_t count) noexcept {
    if (monitors == nullptr || count == 0) {
        return -1;
    }
    int best_idx = -1;
    int64_t best_area = 0;
    for (size_t i = 0; i < count; ++i) {
        const int64_t area = IntersectRects(rect, monitors[i].bounds).Area();
        if (area > best_area) {
            best_area = area;
            best_idx = static_cast<int>(i);
        }
    }
    if (best_idx >= 0) {
        return best_idx;
    }
    const PhysicalPoint center{
        rect.x + rect.width / 2,
        rect.y + rect.height / 2};
    return FindMonitorIndexForPoint(center, monitors, count);
}

PhysicalRect SnapRectToWorkAreaEdges(
    const PhysicalRect& window_rect,
    const PhysicalRect& work_area,
    int32_t threshold_px) noexcept {
    if (window_rect.IsEmpty() || work_area.IsEmpty() || threshold_px <= 0) {
        return window_rect;
    }
    PhysicalRect snapped = window_rect;

    if (std::abs(snapped.Left() - work_area.Left()) <= threshold_px) {
        snapped.x = work_area.Left();
    } else if (std::abs(snapped.Right() - work_area.Right()) <= threshold_px) {
        snapped.x = work_area.Right() - snapped.width;
    }

    if (std::abs(snapped.Top() - work_area.Top()) <= threshold_px) {
        snapped.y = work_area.Top();
    } else if (std::abs(snapped.Bottom() - work_area.Bottom()) <= threshold_px) {
        snapped.y = work_area.Bottom() - snapped.height;
    }

    return snapped;
}

}  // namespace livepin
