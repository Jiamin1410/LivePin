#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>

#include <cstdio>
#include <string>
#include <vector>

#include "livepin/app/recent_captures_window.h"
#include "livepin/app/settings_window.h"
#include "livepin/core/json_config.h"
#include "livepin/core/recent_captures.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/autostart.h"
#include "livepin/platform/crash_handler.h"
#include "livepin/platform/win32_dpi.h"
#include "test_harness.h"

namespace {

void PumpMessages() {
    MSG msg{};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
}

void TestMiniDumpGeneration() {
    wchar_t tmp_dir[MAX_PATH]{};
    const DWORD n = ::GetTempPathW(MAX_PATH, tmp_dir);
    LP_EXPECT_TRUE(n > 0 && n < MAX_PATH);

    const std::wstring wdir = std::wstring(tmp_dir) + L"LivePin_TestCrashes";
    ::CreateDirectoryW(wdir.c_str(), nullptr);
    const std::string dump_dir_u8 = livepin::WideToUtf8Lossy(wdir);
    livepin::InstallCrashDumpHandler(dump_dir_u8);

    const std::wstring wfile = wdir + L"\\selftest.dmp";
    const std::string file_u8 = livepin::WideToUtf8Lossy(wfile);
    const livepin::Status st = livepin::WriteMiniDumpToFile(file_u8, nullptr);
    LP_EXPECT_TRUE(st.ok());

    HANDLE f = ::CreateFileW(
        wfile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LP_EXPECT_TRUE(f != INVALID_HANDLE_VALUE);
    if (f != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        LP_EXPECT_TRUE(::GetFileSizeEx(f, &sz) != FALSE);
        LP_EXPECT_TRUE(sz.QuadPart > 4096);
        char magic[4]{};
        DWORD got = 0;
        LP_EXPECT_TRUE(::ReadFile(f, magic, 4, &got, nullptr) != FALSE && got == 4);
        LP_EXPECT_EQ(magic[0], 'M');
        LP_EXPECT_EQ(magic[1], 'D');
        LP_EXPECT_EQ(magic[2], 'M');
        LP_EXPECT_EQ(magic[3], 'P');
        ::CloseHandle(f);
        std::printf("[TELEMETRY] MiniDump verified: %lld bytes (header=MDMP)\n",
                    static_cast<long long>(sz.QuadPart));
    }

    livepin::UninstallCrashDumpHandler();
    ::DeleteFileW(wfile.c_str());

    // Verify human-readable diagnostic report generation & content
    const std::wstring wreport = wdir + L"\\selftest_report.txt";
    const std::string report_u8 = livepin::WideToUtf8Lossy(wreport);
    const livepin::Status rpt_st = livepin::WriteDiagnosticReportToFile(
        report_u8, "TEST_EVENT", "Diagnostic report self-test", {}, nullptr);
    LP_EXPECT_TRUE(rpt_st.ok());
    HANDLE rf = ::CreateFileW(
        wreport.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LP_EXPECT_TRUE(rf != INVALID_HANDLE_VALUE);
    if (rf != INVALID_HANDLE_VALUE) {
        std::string content(8192, '\0');
        DWORD got = 0;
        LP_EXPECT_TRUE(::ReadFile(rf, content.data(), static_cast<DWORD>(content.size()), &got, nullptr) != FALSE && got > 100);
        content.resize(got);
        ::CloseHandle(rf);
        LP_EXPECT_TRUE(content.find("LivePin Diagnostic Report") != std::string::npos);
        LP_EXPECT_TRUE(content.find("TEST_EVENT") != std::string::npos);
        LP_EXPECT_TRUE(content.find("Display Monitors") != std::string::npos);
        LP_EXPECT_TRUE(content.find("Hz") != std::string::npos);
    }
    ::DeleteFileW(wreport.c_str());

    // Verify UI hang watchdog starts and stops cleanly with zero delay
    WNDCLASSEXW wwc{};
    wwc.cbSize = sizeof(wwc);
    wwc.lpfnWndProc = ::DefWindowProcW;
    wwc.hInstance = ::GetModuleHandleW(nullptr);
    wwc.lpszClassName = L"LivePin.WatchdogTestWnd.v1";
    ::RegisterClassExW(&wwc);
    livepin::UniqueHwnd wd_hwnd(::CreateWindowExW(
        WS_EX_TOOLWINDOW, wwc.lpszClassName, L"WD", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, wwc.hInstance, nullptr));
    LP_EXPECT_TRUE(wd_hwnd.IsValid());
    livepin::StartUiHangWatchdog(wd_hwnd.Get(), 500, 1000);
    ::Sleep(30);
    livepin::StopUiHangWatchdog();

    ::RemoveDirectoryW(wdir.c_str());
}

void TestAutostartRegistryRoundTrip() {
    constexpr wchar_t kTestSubkey[] = L"Software\\LivePin_CTest_Autostart_Temp";
    constexpr wchar_t kTestVal[] = L"LivePinSelfTest";

    // Clean start
    (void)livepin::SetWindowsAutostartEnabled(false, {}, kTestSubkey, kTestVal);
    LP_EXPECT_FALSE(livepin::IsWindowsAutostartEnabled(kTestSubkey, kTestVal));

    // Enable with explicit executable path
    const std::string exe_path = livepin::QueryCurrentExecutablePathUtf8();
    LP_EXPECT_FALSE(exe_path.empty());
    LP_EXPECT_TRUE(livepin::SetWindowsAutostartEnabled(true, exe_path, kTestSubkey, kTestVal).ok());
    LP_EXPECT_TRUE(livepin::IsWindowsAutostartEnabled(kTestSubkey, kTestVal));

    // Disable and confirm removed
    LP_EXPECT_TRUE(livepin::SetWindowsAutostartEnabled(false, {}, kTestSubkey, kTestVal).ok());
    LP_EXPECT_FALSE(livepin::IsWindowsAutostartEnabled(kTestSubkey, kTestVal));

    // Delete temporary subkey cleanly
    ::RegDeleteKeyW(HKEY_CURRENT_USER, kTestSubkey);
}

void TestHotkeyCaptureHelpers() {
    LP_EXPECT_TRUE(livepin::IsModifierVirtualKey(VK_CONTROL));
    LP_EXPECT_TRUE(livepin::IsModifierVirtualKey(VK_LSHIFT));
    LP_EXPECT_TRUE(livepin::IsModifierVirtualKey(VK_MENU));
    LP_EXPECT_TRUE(livepin::IsModifierVirtualKey(VK_LWIN));
    LP_EXPECT_FALSE(livepin::IsModifierVirtualKey('A'));
    LP_EXPECT_FALSE(livepin::IsModifierVirtualKey(VK_F4));

    LP_EXPECT_TRUE(livepin::IsSupportedHotkeyVirtualKey('A'));
    LP_EXPECT_TRUE(livepin::IsSupportedHotkeyVirtualKey('1'));
    LP_EXPECT_TRUE(livepin::IsSupportedHotkeyVirtualKey(VK_F1));
    LP_EXPECT_TRUE(livepin::IsSupportedHotkeyVirtualKey(VK_SNAPSHOT));
    LP_EXPECT_FALSE(livepin::IsSupportedHotkeyVirtualKey(VK_CAPITAL));

    LP_EXPECT_TRUE(livepin::CanBindWithoutModifier(VK_F1));
    LP_EXPECT_TRUE(livepin::CanBindWithoutModifier(VK_F12));
    LP_EXPECT_TRUE(livepin::CanBindWithoutModifier(VK_SNAPSHOT));
    LP_EXPECT_FALSE(livepin::CanBindWithoutModifier('A'));
    LP_EXPECT_FALSE(livepin::CanBindWithoutModifier('1'));

    LP_EXPECT_EQ(livepin::FormatHotkeyRecordingPreview(livepin::kHotkeyModNone), std::string(""));
    LP_EXPECT_EQ(
        livepin::FormatHotkeyRecordingPreview(livepin::kHotkeyModCtrl | livepin::kHotkeyModShift),
        std::string("Ctrl+Shift+..."));
    LP_EXPECT_EQ(
        livepin::FormatHotkeyRecordingPreview(livepin::kHotkeyModAlt),
        std::string("Alt+..."));
}

void TestSettingsWindowLifecycleZeroLeak() {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    ::InitCommonControlsEx(&icc);

    const HINSTANCE hi = ::GetModuleHandleW(nullptr);
    const livepin::AppConfig cfg = livepin::AppConfig::WithDefaults();

    // Warm up 2 cycles so Windows comctl32/uxtheme/MSCTF one-time lazy caches settle
    for (int w = 0; w < 2; ++w) {
        livepin::SettingsWindow sw;
        LP_EXPECT_TRUE(sw.Show(hi, nullptr, cfg, nullptr).ok());
        LP_EXPECT_TRUE(sw.IsOpen());
        PumpMessages();
        sw.Close();
        LP_EXPECT_FALSE(sw.IsOpen());
        PumpMessages();
    }
    ::GdiFlush();

    int close_cb_count = 0;
    {
        livepin::SettingsWindow sw;
        LP_EXPECT_TRUE(sw.Show(hi, nullptr, cfg, nullptr, [&close_cb_count]() { ++close_cb_count; }).ok());
        LP_EXPECT_TRUE(sw.IsOpen());
        // Simulate clicking and pressing F9 on the first hotkey box (id 5001)
        HWND hk_box = ::GetDlgItem(sw.Hwnd(), 5001);
        LP_EXPECT_TRUE(hk_box != nullptr);
        if (hk_box != nullptr) {
            ::SendMessageW(hk_box, WM_SETFOCUS, 0, 0);
            ::SendMessageW(hk_box, WM_KEYDOWN, VK_F9, 0);
            PumpMessages();
        }
        sw.Close();
        PumpMessages();
    }
    LP_EXPECT_EQ(close_cb_count, 1);

    const DWORD gdi0 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD usr0 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    for (int i = 0; i < 10; ++i) {
        livepin::SettingsWindow sw;
        LP_EXPECT_TRUE(sw.Show(hi, nullptr, cfg, nullptr).ok());
        LP_EXPECT_TRUE(sw.IsOpen());
        PumpMessages();
        sw.Close();
        LP_EXPECT_FALSE(sw.IsOpen());
        PumpMessages();
    }
    ::GdiFlush();

    const DWORD gdi1 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD usr1 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    std::printf("[TELEMETRY] 10-cycle SettingsWindow gate: GDI %lu->%lu | USER %lu->%lu\n",
                static_cast<unsigned long>(gdi0), static_cast<unsigned long>(gdi1),
                static_cast<unsigned long>(usr0), static_cast<unsigned long>(usr1));
    LP_EXPECT_TRUE(gdi1 <= gdi0);
    LP_EXPECT_TRUE(usr1 <= usr0);

    // RecentCapturesWindow 10-cycle zero-leak gate with populated thumbnails
    livepin::RecentCaptureStore store;
    std::vector<uint8_t> sample(120u * 80u * 4u, 200u);
    store.Push("19:30:00", "复制", {0, 0, 120, 80}, 120, 80, sample);
    store.Push("19:31:00", "贴纸", {10, 10, 120, 80}, 120, 80, sample);

    for (int w = 0; w < 2; ++w) {
        livepin::RecentCapturesWindow rw;
        LP_EXPECT_TRUE(rw.Show(hi, nullptr, &store, nullptr).ok());
        LP_EXPECT_TRUE(rw.IsOpen());
        ::UpdateWindow(rw.Hwnd());
        PumpMessages();
        rw.Close();
        PumpMessages();
    }
    ::GdiFlush();
    const DWORD rg0 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD ru0 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    for (int i = 0; i < 10; ++i) {
        livepin::RecentCapturesWindow rw;
        LP_EXPECT_TRUE(rw.Show(hi, nullptr, &store, nullptr).ok());
        LP_EXPECT_TRUE(rw.IsOpen());
        ::UpdateWindow(rw.Hwnd());
        PumpMessages();
        rw.Close();
        LP_EXPECT_FALSE(rw.IsOpen());
        PumpMessages();
    }
    ::GdiFlush();
    const DWORD rg1 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD ru1 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    std::printf("[TELEMETRY] 10-cycle RecentCapturesWindow gate: GDI %lu->%lu | USER %lu->%lu\n",
                static_cast<unsigned long>(rg0), static_cast<unsigned long>(rg1),
                static_cast<unsigned long>(ru0), static_cast<unsigned long>(ru1));
    LP_EXPECT_TRUE(rg1 <= rg0);
    LP_EXPECT_TRUE(ru1 <= ru0);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    livepin::EnablePerMonitorDpiAwarenessV2();
    TestMiniDumpGeneration();
    TestAutostartRegistryRoundTrip();
    TestHotkeyCaptureHelpers();
    TestSettingsWindowLifecycleZeroLeak();
    return livepin_test::FinalizeSuite("test_m5_hardening");
}
