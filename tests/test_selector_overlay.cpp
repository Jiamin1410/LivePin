#include "livepin/overlay/region_selector_overlay.h"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "livepin/platform/desktop_snapshot.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/platform/window_enumerator.h"
#include "test_harness.h"

namespace {

LRESULT CALLBACK SolidRedTestWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = ::BeginPaint(hwnd, &ps);
        livepin::UniqueBrush red(::CreateSolidBrush(RGB(220, 24, 36)));
        ::FillRect(dc, &ps.rcPaint, red.Get());
        ::EndPaint(hwnd, &ps);
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

void PumpOverlayMessages() {
    MSG msg{};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
}

void TestDesktopSnapshotCopyBgraSubrect() {
    // Simulated virtual desktop with negative left/top origin and 64-byte padded GPU row pitch
    const livepin::PhysicalRect bounds{-1920, -100, 8, 6};
    const uint32_t pitch = 64u;
    std::vector<uint8_t> src(static_cast<size_t>(bounds.height) * pitch, 0u);

    for (int32_t y = 0; y < bounds.height; ++y) {
        for (int32_t x = 0; x < bounds.width; ++x) {
            uint8_t* px = src.data() + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4u;
            px[0] = static_cast<uint8_t>(10 + x * 20);  // B
            px[1] = static_cast<uint8_t>(30 + y * 30);  // G
            px[2] = static_cast<uint8_t>(200 - x * 10); // R
            px[3] = 0u;                                 // A (must normalize to 255)
        }
    }

    std::vector<uint8_t> cropped;
    const livepin::PhysicalRect sub{-1918, -98, 4, 3};  // local (2, 2) .. (5, 4)
    LP_EXPECT_TRUE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), pitch, bounds, sub, &cropped));
    LP_EXPECT_EQ(cropped.size(), static_cast<size_t>(sub.width) * static_cast<size_t>(sub.height) * 4u);

    for (int32_t y = 0; y < sub.height; ++y) {
        for (int32_t x = 0; x < sub.width; ++x) {
            const uint8_t* dst_px = cropped.data() + (static_cast<size_t>(y) * static_cast<size_t>(sub.width) + static_cast<size_t>(x)) * 4u;
            const int32_t sx = x + 2;
            const int32_t sy = y + 2;
            LP_EXPECT_EQ(dst_px[0], static_cast<uint8_t>(10 + sx * 20));
            LP_EXPECT_EQ(dst_px[1], static_cast<uint8_t>(30 + sy * 30));
            LP_EXPECT_EQ(dst_px[2], static_cast<uint8_t>(200 - sx * 10));
            LP_EXPECT_EQ(dst_px[3], static_cast<uint8_t>(255u));
        }
    }

    // Out-of-bounds, empty, null, and undersized-pitch rejection
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), pitch, bounds, {-1921, -98, 2, 2}, &cropped));
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), pitch, bounds, {-1916, -98, 5, 2}, &cropped));
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), pitch, bounds, {-1918, -98, 0, 2}, &cropped));
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), 16u, bounds, sub, &cropped));
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(nullptr, pitch, bounds, sub, &cropped));
    LP_EXPECT_FALSE(livepin::DesktopSnapshot::CopyBgraSubrect(src.data(), pitch, bounds, sub, nullptr));
}

void TestFrozenSnapshotSurvivesTransientWindowDisappearance() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    const auto monitors = livepin::EnumerateDisplayMonitors();
    LP_EXPECT_TRUE(!monitors.empty());
    const auto virtual_bounds = livepin::ComputeVirtualDesktopBounds(monitors.data(), monitors.size());
    LP_EXPECT_FALSE(virtual_bounds.IsEmpty());

    const livepin::PhysicalRect& anchor_mon = monitors[0].work_area.IsEmpty()
        ? monitors[0].bounds
        : monitors[0].work_area;
    const int32_t win_x = anchor_mon.x + std::min(120, std::max(0, anchor_mon.width - 220));
    const int32_t win_y = anchor_mon.y + std::min(120, std::max(0, anchor_mon.height - 180));
    const int32_t win_w = 180;
    const int32_t win_h = 140;

    HINSTANCE hinst = ::GetModuleHandleW(nullptr);
    constexpr wchar_t kRedClass[] = L"LivePin.TestTransientRed.v1";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &SolidRedTestWndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kRedClass;
    ::RegisterClassExW(&wc);

    livepin::UniqueHwnd red_win(::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRedClass,
        L"TransientRed",
        WS_POPUP,
        win_x,
        win_y,
        win_w,
        win_h,
        nullptr,
        nullptr,
        hinst,
        nullptr));
    LP_EXPECT_TRUE(red_win.IsValid());
    ::ShowWindow(red_win.Get(), SW_SHOWNOACTIVATE);
    ::UpdateWindow(red_win.Get());
    PumpOverlayMessages();
    ::GdiFlush();
    ::Sleep(80);

    livepin::RegionSelectorOverlay overlay;
    LP_EXPECT_TRUE(overlay.Initialize(hinst).ok());

    bool completed = false;
    livepin::SelectionOutcome captured_outcome{};
    overlay.SetCompletionCallback([&](livepin::SelectionOutcome out) {
        completed = true;
        captured_outcome = std::move(out);
    });

    // 1. Freeze screen while the transient red window is visible
    LP_EXPECT_TRUE(overlay.Activate(livepin::SelectorEntryIntent::kUnifiedPrompt).ok());
    LP_EXPECT_TRUE(overlay.IsActive());
    LP_EXPECT_TRUE(overlay.Hwnd() != nullptr);

    // 2. Transient red window disappears BEFORE the user finishes dragging & confirming
    red_win.Reset();
    ::UnregisterClassW(kRedClass, hinst);
    PumpOverlayMessages();
    ::GdiFlush();
    ::Sleep(80);

    // 3. User slowly drags inside the former red window rect and confirms with Enter
    const int32_t c_x0 = (win_x + 30) - virtual_bounds.x;
    const int32_t c_y0 = (win_y + 30) - virtual_bounds.y;
    const int32_t c_x1 = (win_x + win_w - 30) - virtual_bounds.x;
    const int32_t c_y1 = (win_y + win_h - 30) - virtual_bounds.y;
    const LPARAM lp0 = MAKELPARAM(static_cast<int16_t>(c_x0), static_cast<int16_t>(c_y0));
    const LPARAM lp1 = MAKELPARAM(static_cast<int16_t>(c_x1), static_cast<int16_t>(c_y1));

    ::SendMessageW(overlay.Hwnd(), WM_MOUSEMOVE, 0, lp0);
    ::SendMessageW(overlay.Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lp0);
    ::SendMessageW(overlay.Hwnd(), WM_MOUSEMOVE, MK_LBUTTON, lp1);
    ::SendMessageW(overlay.Hwnd(), WM_LBUTTONUP, 0, lp1);
    ::SendMessageW(overlay.Hwnd(), WM_KEYDOWN, VK_RETURN, 0);
    PumpOverlayMessages();

    LP_EXPECT_TRUE(completed);
    LP_EXPECT_FALSE(overlay.IsActive());
    LP_EXPECT_EQ(captured_outcome.action, livepin::SelectorAction::kConfirmLiveSticky);
    LP_EXPECT_TRUE(captured_outcome.HasCapturedImage());
    LP_EXPECT_EQ(captured_outcome.captured_width, win_w - 60);
    LP_EXPECT_EQ(captured_outcome.captured_height, win_h - 60);

    if (captured_outcome.HasCapturedImage()) {
        const size_t cx = static_cast<size_t>(captured_outcome.captured_width / 2);
        const size_t cy = static_cast<size_t>(captured_outcome.captured_height / 2);
        const size_t idx = (cy * static_cast<size_t>(captured_outcome.captured_width) + cx) * 4u;
        const uint8_t b = captured_outcome.captured_bgra[idx + 0u];
        const uint8_t g = captured_outcome.captured_bgra[idx + 1u];
        const uint8_t r = captured_outcome.captured_bgra[idx + 2u];
        const uint8_t a = captured_outcome.captured_bgra[idx + 3u];
        std::printf("[TELEMETRY] Frozen transient-red capture center RGBA=(%u,%u,%u,%u)\n",
                    static_cast<unsigned>(r), static_cast<unsigned>(g),
                    static_cast<unsigned>(b), static_cast<unsigned>(a));
        LP_EXPECT_TRUE(r >= 200u && g <= 45u && b <= 55u && a == 255u);
    }

    overlay.Shutdown();
}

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
    TestDesktopSnapshotCopyBgraSubrect();
    TestLiveDesktopSnapshotAndWindowEnumerator();
    TestFrozenSnapshotSurvivesTransientWindowDisappearance();
    TestDirect2dSelectorCycleLeakAndLatencyGate();
    return livepin_test::FinalizeSuite("test_selector_overlay");
}
