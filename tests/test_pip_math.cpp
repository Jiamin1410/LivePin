#include "livepin/core/pip_math.h"

#include "test_harness.h"

namespace {

void TestShadowCompensatedNormalizedDwmCrop() {
    // Windows 10/11 window with 7px left/right/bottom invisible DWM resize shadow:
    // Visible frame = (100, 100, 800, 600), Full GetWindowRect = (93, 100, 814, 607).
    const livepin::PhysicalRect full_win{93, 100, 814, 607};
    const livepin::PhysicalRect user_sel{100, 100, 800, 600};

    const auto norm = livepin::ComputeNormalizedWindowCrop(user_sel, full_win);
    const auto dwm_src = livepin::ResolveDwmSourceRectFromNormalized(norm, {814, 607});

    // Must offset left by exactly +7px so invisible shadow is excluded!
    LP_EXPECT_EQ(dwm_src, (livepin::PhysicalRect{7, 0, 800, 600}));

    // When target window resizes 2x (1628 x 1214), crop tracks proportionally!
    const auto resized_src = livepin::ResolveDwmSourceRectFromNormalized(norm, {1628, 1214});
    LP_EXPECT_EQ(resized_src, (livepin::PhysicalRect{14, 0, 1600, 1200}));
}

void TestProportionalWheelZoomAndAspectLock() {
    const livepin::PhysicalRect work_area{0, 0, 2560, 1600};
    const livepin::PhysicalSize base_sz{400, 200};  // 2:1 aspect ratio
    livepin::PhysicalRect cur{500, 400, 400, 200};  // center = (700, 500)
    float scale = 1.0f;

    // Zoom in +5 notches (+50% -> 1.5x = 600x300, still centered at 700, 500 -> x=400, y=350)
    cur = livepin::ComputeZoomedPipBounds(cur, base_sz, scale, 5, work_area, &scale);
    LP_EXPECT_NEAR(scale, 1.5f, 1e-5f);
    LP_EXPECT_EQ(cur, (livepin::PhysicalRect{400, 350, 600, 300}));

    // Clamp at 400% max zoom (+50 notches -> 4.0x = 1600x800)
    cur = livepin::ComputeZoomedPipBounds(cur, base_sz, scale, 50, work_area, &scale);
    LP_EXPECT_NEAR(scale, 4.0f, 1e-5f);
    LP_EXPECT_EQ(cur.width, 1600);
    LP_EXPECT_EQ(cur.height, 800);

    // Clamp at 25% min zoom (-100 notches -> 0.25x = 100x50)
    cur = livepin::ComputeZoomedPipBounds(cur, base_sz, scale, -100, work_area, &scale);
    LP_EXPECT_NEAR(scale, 0.25f, 1e-5f);
    LP_EXPECT_EQ(cur.width, 100);
    LP_EXPECT_EQ(cur.height, 50);

    // Large capture (1305x895) zoomed to 4.0x (5220x3580) & independent axis clamping
    const livepin::PhysicalSize huge_base{1309, 899};
    livepin::PhysicalRect huge_cur{1200, 400, 1309, 899};
    float huge_scale = 1.0f;
    // Zoom to 1.8x: width=2356 (<=2560, still clamped horizontally), height=1618 (>1600)
    huge_cur = livepin::ComputeZoomedPipBounds(huge_cur, huge_base, huge_scale, 8, work_area, &huge_scale);
    LP_EXPECT_NEAR(huge_scale, 1.8f, 1e-5f);
    LP_EXPECT_TRUE(huge_cur.x >= work_area.x);
    LP_EXPECT_TRUE(huge_cur.Right() <= work_area.Right());
    // Zoom all the way to 4.0x max scale and verify extra notches become strict no-op
    huge_cur = livepin::ComputeZoomedPipBounds(huge_cur, huge_base, huge_scale, 30, work_area, &huge_scale);
    LP_EXPECT_NEAR(huge_scale, 4.0f, 1e-5f);
    const livepin::PhysicalRect clamped_huge =
        livepin::ComputeZoomedPipBounds(huge_cur, huge_base, huge_scale, 5, work_area, &huge_scale);
    LP_EXPECT_EQ(clamped_huge, huge_cur);
}

void TestOpacitySteppingAndInitialPlacement() {
    LP_EXPECT_EQ(livepin::StepPipOpacityPercent(100, 2), 100);
    LP_EXPECT_EQ(livepin::StepPipOpacityPercent(100, -3), 76);
    LP_EXPECT_EQ(livepin::StepPipOpacityPercent(20, -5), 15);

    LP_EXPECT_EQ(livepin::OpacityPercentToAlphaByte(100), static_cast<uint8_t>(255));
    LP_EXPECT_EQ(livepin::OpacityPercentToAlphaByte(15), static_cast<uint8_t>(38));

    const auto mid_rc = livepin::ComputeInitialPipWindowBounds(
        {100, 100, 300, 200},
        {0, 0, 2560, 1560},
        2);
    LP_EXPECT_EQ(mid_rc, (livepin::PhysicalRect{114, 114, 304, 204}));

    const auto init_rc = livepin::ComputeInitialPipWindowBounds(
        {2400, 1500, 300, 200},
        {0, 0, 2560, 1560},
        2);
    LP_EXPECT_EQ(init_rc, (livepin::PhysicalRect{2256, 1356, 304, 204}));
}

}  // namespace

int main() {
    TestShadowCompensatedNormalizedDwmCrop();
    TestProportionalWheelZoomAndAspectLock();
    TestOpacitySteppingAndInitialPlacement();
    return livepin_test::FinalizeSuite("test_pip_math");
}
