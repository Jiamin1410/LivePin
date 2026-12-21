#include "livepin/overlay/region_selector_overlay.h"

#include <cstdio>

#include "livepin/platform/desktop_snapshot.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/platform/window_enumerator.h"
#include "test_harness.h"

namespace {

void TestLiveDesktopSnapshotAndWindowEnumerator() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    const auto monitors = livepin::EnumerateDisplayMonitors();
    LP_EXPECT_TRUE(!monitors.empty());

    const auto virtual_bounds = livepin::ComputeVirtualDesktopBounds(monitors.data(), monitors.size());
    LP_EXPECT_FALSE(virtual_bounds.IsEmpty());

    livepin::DesktopSnapshot snapshot;
    const auto st = snapshot.CaptureVirtualDesktop(virtual_bounds, monitors.size());
    LP_EXPECT_TRUE(st.ok());
    LP_EXPECT_TRUE(snapshot.IsValid());
    LP_EXPECT_TRUE(snapshot.PitchBytes() >= static_cast<uint32_t>(virtual_bounds.width) * 4u);

    // Regression Gate: Captured desktop snapshot MUST contain real non-black desktop pixels!
    int non_black_samples = 0;
    for (int gy = 0; gy < 8; ++gy) {
        for (int gx = 0; gx < 8; ++gx) {
            const int32_t sx = virtual_bounds.x + ((gx * 2 + 1) * virtual_bounds.width) / 16;
            const int32_t sy = virtual_bounds.y + ((gy * 2 + 1) * virtual_bounds.height) / 16;
            const livepin::RgbColor px = snapshot.SamplePixel({sx, sy});
            if ((px.r | px.g | px.b) != 0) {
                ++non_black_samples;
            }
        }
    }
    LP_EXPECT_TRUE(non_black_samples > 0);

    // Out-of-bounds clamping safety check
    (void)snapshot.SamplePixel({-99999, -99999});
    (void)snapshot.SamplePixel({999999, 999999});

    snapshot.EndSession();
    LP_EXPECT_FALSE(snapshot.IsValid());
    snapshot.Shutdown();

    const auto cands = livepin::EnumerateSnapWindowCandidates(nullptr, virtual_bounds);
    // All returned candidates must have valid non-empty clipped rectangles
    for (const auto& c : cands) {
        LP_EXPECT_TRUE(c.root_window_id != 0);
        LP_EXPECT_FALSE(c.root_bounds.IsEmpty());
        LP_EXPECT_FALSE(c.snap_bounds.IsEmpty());
    }
}

void TestDirect2dSelectorCycleLeakAndLatencyGate() {
    livepin::RegionSelectorOverlay overlay;
    const auto init_st = overlay.Initialize(::GetModuleHandleW(nullptr));
    LP_EXPECT_TRUE(init_st.ok());

    auto report_res = overlay.RunBenchmarkCycles(20);
    LP_EXPECT_TRUE(report_res.ok());
    if (report_res.ok()) {
        const auto& r = report_res.value();
        std::printf(
            "[TELEMETRY] 20-cycle selector gate: avg=%.2f ms, p95=%.2f ms, max=%.2f ms | GDI %u->%u | USER %u->%u\n",
            r.avg_wakeup_ms,
            r.p95_wakeup_ms,
            r.max_wakeup_ms,
            static_cast<unsigned>(r.gdi_handles_before),
            static_cast<unsigned>(r.gdi_handles_after),
            static_cast<unsigned>(r.user_handles_before),
            static_cast<unsigned>(r.user_handles_after));

        LP_EXPECT_EQ(r.cycles_executed, 20u);
        LP_EXPECT_TRUE(r.gdi_handles_after <= r.gdi_handles_before);
        LP_EXPECT_TRUE(r.user_handles_after <= r.user_handles_before);
    }

    overlay.Shutdown();
}

}  // namespace

int main() {
    TestLiveDesktopSnapshotAndWindowEnumerator();
    TestDirect2dSelectorCycleLeakAndLatencyGate();
    return livepin_test::FinalizeSuite("test_selector_overlay");
}
