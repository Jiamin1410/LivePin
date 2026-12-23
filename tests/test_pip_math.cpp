#include "livepin/core/pip_math.h"

#include <vector>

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

void TestRegionWatchPixelDiffAndDetector() {
    const int32_t w = 64, h = 64;
    std::vector<uint8_t> a(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 40u);
    std::vector<uint8_t> b = a;

    // Identical frames -> 0.0
    LP_EXPECT_NEAR(livepin::ComputeBgraRegionChangeRatio(a.data(), b.data(), w, h, w * 4), 0.0, 1e-6);

    // Subtle noise below threshold (delta = 5 <= 18) -> 0.0
    for (size_t i = 0; i < b.size(); i += 4u) b[i + 2] = 45u;
    LP_EXPECT_NEAR(livepin::ComputeBgraRegionChangeRatio(a.data(), b.data(), w, h, w * 4), 0.0, 1e-6);

    // Paint top-left quadrant (25% area) bright white -> ~0.25
    b = a;
    for (int32_t y = 0; y < 32; ++y) {
        for (int32_t x = 0; x < 32; ++x) {
            uint8_t* p = &b[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u];
            p[0] = 240u; p[1] = 240u; p[2] = 240u;
        }
    }
    const double ratio = livepin::ComputeBgraRegionChangeRatio(a.data(), b.data(), w, h, w * 4);
    LP_EXPECT_NEAR(ratio, 0.25, 0.01);

    // Mode 1: On Change with 5000ms cooldown
    livepin::RegionWatchDetector det;
    det.Configure(livepin::PipWatchMode::kAlertOnChange, 0.02, 5000, 3000);
    LP_EXPECT_EQ(det.OnFrameDiff(0.005, 1000), livepin::RegionWatchEvent::kNone);
    LP_EXPECT_EQ(det.OnFrameDiff(0.10, 2000), livepin::RegionWatchEvent::kChanged);
    // Cooldown suppresses immediate repeat
    LP_EXPECT_EQ(det.OnFrameDiff(0.12, 4000), livepin::RegionWatchEvent::kNone);
    // After 5000ms cooldown, fires again
    LP_EXPECT_EQ(det.OnFrameDiff(0.08, 7000), livepin::RegionWatchEvent::kChanged);

    // Mode 2: On Idle (build/download finished after 3000ms of quiet following activity)
    det.Configure(livepin::PipWatchMode::kAlertOnIdle, 0.02, 5000, 3000);
    // Initially quiet -> never fires before seeing activity
    LP_EXPECT_EQ(det.OnFrameDiff(0.0, 1000), livepin::RegionWatchEvent::kNone);
    LP_EXPECT_EQ(det.OnFrameDiff(0.0, 5000), livepin::RegionWatchEvent::kNone);
    // Activity observed at t=6000 and t=7000
    LP_EXPECT_EQ(det.OnFrameDiff(0.15, 6000), livepin::RegionWatchEvent::kNone);
    LP_EXPECT_EQ(det.OnFrameDiff(0.20, 7000), livepin::RegionWatchEvent::kNone);
    // Still quiet at t=9000 (< 3000ms since 7000)
    LP_EXPECT_EQ(det.OnFrameDiff(0.0, 9000), livepin::RegionWatchEvent::kNone);
    // Quiet at t=10000 (>= 3000ms since 7000) -> fires kBecameIdle once!
    LP_EXPECT_EQ(det.OnFrameDiff(0.0, 10000), livepin::RegionWatchEvent::kBecameIdle);
    // Remains quiet at t=15000 -> does NOT spam again until new activity occurs
    LP_EXPECT_EQ(det.OnFrameDiff(0.0, 15000), livepin::RegionWatchEvent::kNone);
}

void TestDownsampleBgraSubRect() {
    // 640x480 source with a distinct bright 200x100 sub-region at (100, 120)
    const int32_t W = 640, H = 480;
    std::vector<uint8_t> src(static_cast<size_t>(W) * static_cast<size_t>(H) * 4u, 20u);
    for (int32_t y = 120; y < 220; ++y) {
        for (int32_t x = 100; x < 300; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 4u];
            p[0] = 50u;
            p[1] = 180u;
            p[2] = 220u;
            p[3] = 0u;  // alpha intentionally 0 in source to verify output normalizes alpha=255
        }
    }

    int32_t sw = 0, sh = 0;
    std::vector<uint8_t> sample;
    livepin::DownsampleBgraSubRect(
        src.data(), W, H, W * 4,
        livepin::PhysicalRect{100, 120, 200, 100},
        128, &sw, &sh, &sample);
    LP_EXPECT_EQ(sw, 128);
    LP_EXPECT_EQ(sh, 64);
    LP_EXPECT_EQ(sample.size(), static_cast<size_t>(128u * 64u * 4u));
    // Sampled pixels match crop interior RGB(220, 180, 50) with normalized alpha=255
    LP_EXPECT_EQ(sample[0], static_cast<uint8_t>(50));
    LP_EXPECT_EQ(sample[1], static_cast<uint8_t>(180));
    LP_EXPECT_EQ(sample[2], static_cast<uint8_t>(220));
    LP_EXPECT_EQ(sample[3], static_cast<uint8_t>(255));

    // Mutate half of the cropped region and verify change ratio on downsampled grid is ~0.5
    for (int32_t y = 120; y < 220; ++y) {
        for (int32_t x = 100; x < 200; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 4u];
            p[0] = 10u; p[1] = 10u; p[2] = 10u;
        }
    }
    int32_t sw2 = 0, sh2 = 0;
    std::vector<uint8_t> sample2;
    livepin::DownsampleBgraSubRect(
        src.data(), W, H, W * 4,
        livepin::PhysicalRect{100, 120, 200, 100},
        128, &sw2, &sh2, &sample2);
    LP_EXPECT_EQ(sw2, sw);
    LP_EXPECT_EQ(sh2, sh);
    const double diff = livepin::ComputeBgraRegionChangeRatio(
        sample.data(), sample2.data(), sw, sh, sw * 4);
    LP_EXPECT_NEAR(diff, 0.5, 0.02);

    // Small crop (<= max_dim) stays 1:1 without upscaling
    livepin::DownsampleBgraSubRect(
        src.data(), W, H, W * 4,
        livepin::PhysicalRect{10, 10, 40, 30},
        128, &sw, &sh, &sample);
    LP_EXPECT_EQ(sw, 40);
    LP_EXPECT_EQ(sh, 30);

    // Invalid / out-of-bounds crop clears outputs safely
    livepin::DownsampleBgraSubRect(
        src.data(), W, H, W * 4,
        livepin::PhysicalRect{900, 900, 50, 50},
        128, &sw, &sh, &sample);
    LP_EXPECT_EQ(sw, 0);
    LP_EXPECT_EQ(sh, 0);
    LP_EXPECT_TRUE(sample.empty());
}

void TestNonOverlappingFallbackPlacement() {
    const livepin::PhysicalRect work{0, 0, 1920, 1040};

    // 1. Mid-screen source -> places cleanly to the right with 16px gap, zero overlap
    const livepin::PhysicalRect src_mid{200, 200, 400, 300};
    const livepin::PhysicalRect cur_mid{214, 214, 404, 304};
    const auto placed_right = livepin::ComputeNonOverlappingPipBounds(src_mid, cur_mid, work, 16);
    LP_EXPECT_TRUE(livepin::IntersectRects(placed_right, src_mid).IsEmpty());
    LP_EXPECT_EQ(placed_right, (livepin::PhysicalRect{616, 200, 404, 304}));

    // 2. Source near right edge -> flips cleanly to the left
    const livepin::PhysicalRect src_right{1450, 200, 400, 300};
    const livepin::PhysicalRect cur_right{1464, 214, 404, 304};
    const auto placed_left = livepin::ComputeNonOverlappingPipBounds(src_right, cur_right, work, 16);
    LP_EXPECT_TRUE(livepin::IntersectRects(placed_left, src_right).IsEmpty());
    LP_EXPECT_EQ(placed_left, (livepin::PhysicalRect{1030, 200, 404, 304}));

    // 3. Wide source blocking left/right -> flips below
    const livepin::PhysicalRect src_wide{100, 100, 1700, 300};
    const livepin::PhysicalRect cur_wide{114, 114, 1704, 304};
    const auto placed_below = livepin::ComputeNonOverlappingPipBounds(src_wide, cur_wide, work, 16);
    LP_EXPECT_TRUE(livepin::IntersectRects(placed_below, src_wide).IsEmpty());
    LP_EXPECT_EQ(placed_below.y, 416);

    // 4. Huge source leaving no non-overlapping room -> returns current bounds unchanged
    const livepin::PhysicalRect src_huge{100, 100, 1600, 800};
    const livepin::PhysicalRect cur_huge{114, 114, 1604, 804};
    const auto unchanged = livepin::ComputeNonOverlappingPipBounds(src_huge, cur_huge, work, 16);
    LP_EXPECT_EQ(unchanged, cur_huge);
}

void TestDetectSelfBorderInCapturedFrame() {
    const int32_t W = 200;
    const int32_t H = 160;
    const livepin::PhysicalRect src_rc{100, 100, W, H};
    const livepin::PhysicalRect pip_rc{114, 114, W + 4, H + 4};  // +14px offset like initial spawn
    constexpr uint32_t kOuterRgb = 0x0F172Au;
    constexpr uint32_t kInnerRgb = 0x3B82F6u;

    auto set_px = [W](std::vector<uint8_t>& buf, int32_t x, int32_t y, uint8_t r, uint8_t g, uint8_t b) {
        uint8_t* p = &buf[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 4u];
        p[0] = b;
        p[1] = g;
        p[2] = r;
        p[3] = 255u;
    };

    std::vector<uint8_t> clean(static_cast<size_t>(W) * static_cast<size_t>(H) * 4u, 235u);
    for (size_t i = 3; i < clean.size(); i += 4u) clean[i] = 255u;

    // 1. Clean capture (WDA_EXCLUDEFROMCAPTURE worked) -> false
    LP_EXPECT_FALSE(livepin::DetectSelfBorderInCapturedFrame(
        clean.data(), W, H, src_rc, pip_rc, kOuterRgb, kInnerRgb, clean.data(), 255));

    // 2. Self-captured opaque PiP top & left 2px border at (+14, +14) -> true
    std::vector<uint8_t> leaked = clean;
    for (int32_t x = 14; x < W; ++x) {
        set_px(leaked, x, 14, 15, 23, 42);
        set_px(leaked, x, 15, 59, 130, 246);
    }
    LP_EXPECT_TRUE(livepin::DetectSelfBorderInCapturedFrame(
        leaked.data(), W, H, src_rc, pip_rc, kOuterRgb, kInnerRgb, clean.data(), 255));

    // 3. Same border ALREADY present in pre-show baseline -> false (no false positive!)
    LP_EXPECT_FALSE(livepin::DetectSelfBorderInCapturedFrame(
        leaked.data(), W, H, src_rc, pip_rc, kOuterRgb, kInnerRgb, leaked.data(), 255));

    // 4. Translucent (70% opacity -> alpha=179) self-captured border -> true
    const uint8_t alpha = livepin::OpacityPercentToAlphaByte(70);
    std::vector<uint8_t> translucent = clean;
    auto blend = [alpha](uint8_t fg, uint8_t bg) -> uint8_t {
        return static_cast<uint8_t>((static_cast<int32_t>(fg) * alpha +
                                     static_cast<int32_t>(bg) * (255 - alpha) + 127) / 255);
    };
    for (int32_t x = 14; x < W; ++x) {
        set_px(translucent, x, 14, blend(15, 235), blend(23, 235), blend(42, 235));
        set_px(translucent, x, 15, blend(59, 235), blend(130, 235), blend(246, 235));
    }
    LP_EXPECT_TRUE(livepin::DetectSelfBorderInCapturedFrame(
        translucent.data(), W, H, src_rc, pip_rc, kOuterRgb, kInnerRgb, clean.data(), alpha));

    // 5. Non-overlapping PiP window -> false
    const livepin::PhysicalRect non_overlap{400, 100, W + 4, H + 4};
    LP_EXPECT_FALSE(livepin::DetectSelfBorderInCapturedFrame(
        leaked.data(), W, H, src_rc, non_overlap, kOuterRgb, kInnerRgb, clean.data(), 255));
}

}  // namespace

int main() {
    TestShadowCompensatedNormalizedDwmCrop();
    TestProportionalWheelZoomAndAspectLock();
    TestOpacitySteppingAndInitialPlacement();
    TestRegionWatchPixelDiffAndDetector();
    TestDownsampleBgraSubRect();
    TestNonOverlappingFallbackPlacement();
    TestDetectSelfBorderInCapturedFrame();
    return livepin_test::FinalizeSuite("test_pip_math");
}
