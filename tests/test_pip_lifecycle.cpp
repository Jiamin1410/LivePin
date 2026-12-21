#include "livepin/pip/pip_session_manager.h"

#include "livepin/platform/raii_handles.h"
#include "test_harness.h"

namespace {

constexpr wchar_t kDummySourceClass[] = L"LivePin.TestDummySource.v1";

HWND CreateDummyWindow(HINSTANCE hinst, const wchar_t* cls_name, int x, int y, int w, int h, bool show) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ::DefWindowProcW;
    wc.hInstance = hinst;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = cls_name;
    ::RegisterClassExW(&wc);

    HWND hwnd = ::CreateWindowExW(
        WS_EX_TOOLWINDOW,
        cls_name,
        L"DummySource",
        WS_POPUP,
        x, y, w, h,
        nullptr, nullptr, hinst, nullptr);
    if (hwnd != nullptr && show) {
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    return hwnd;
}

void PumpPendingMessages() {
    MSG msg{};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
}

void TestMultiInstanceDwmAndFallbackLifecycle() {
    HINSTANCE hinst = ::GetModuleHandleW(nullptr);
    livepin::UniqueHwnd host_hwnd(CreateDummyWindow(hinst, L"LivePin.TestHost.v1", 0, 0, 10, 10, false));
    livepin::UniqueHwnd src_hwnd(CreateDummyWindow(hinst, kDummySourceClass, 120, 120, 480, 320, true));
    LP_EXPECT_TRUE(host_hwnd.IsValid());
    LP_EXPECT_TRUE(src_hwnd.IsValid());

    livepin::PipSessionManager mgr;
    LP_EXPECT_TRUE(mgr.Initialize(hinst, host_hwnd.Get()).ok());

    livepin::PipConfig cfg{};
    cfg.snap_threshold_px = 12;
    cfg.default_opacity_percent = 95;

    // 1. Create DWM window-bound Live PiP session
    livepin::SelectionOutcome sel_dwm{};
    sel_dwm.action = livepin::SelectorAction::kConfirmLivePip;
    sel_dwm.selection_rect = livepin::PhysicalRect{140, 140, 240, 180};
    sel_dwm.target_window_id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(src_hwnd.Get()));

    auto s1 = mgr.CreateSession(sel_dwm, cfg);
    LP_EXPECT_TRUE(s1.ok());

    // 2. Create simultaneous Fixed Screen Coordinate Fallback PiP session (multi-instance)
    livepin::SelectionOutcome sel_screen{};
    sel_screen.action = livepin::SelectorAction::kConfirmLivePip;
    sel_screen.selection_rect = livepin::PhysicalRect{50, 50, 200, 150};
    sel_screen.target_window_id = 0;

    auto s2 = mgr.CreateSession(sel_screen, cfg);
    LP_EXPECT_TRUE(s2.ok());
    LP_EXPECT_EQ(mgr.ActiveSessionCount(), static_cast<size_t>(2));

    auto& pip1 = *mgr.Sessions()[0];
    auto& pip2 = *mgr.Sessions()[1];
    LP_EXPECT_EQ(pip1.ProjectionMode(), livepin::PipProjectionMode::kDwmWindowThumbnail);
    LP_EXPECT_EQ(pip2.ProjectionMode(), livepin::PipProjectionMode::kFixedScreenCapture);

    // 3. Verify click-through toggle & tray bulk recovery
    pip1.SetClickThrough(true);
    LP_EXPECT_TRUE(pip1.IsClickThrough());
    LP_EXPECT_EQ(mgr.ClickThroughSessionCount(), static_cast<size_t>(1));
    LP_EXPECT_EQ(mgr.DisableAllClickThrough(), static_cast<size_t>(1));
    LP_EXPECT_FALSE(pip1.IsClickThrough());

    // 4. Verify source window minimize -> state banner -> wake restore -> source close state
    ::ShowWindow(src_hwnd.Get(), SW_MINIMIZE);
    pip1.RefreshSourceWindowState();
    LP_EXPECT_EQ(pip1.SourceState(), livepin::PipSourceState::kSourceMinimized);

    pip1.WakeSourceWindow();
    pip1.RefreshSourceWindowState();
    LP_EXPECT_EQ(pip1.SourceState(), livepin::PipSourceState::kActive);

    src_hwnd.Reset();
    pip1.RefreshSourceWindowState();
    LP_EXPECT_EQ(pip1.SourceState(), livepin::PipSourceState::kSourceClosed);

    mgr.CloseAllSessions();
    LP_EXPECT_EQ(mgr.ActiveSessionCount(), static_cast<size_t>(0));

    // 5. 30-cycle DWM Thumbnail creation/destruction zero-handle-leak stress gate
    livepin::UniqueHwnd src2(CreateDummyWindow(hinst, kDummySourceClass, 100, 100, 400, 300, true));
    sel_dwm.target_window_id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(src2.Get()));

    // Warm-up 3 full create + WM_PAINT + close cycles to settle GDI brush lookaside cache
    for (int w_idx = 0; w_idx < 3; ++w_idx) {
        auto w = mgr.CreateSession(sel_dwm, cfg);
        LP_EXPECT_TRUE(w.ok());
        PumpPendingMessages();
        mgr.CloseAllSessions();
        PumpPendingMessages();
    }
    ::GdiFlush();

    const DWORD gdi_before = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user_before = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    for (int i = 0; i < 30; ++i) {
        auto id_res = mgr.CreateSession(sel_dwm, cfg);
        LP_EXPECT_TRUE(id_res.ok());
        PumpPendingMessages();
        mgr.CloseSession(id_res.value());
        PumpPendingMessages();
    }
    ::GdiFlush();

    const DWORD gdi_after = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user_after = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    std::printf("[TELEMETRY] 30-cycle LivePiP DWM gate: GDI %lu->%lu | USER %lu->%lu\n",
                static_cast<unsigned long>(gdi_before),
                static_cast<unsigned long>(gdi_after),
                static_cast<unsigned long>(user_before),
                static_cast<unsigned long>(user_after));
    LP_EXPECT_TRUE(gdi_after <= gdi_before);
    LP_EXPECT_TRUE(user_after <= user_before);

    mgr.Shutdown();
}

}  // namespace

int main() {
    TestMultiInstanceDwmAndFallbackLifecycle();
    return livepin_test::FinalizeSuite("test_pip_lifecycle");
}
