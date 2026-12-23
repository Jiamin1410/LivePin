#include "livepin/core/selector_model.h"

#include <string>
#include <vector>

#include "test_harness.h"

namespace {

void TestColorFormatting() {
    const livepin::RgbColor teal{20, 184, 166};
    LP_EXPECT_EQ(livepin::FormatColorHex(teal), std::string("#14B8A6"));
    LP_EXPECT_EQ(livepin::FormatColorRgbDecimal(teal), std::string("RGB(20, 184, 166)"));

    LP_EXPECT_EQ(livepin::FormatColorHex({0, 15, 255}), std::string("#000FFF"));
    LP_EXPECT_EQ(livepin::FormatColorRgbDecimal({0, 0, 0}), std::string("RGB(0, 0, 0)"));
}

void TestOcclusionAwareZOrderWindowSnapping() {
    // Front-to-back Z-order:
    // Root 100 (0,0 800x600) has child pane 101 (40,80 300x400).
    // Root 200 (50,90 120x120) is smaller than 101, but OCCLUDED behind Root 100!
    // Root 300 (700,200 500x500) is partially visible to the right of Root 100.
    std::vector<livepin::SnapWindowCandidate> cands = {
        {100, 101, {0, 0, 800, 600}, {40, 80, 300, 400}},
        {100, 100, {0, 0, 800, 600}, {0, 0, 800, 600}},
        {200, 200, {50, 90, 120, 120}, {50, 90, 120, 120}},
        {300, 300, {700, 200, 500, 500}, {700, 200, 500, 500}},
    };

    // Inside child 101 AND occluded 200: must pick foreground child 101 (index 0), never 200!
    LP_EXPECT_EQ(livepin::HitTestTopmostSnapWindow({80, 110}, cands.data(), cands.size()), 0);

    // Inside Root 100 chrome outside child 101: must pick Root 100 (index 1)
    LP_EXPECT_EQ(livepin::HitTestTopmostSnapWindow({15, 20}, cands.data(), cands.size()), 1);

    // Outside Root 100, inside exposed right half of Root 300: picks Root 300 (index 3)
    LP_EXPECT_EQ(livepin::HitTestTopmostSnapWindow({950, 350}, cands.data(), cands.size()), 3);

    // Empty desktop space
    LP_EXPECT_EQ(livepin::HitTestTopmostSnapWindow({1600, 900}, cands.data(), cands.size()), -1);
}

void TestEightResizeHandlesAndInvertedDrag() {
    const livepin::PhysicalRect desktop{-1920, 0, 4480, 1600};
    const livepin::PhysicalRect sel{100, 200, 400, 300};  // right=500, bottom=500

    LP_EXPECT_EQ(
        livepin::HitTestSelectionHandles({100, 200}, sel, 4, 4),
        livepin::ResizeHandle::kTopLeft);
    LP_EXPECT_EQ(
        livepin::HitTestSelectionHandles({300, 200}, sel, 4, 4),
        livepin::ResizeHandle::kTop);
    LP_EXPECT_EQ(
        livepin::HitTestSelectionHandles({500, 500}, sel, 4, 4),
        livepin::ResizeHandle::kBottomRight);
    LP_EXPECT_EQ(
        livepin::HitTestSelectionHandles({250, 350}, sel, 4, 4),
        livepin::ResizeHandle::kMoveInterior);
    LP_EXPECT_EQ(
        livepin::HitTestSelectionHandles({20, 20}, sel, 4, 4),
        livepin::ResizeHandle::kNone);

    // Drag TopLeft past BottomRight (+600, +450 -> raw x=700 vs right=500, raw y=650 vs bottom=500)
    const auto flipped = livepin::ApplySelectionDrag(
        sel,
        livepin::ResizeHandle::kTopLeft,
        600,
        450,
        desktop);
    LP_EXPECT_EQ(flipped, (livepin::PhysicalRect{500, 500, 200, 150}));

    // Interior move onto negative-coordinate left secondary monitor
    const auto moved_left = livepin::ApplySelectionDrag(
        sel,
        livepin::ResizeHandle::kMoveInterior,
        -2500,
        -500,
        desktop);
    LP_EXPECT_EQ(moved_left, (livepin::PhysicalRect{-1920, 0, 400, 300}));
}

void TestToolbarAndMagnifierObstacleAvoidance() {
    const livepin::PhysicalRect mon{0, 0, 2560, 1600};

    // 1. Mid-screen selection -> toolbar below selection
    const auto tb_mid = livepin::ComputeFloatingToolbarLayout({400, 300, 600, 400}, mon, 1.5f);
    LP_EXPECT_TRUE(tb_mid.panel_bounds.Top() > 700);
    LP_EXPECT_EQ(
        livepin::HitTestFloatingToolbar(
            {tb_mid.buttons[0].bounds.x + 5, tb_mid.buttons[0].bounds.y + 5},
            tb_mid),
        livepin::SelectorAction::kConfirmLivePip);
    LP_EXPECT_EQ(
        livepin::HitTestFloatingToolbar(
            {tb_mid.buttons[3].bounds.x + 5, tb_mid.buttons[3].bounds.y + 5},
            tb_mid),
        livepin::SelectorAction::kConfirmSaveImage);
    LP_EXPECT_EQ(
        livepin::HitTestFloatingToolbar(
            {tb_mid.buttons[4].bounds.x + 5, tb_mid.buttons[4].bounds.y + 5},
            tb_mid),
        livepin::SelectorAction::kConfirmCopyImage);
    LP_EXPECT_EQ(
        livepin::HitTestFloatingToolbar(
            {tb_mid.buttons[5].bounds.x + 5, tb_mid.buttons[5].bounds.y + 5},
            tb_mid),
        livepin::SelectorAction::kCancel);

    // 2. Bottom-edge selection -> toolbar flips above selection
    const auto tb_bot = livepin::ComputeFloatingToolbarLayout({400, 1200, 600, 392}, mon, 1.5f);
    LP_EXPECT_TRUE(tb_bot.panel_bounds.Bottom() <= 1200);

    // 3. Fullscreen selection -> toolbar docks cleanly inside monitor bottom-right
    const auto tb_full = livepin::ComputeFloatingToolbarLayout(mon, mon, 1.5f);
    LP_EXPECT_TRUE(tb_full.panel_bounds.Left() >= mon.Left());
    LP_EXPECT_TRUE(tb_full.panel_bounds.Right() <= mon.Right());
    LP_EXPECT_TRUE(tb_full.panel_bounds.Bottom() <= mon.Bottom());

    // 4. Magnifier near bottom-right corner flips quadrant to stay inside monitor
    const auto mag = livepin::ComputeMagnifierLayout({2550, 1590}, mon, tb_full.panel_bounds, 1.5f);
    LP_EXPECT_TRUE(mag.panel_bounds.Right() <= mon.Right());
    LP_EXPECT_TRUE(mag.panel_bounds.Bottom() <= mon.Bottom());
}

void TestSelectorStateMachineFlows() {
    const livepin::PhysicalRect desktop{0, 0, 2560, 1600};
    std::vector<livepin::SnapWindowCandidate> cands = {
        {0xABCDULL, 0xABCDULL, {200, 150, 1000, 700}, {200, 150, 1000, 700}},
    };

    // Flow A: Unified prompt (Ctrl+Shift+A) -> click window -> nudge -> click [画中画置顶]
    livepin::SelectorStateMachine sm;
    sm.BeginSession(livepin::SelectorEntryIntent::kUnifiedPrompt, desktop, cands, {400, 300});
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kHoverSnapping);
    LP_EXPECT_EQ(sm.ActiveRect(), (livepin::PhysicalRect{200, 150, 1000, 700}));

    sm.OnLeftButtonDown({400, 300}, 1.0f);
    sm.OnLeftButtonUp({400, 300}, false);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kAdjusting);
    LP_EXPECT_TRUE(sm.ShouldShowToolbar());

    // Arrow nudge +10px right, +5px down
    sm.NudgeSelection(10, 5, false);
    LP_EXPECT_EQ(sm.ActiveRect(), (livepin::PhysicalRect{210, 155, 1000, 700}));

    const auto tb = livepin::ComputeFloatingToolbarLayout(sm.ActiveRect(), desktop, 1.0f);
    const livepin::PhysicalPoint pip_btn_pt{
        tb.buttons[0].bounds.x + 8,
        tb.buttons[0].bounds.y + 8};
    sm.OnLeftButtonDown(pip_btn_pt, 1.0f);
    sm.OnLeftButtonUp(pip_btn_pt, false);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kCompleted);
    LP_EXPECT_EQ(sm.Outcome().action, livepin::SelectorAction::kConfirmLivePip);
    LP_EXPECT_EQ(sm.Outcome().target_window_id, 0xABCDULL);
    LP_EXPECT_EQ(sm.Outcome().window_relative_rect, (livepin::PhysicalRect{10, 5, 990, 695}));

    // Flow B: Direct hotkey (Alt+3 Instant GIF) -> drag region -> instant dispatch on release!
    sm.BeginSession(livepin::SelectorEntryIntent::kDirectInstantGif, desktop, cands, {300, 250});
    sm.OnLeftButtonDown({300, 250}, 1.0f);
    sm.OnMouseMove({700, 550});
    sm.OnLeftButtonUp({700, 550}, false);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kCompleted);
    LP_EXPECT_EQ(sm.Outcome().action, livepin::SelectorAction::kConfirmInstantGif);
    LP_EXPECT_EQ(sm.Outcome().selection_rect, (livepin::PhysicalRect{300, 250, 400, 300}));
    LP_EXPECT_EQ(sm.Outcome().window_relative_rect, (livepin::PhysicalRect{100, 100, 400, 300}));

    // Flow C: Direct Ctrl+C (CopyImage) & Ctrl+S (SaveImage) confirmation from adjusting phase
    sm.BeginSession(livepin::SelectorEntryIntent::kUnifiedPrompt, desktop, cands, {300, 250});
    sm.OnLeftButtonDown({300, 250}, 1.0f);
    sm.OnLeftButtonUp({300, 250}, false);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kAdjusting);
    sm.ConfirmWithAction(livepin::SelectorAction::kConfirmCopyImage);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kCompleted);
    LP_EXPECT_EQ(sm.Outcome().action, livepin::SelectorAction::kConfirmCopyImage);

    sm.BeginSession(livepin::SelectorEntryIntent::kUnifiedPrompt, desktop, cands, {300, 250});
    sm.OnLeftButtonDown({300, 250}, 1.0f);
    sm.OnLeftButtonUp({300, 250}, false);
    const auto tb6 = livepin::ComputeFloatingToolbarLayout(sm.ActiveRect(), desktop, 1.0f);
    LP_EXPECT_EQ(tb6.buttons[3].action, livepin::SelectorAction::kConfirmSaveImage);
    LP_EXPECT_EQ(tb6.buttons[4].action, livepin::SelectorAction::kConfirmCopyImage);
    LP_EXPECT_EQ(tb6.buttons[5].action, livepin::SelectorAction::kCancel);
    sm.ConfirmWithAction(livepin::SelectorAction::kConfirmSaveImage);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kCompleted);
    LP_EXPECT_EQ(sm.Outcome().action, livepin::SelectorAction::kConfirmSaveImage);
}

void TestSelectionRectBestWindowOverlapMatching() {
    // Foreground window 100 sits at top-right corner of background window 200.
    // A dragged selection (100,100 400x400) has center (300,300) barely clipped by 100,
    // while ~70% of the visible selection belongs to 200.
    std::vector<livepin::SnapWindowCandidate> cands = {
        {100, 100, {280, 280, 400, 400}, {280, 280, 400, 400}},
        {200, 200, {50, 50, 500, 500}, {50, 50, 500, 500}},
    };

    const livepin::PhysicalRect sel{100, 100, 400, 400};
    LP_EXPECT_EQ(livepin::FindBestWindowForSelectionRect(sel, cands.data(), cands.size()), 1);

    // Selection completely inside foreground window 100 -> must pick window 100 (index 0)
    const livepin::PhysicalRect sel_fg{300, 300, 150, 150};
    LP_EXPECT_EQ(livepin::FindBestWindowForSelectionRect(sel_fg, cands.data(), cands.size()), 0);

    // Verify SelectorStateMachine binds window 200 on drag release
    livepin::SelectorStateMachine sm;
    sm.BeginSession(livepin::SelectorEntryIntent::kDirectLivePip, {0, 0, 1920, 1080}, cands, {100, 100});
    sm.OnLeftButtonDown({100, 100}, 1.0f);
    sm.OnMouseMove({500, 500});
    sm.OnLeftButtonUp({500, 500}, false);
    LP_EXPECT_EQ(sm.Phase(), livepin::SelectorPhase::kCompleted);
    LP_EXPECT_EQ(sm.Outcome().target_window_id, 200ULL);
}

}  // namespace

int main() {
    TestColorFormatting();
    TestOcclusionAwareZOrderWindowSnapping();
    TestEightResizeHandlesAndInvertedDrag();
    TestToolbarAndMagnifierObstacleAvoidance();
    TestSelectorStateMachineFlows();
    TestSelectionRectBestWindowOverlapMatching();
    return livepin_test::FinalizeSuite("test_selector_model");
}
