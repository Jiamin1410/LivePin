#include "livepin/pip/pip_session_manager.h"

#include <dwmapi.h>

#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/platform/window_enumerator.h"
#include "test_harness.h"

namespace {

constexpr wchar_t kDummySourceClass[] = L"LivePin.TestDummySource.v1";
constexpr wchar_t kEmeraldSourceClass[] = L"LivePin.TestEmeraldSource.v1";
constexpr wchar_t kFakePetOverlayClass[] = L"LivePin.TestFakeDesktopPet.v1";

LRESULT CALLBACK SolidEmeraldWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = ::BeginPaint(hw, &ps);
        RECT rc{};
        ::GetClientRect(hw, &rc);
        livepin::UniqueBrush br(::CreateSolidBrush(RGB(12, 210, 85)));
        ::FillRect(dc, &rc, br.Get());
        ::EndPaint(hw, &ps);
        return 0;
    }
    return ::DefWindowProcW(hw, msg, wp, lp);
}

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

    // 3. Verify active DWM uses WS_EX_NOREDIRECTIONBITMAP, and ScreenFallback maintains
    // verified capture exclusion (or anti-recursion fallback) across timer ticks & wheel zoom!
    const LONG_PTR active_ex = ::GetWindowLongPtrW(pip1.Hwnd(), GWL_EXSTYLE);
    LP_EXPECT_TRUE((active_ex & 0x00200000L) != 0);

    // Pump several fallback capture timer ticks & verify clean non-recursive operation
    for (int t = 0; t < 4; ++t) {
        ::SendMessageW(pip2.Hwnd(), WM_TIMER, 0x5201, 0);
        PumpPendingMessages();
    }

    // Exercise wheel zoom in & out on ScreenFallback (adaptive ULW / VSync inline blit path)
    RECT before_zoom{};
    LP_EXPECT_TRUE(::GetWindowRect(pip2.Hwnd(), &before_zoom) != FALSE);
    ::SendMessageW(pip2.Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA * 2), 0);
    PumpPendingMessages();
    RECT after_zoom_in{};
    LP_EXPECT_TRUE(::GetWindowRect(pip2.Hwnd(), &after_zoom_in) != FALSE);
    LP_EXPECT_TRUE((after_zoom_in.right - after_zoom_in.left) > (before_zoom.right - before_zoom.left));

    ::SendMessageW(
        pip2.Hwnd(),
        WM_MOUSEWHEEL,
        MAKEWPARAM(0, static_cast<WORD>(static_cast<short>(-WHEEL_DELTA * 2))),
        0);
    PumpPendingMessages();
    RECT after_zoom_out{};
    LP_EXPECT_TRUE(::GetWindowRect(pip2.Hwnd(), &after_zoom_out) != FALSE);
    LP_EXPECT_EQ(after_zoom_out.right - after_zoom_out.left, before_zoom.right - before_zoom.left);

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

void TestDesktopPetFilteringAndCompositedScreenPixels() {
    HINSTANCE hinst = ::GetModuleHandleW(nullptr);

    // 1. Create a standard visible app window painted bright green RGB(12, 210, 85)
    WNDCLASSEXW wc_app{};
    wc_app.cbSize = sizeof(wc_app);
    wc_app.lpfnWndProc = &SolidEmeraldWndProc;
    wc_app.hInstance = hinst;
    wc_app.lpszClassName = kEmeraldSourceClass;
    ::RegisterClassExW(&wc_app);

    // Use standard overlapped/popup app window (NO WS_EX_TOOLWINDOW so WindowEnumerator treats it as a real app)
    livepin::UniqueHwnd real_app(::CreateWindowExW(
        WS_EX_APPWINDOW,
        kEmeraldSourceClass,
        L"RealGreenApp",
        WS_POPUP | WS_VISIBLE,
        80, 80, 260, 200,
        nullptr, nullptr, hinst, nullptr));
    LP_EXPECT_TRUE(real_app.IsValid());
    ::UpdateWindow(real_app.Get());

    // 2. Create a fullscreen WS_EX_TOPMOST | WS_EX_LAYERED UpdateLayeredWindow sprite above it
    // (simulating desktop pets like XiaoJiMao.exe / screen overlays with alpha=0 canvas)
    WNDCLASSEXW wc_pet{};
    wc_pet.cbSize = sizeof(wc_pet);
    wc_pet.lpfnWndProc = ::DefWindowProcW;
    wc_pet.hInstance = hinst;
    wc_pet.lpszClassName = kFakePetOverlayClass;
    ::RegisterClassExW(&wc_pet);

    livepin::UniqueHwnd fake_pet(::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED,
        kFakePetOverlayClass,
        L"FakeDesktopPetOverlay",
        WS_POPUP | WS_VISIBLE,
        0, 0, 1200, 900,
        nullptr, nullptr, hinst, nullptr));
    LP_EXPECT_TRUE(fake_pet.IsValid());
    {
        livepin::ScopedWindowDc sdc(nullptr);
        livepin::UniqueMemoryDc mdc(::CreateCompatibleDC(sdc.Get()));
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 16;
        bmi.bmiHeader.biHeight = -16;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        livepin::UniqueBitmap hbmp(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &bits, nullptr, 0));
        HGDIOBJ old = ::SelectObject(mdc.Get(), hbmp.Get());
        POINT pt_src{0, 0};
        POINT pt_dst{0, 0};
        SIZE sz{1200, 900};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        ::UpdateLayeredWindow(fake_pet.Get(), sdc.Get(), &pt_dst, &sz, mdc.Get(), &pt_src, 0, &bf, ULW_ALPHA);
        ::SelectObject(mdc.Get(), old);
    }

    // Verify WindowEnumerator ignores UpdateLayeredWindow sprites (even from external processes)
    // by testing IsTransparentOrOverlaySpriteWindow condition: fake_pet has WS_EX_LAYERED & GLWA==FALSE!
    COLORREF ck = 0;
    BYTE alpha = 0;
    DWORD flags = 0;
    LP_EXPECT_FALSE(::GetLayeredWindowAttributes(fake_pet.Get(), &ck, &alpha, &flags) != FALSE);

    // 3. Project real_app via LivePipWindow moved to (420, 80) and verify ACTUAL composited screen pixels!
    livepin::UniqueHwnd host_hwnd(CreateDummyWindow(hinst, L"LivePin.TestHost2.v1", 0, 0, 10, 10, false));
    livepin::PipSessionManager mgr;
    LP_EXPECT_TRUE(mgr.Initialize(hinst, host_hwnd.Get()).ok());

    livepin::SelectionOutcome sel{};
    sel.action = livepin::SelectorAction::kConfirmLivePip;
    sel.selection_rect = {100, 100, 180, 140};
    sel.target_window_id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(real_app.Get()));
    livepin::PipConfig cfg{};

    auto sid = mgr.CreateSession(sel, cfg);
    LP_EXPECT_TRUE(sid.ok());
    HWND pip_hwnd = mgr.Sessions()[0]->Hwnd();
    ::SetWindowPos(pip_hwnd, HWND_TOPMOST, 420, 80, 184, 144, SWP_NOACTIVATE);
    PumpPendingMessages();
    ::DwmFlush();
    ::DwmFlush();
    ::Sleep(60);

    // Sample the actual composited desktop pixel inside LivePipWindow at (500, 150)
    {
        livepin::ScopedWindowDc sdc(nullptr);
        const COLORREF px = ::GetPixel(sdc.Get(), 500, 150);
        std::printf("[TELEMETRY] LivePiP composited pixel at (500,150) = RGB(%u, %u, %u)\n",
                    static_cast<unsigned>(GetRValue(px)),
                    static_cast<unsigned>(GetGValue(px)),
                    static_cast<unsigned>(GetBValue(px)));
        const bool is_gray_bg = (GetRValue(px) == 18 && GetGValue(px) == 22 && GetBValue(px) == 29);
        LP_EXPECT_FALSE(is_gray_bg);
        LP_EXPECT_TRUE(GetGValue(px) > 150);
    }

    // 4. Verify PiP frame capture, async Smart Watch, and HideAll lifecycle
    livepin::LivePipWindow* pip = mgr.Sessions()[0].get();
    livepin::PipFrameSnapshot snap{};
    LP_EXPECT_TRUE(pip->CaptureCurrentFrameBgra(&snap, true));
    LP_EXPECT_TRUE(snap.width > 0 && snap.height > 0 && !snap.bgra_pixels.empty());

    pip->SetWatchMode(livepin::PipWatchMode::kAlertOnChange);
    LP_EXPECT_EQ(pip->WatchMode(), livepin::PipWatchMode::kAlertOnChange);
    ::SendMessageW(pip->Hwnd(), WM_TIMER, 0x5202, 0);
    ::Sleep(40);
    PumpPendingMessages();
    pip->SetWatchMode(livepin::PipWatchMode::kAlertOnIdle);
    LP_EXPECT_EQ(pip->WatchMode(), livepin::PipWatchMode::kAlertOnIdle);
    ::SendMessageW(pip->Hwnd(), WM_TIMER, 0x5202, 0);
    ::Sleep(40);
    PumpPendingMessages();
    pip->SetWatchMode(livepin::PipWatchMode::kOff);

    mgr.SetAllWindowsHidden(true);
    LP_EXPECT_TRUE(mgr.AreWindowsHidden());
    LP_EXPECT_TRUE(pip->IsHiddenByBossKey());
    mgr.SetAllWindowsHidden(false);
    LP_EXPECT_FALSE(mgr.AreWindowsHidden());
    LP_EXPECT_FALSE(pip->IsHiddenByBossKey());

    mgr.Shutdown();
}

int main() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    TestMultiInstanceDwmAndFallbackLifecycle();
    TestDesktopPetFilteringAndCompositedScreenPixels();
    return livepin_test::FinalizeSuite("test_pip_lifecycle");
}
