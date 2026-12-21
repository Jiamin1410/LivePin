#include "livepin/core/dpi_geometry.h"

#include <vector>

#include "test_harness.h"

namespace {

void TestScalarDpiConversions() {
    LP_EXPECT_NEAR(livepin::DpiScaleFactor(0), 1.0f, 1e-6f);
    LP_EXPECT_NEAR(livepin::DpiScaleFactor(96), 1.0f, 1e-6f);
    LP_EXPECT_NEAR(livepin::DpiScaleFactor(144), 1.5f, 1e-6f);
    LP_EXPECT_NEAR(livepin::DpiScaleFactor(192), 2.0f, 1e-6f);

    // 150% DPI (144)
    LP_EXPECT_NEAR(livepin::PhysicalToLogicalCoord(300, 144), 200.0f, 1e-5f);
    LP_EXPECT_EQ(livepin::LogicalToPhysicalCoord(200.0f, 144), 300);

    // Symmetric rounding on negative coordinates (left/top secondary monitors)
    LP_EXPECT_NEAR(livepin::PhysicalToLogicalCoord(-1920, 96), -1920.0f, 1e-5f);
    LP_EXPECT_EQ(livepin::LogicalToPhysicalCoord(-1280.0f, 144), -1920);
}

void TestMixedDpiMultiMonitorTopology() {
    // Realistic 3-monitor mixed-DPI layout:
    // [0] Left secondary: 1920x1080 @ (-1920, 0), 96 DPI (100%)
    // [1] Primary center: 2880x1800 @ (0, 0), 144 DPI (150%)
    // [2] Right 4K:       3840x2160 @ (2880, -360), 192 DPI (200%)
    std::vector<livepin::MonitorDescriptor> monitors(3);
    monitors[0] = livepin::MonitorDescriptor{
        livepin::PhysicalRect{-1920, 0, 1920, 1080},
        livepin::PhysicalRect{-1920, 0, 1920, 1040},
        96, 96, false};
    monitors[1] = livepin::MonitorDescriptor{
        livepin::PhysicalRect{0, 0, 2880, 1800},
        livepin::PhysicalRect{0, 0, 2880, 1728},
        144, 144, true};
    monitors[2] = livepin::MonitorDescriptor{
        livepin::PhysicalRect{2880, -360, 3840, 2160},
        livepin::PhysicalRect{2880, -360, 3840, 2080},
        192, 192, false};

    const auto virtual_bounds = livepin::ComputeVirtualDesktopBounds(monitors.data(), monitors.size());
    LP_EXPECT_EQ(virtual_bounds, (livepin::PhysicalRect{-1920, -360, 8640, 2160}));

    // Zero-drift physical <-> monitor-local logical round-trip on right 200% monitor
    const livepin::PhysicalRect target_on_right{3080, 40, 800, 600};
    const auto local_dip = livepin::PhysicalToMonitorLocalLogicalRect(target_on_right, monitors[2]);
    LP_EXPECT_NEAR(local_dip.x, 100.0f, 1e-5f);
    LP_EXPECT_NEAR(local_dip.y, 200.0f, 1e-5f);
    LP_EXPECT_NEAR(local_dip.width, 400.0f, 1e-5f);
    LP_EXPECT_NEAR(local_dip.height, 300.0f, 1e-5f);

    const auto roundtrip_px = livepin::MonitorLocalLogicalToPhysicalRect(local_dip, monitors[2]);
    LP_EXPECT_EQ(roundtrip_px, target_on_right);

    // Point & cross-boundary rect hit-testing
    LP_EXPECT_EQ(livepin::FindMonitorIndexForPoint({-500, 500}, monitors.data(), monitors.size()), 0);
    LP_EXPECT_EQ(livepin::FindMonitorIndexForPoint({100, 100}, monitors.data(), monitors.size()), 1);
    LP_EXPECT_EQ(livepin::FindMonitorIndexForPoint({4000, -100}, monitors.data(), monitors.size()), 2);
    // Off-screen point falls back to nearest monitor (left monitor 0)
    LP_EXPECT_EQ(livepin::FindMonitorIndexForPoint({-2500, 200}, monitors.data(), monitors.size()), 0);

    // Straddling boundary (-100..+300): 100px on monitor 0, 300px on monitor 1 -> picks monitor 1
    const livepin::PhysicalRect straddle{-100, 100, 400, 300};
    LP_EXPECT_EQ(livepin::FindMonitorIndexForRect(straddle, monitors.data(), monitors.size()), 1);
}

void TestRectOperationsAndEdgeSnapping() {
    // Drag from bottom-right to top-left normalizes cleanly
    const auto norm = livepin::NormalizeRectFromPoints({500, 400}, {100, 150});
    LP_EXPECT_EQ(norm, (livepin::PhysicalRect{100, 150, 400, 250}));

    // Intersection & clamping
    const livepin::PhysicalRect a{0, 0, 200, 200};
    const livepin::PhysicalRect b{150, 120, 200, 200};
    LP_EXPECT_EQ(livepin::IntersectRects(a, b), (livepin::PhysicalRect{150, 120, 50, 80}));

    const livepin::PhysicalRect disjoint{500, 500, 50, 50};
    LP_EXPECT_TRUE(livepin::IntersectRects(a, disjoint).IsEmpty());

    const auto clamped = livepin::ClampRectToBounds({-30, 950, 300, 200}, {0, 0, 1920, 1080});
    LP_EXPECT_EQ(clamped, (livepin::PhysicalRect{0, 880, 300, 200}));

    // PiP edge magnetic snapping within 12px threshold
    const livepin::PhysicalRect work_area{0, 0, 1920, 1040};
    const auto snapped = livepin::SnapRectToWorkAreaEdges({8, 1040 - 200 - 10, 320, 200}, work_area, 12);
    LP_EXPECT_EQ(snapped, (livepin::PhysicalRect{0, 840, 320, 200}));

    // Outside threshold stays untouched
    const auto unsnapped = livepin::SnapRectToWorkAreaEdges({25, 40, 320, 200}, work_area, 12);
    LP_EXPECT_EQ(unsnapped, (livepin::PhysicalRect{25, 40, 320, 200}));
}

}  // namespace

int main() {
    TestScalarDpiConversions();
    TestMixedDpiMultiMonitorTopology();
    TestRectOperationsAndEdgeSnapping();
    return livepin_test::FinalizeSuite("test_dpi_geometry");
}
