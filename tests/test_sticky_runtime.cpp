#include "livepin/sticky/ocr_engine.h"
#include "livepin/sticky/sticky_clipboard.h"
#include "livepin/sticky/sticky_session_manager.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"

#include <cstdio>
#include <string>
#include <vector>

#include "test_harness.h"

namespace {

void PumpMessages() {
    MSG msg{};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
}

void TestRealOfflineOcrChineseAndEnglish() {
    // Render crisp Chinese + English text onto a top-down 32-bit BGRA DIB and run real offline OCR!
    const int32_t w = 520, h = 160;
    livepin::ScopedWindowDc sdc(nullptr);
    livepin::UniqueMemoryDc mdc(::CreateCompatibleDC(sdc.Get()));
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    livepin::UniqueBitmap bmp(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
    LP_EXPECT_TRUE(mdc.IsValid() && bmp.IsValid() && raw != nullptr);

    HGDIOBJ old_bmp = ::SelectObject(mdc.Get(), bmp.Get());
    RECT full{0, 0, w, h};
    livepin::UniqueBrush white(::CreateSolidBrush(RGB(255, 255, 255)));
    ::FillRect(mdc.Get(), &full, white.Get());

    livepin::UniqueFont font(::CreateFontW(
        -34, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    HGDIOBJ old_font = ::SelectObject(mdc.Get(), font.Get());
    ::SetBkMode(mdc.Get(), TRANSPARENT);
    ::SetTextColor(mdc.Get(), RGB(15, 23, 42));

    RECT r1{24, 24, w - 24, 80};
    ::DrawTextW(mdc.Get(), L"Hello LivePin 2026", -1, &r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT r2{24, 88, w - 24, 144};
    ::DrawTextW(mdc.Get(), L"\u6D3B\u8D34\u7EB8\u79BB\u7EBF\u8BC6\u522B\u6D4B\u8BD5", -1, &r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    ::SelectObject(mdc.Get(), old_font);
    ::SelectObject(mdc.Get(), old_bmp);
    ::GdiFlush();

    livepin::OcrEngineManager mgr;
    LP_EXPECT_FALSE(mgr.IsLoaded());  // Zero model memory before first OCR trigger!

    auto res = mgr.Recognize(static_cast<const uint8_t*>(raw), w, h, w * 4);
    LP_EXPECT_TRUE(res.ok());
    LP_EXPECT_TRUE(mgr.IsLoaded());

    if (res.ok()) {
        const auto& doc = res.value();
        const std::string full_text = livepin::FormatSmartFullText(doc);
        std::printf("[TELEMETRY] Offline OCR (%s): %.1f ms | lines=%zu | text=\"%s\"\n",
                    doc.engine_name.c_str(), doc.elapsed_ms, doc.lines.size(), full_text.c_str());
        LP_EXPECT_TRUE(doc.elapsed_ms < 600.0);  // PRD gate: < 600 ms
        LP_EXPECT_TRUE(doc.lines.size() >= 2u);
        LP_EXPECT_TRUE(full_text.find("LivePin") != std::string::npos);
        LP_EXPECT_TRUE(full_text.find("2026") != std::string::npos);
        LP_EXPECT_TRUE(full_text.find("\xE6\xB4\xBB\xE8\xB4\xB4\xE7\xBA\xB8") != std::string::npos);  // 活贴纸 (no spurious spaces!)
    }

    mgr.Unload();
    LP_EXPECT_FALSE(mgr.IsLoaded());
}

void TestStickyClipboardAndLifecycleZeroLeak() {
    HINSTANCE hi = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ::DefWindowProcW;
    wc.hInstance = hi;
    wc.lpszClassName = L"LivePin.TestStickyHost.v1";
    ::RegisterClassExW(&wc);

    livepin::UniqueHwnd host(::CreateWindowExW(
        WS_EX_TOOLWINDOW, wc.lpszClassName, L"Host", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, hi, nullptr));
    LP_EXPECT_TRUE(host.IsValid());

    // 1. Clipboard UTF-8 text & annotated image (CF_DIB) copy
    std::vector<uint8_t> img(64u * 48u * 4u, 200u);
    LP_EXPECT_TRUE(livepin::WriteStickyImageToClipboard(host.Get(), img.data(), 64, 48, 64 * 4).ok());
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(CF_DIB) != FALSE);
    LP_EXPECT_TRUE(livepin::WriteStickyTextToClipboard(host.Get(), "LivePin 测试").ok());
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE);

    // 2. Multi-instance StickySessionManager lifecycle + 10-cycle zero handle leak gate
    livepin::StickySessionManager mgr;
    LP_EXPECT_TRUE(mgr.Initialize(hi, host.Get(), L"").ok());

    livepin::SelectionOutcome sel{};
    sel.action = livepin::SelectorAction::kConfirmLiveSticky;
    sel.selection_rect = {120, 120, 260, 180};
    livepin::AppConfig cfg = livepin::AppConfig::WithDefaults();

    // Warm up 2 cycles to settle D2D/GDI lookaside caches
    for (int i = 0; i < 2; ++i) {
        auto id = mgr.CreateFromRegion(sel, cfg);
        LP_EXPECT_TRUE(id.ok());
        PumpMessages();
        mgr.CloseAllSessions();
        PumpMessages();
    }
    ::GdiFlush();

    const DWORD gdi0 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD usr0 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    for (int i = 0; i < 10; ++i) {
        auto id1 = mgr.CreateFromRegion(sel, cfg);
        LP_EXPECT_TRUE(id1.ok());
        PumpMessages();
        mgr.CloseSession(id1.value());
        PumpMessages();
    }
    ::GdiFlush();

    const DWORD gdi1 = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD usr1 = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    std::printf("[TELEMETRY] 10-cycle LiveSticky D2D gate: GDI %lu->%lu | USER %lu->%lu\n",
                static_cast<unsigned long>(gdi0), static_cast<unsigned long>(gdi1),
                static_cast<unsigned long>(usr0), static_cast<unsigned long>(usr1));
    LP_EXPECT_TRUE(gdi1 <= gdi0);
    LP_EXPECT_TRUE(usr1 <= usr0);

    mgr.Shutdown();

    // 3. Narrow vertical capture (e.g. 180x540 sidebar) must NOT widen or stretch to 540px
    livepin::D2dSharedResources d2d;
    LP_EXPECT_TRUE(d2d.EnsureInitialized().ok());
    auto ocr = std::make_shared<livepin::OcrEngineManager>();
    livepin::LiveStickyWindow narrow_win;
    livepin::StickyCreateOptions narrow_opt{};
    narrow_opt.session_id = 999;
    narrow_opt.source_rect = {100, 80, 180, 540};
    narrow_opt.image_width = 180;
    narrow_opt.image_height = 540;
    narrow_opt.bgra_pixels.assign(180u * 540u * 4u, 220u);
    LP_EXPECT_TRUE(narrow_win.Create(hi, &d2d, ocr, std::move(narrow_opt), nullptr).ok());
    PumpMessages();
    RECT nrc{};
    LP_EXPECT_TRUE(::GetWindowRect(narrow_win.Hwnd(), &nrc) != FALSE);
    const int narrow_win_w = nrc.right - nrc.left;
    LP_EXPECT_EQ(narrow_win_w, 180 + 2 * 2);  // Exact image width + 2px border on each side
    LP_EXPECT_TRUE(narrow_win.IsToolbarVisible());  // Starts visible right after capture
    narrow_win.Destroy();

    // 3b. Post-capture idle auto-hide + hover re-reveal + anti-bounce suppression
    {
        livepin::LiveStickyWindow hover_win;
        livepin::StickyCreateOptions hopt{};
        hopt.session_id = 1099;
        hopt.source_rect = {160, 140, 260, 140};
        hopt.image_width = 260;
        hopt.image_height = 140;
        hopt.bgra_pixels.assign(260u * 140u * 4u, 220u);
        LP_EXPECT_TRUE(hover_win.Create(hi, &d2d, ocr, std::move(hopt), nullptr).ok());
        PumpMessages();

        // Starts visible right after capture so user can act immediately
        RECT rc_initial{};
        LP_EXPECT_TRUE(::GetWindowRect(hover_win.Hwnd(), &rc_initial) != FALSE);
        LP_EXPECT_TRUE(hover_win.IsToolbarVisible());
        LP_EXPECT_FALSE(hover_win.IsToolbarAbove());
        LP_EXPECT_EQ(rc_initial.right - rc_initial.left, 260 + 4);
        LP_EXPECT_TRUE((rc_initial.bottom - rc_initial.top) > (140 + 4));

        // After post-capture idle timer fires -> toolbar vanishes, image stays pixel-locked
        ::SendMessageW(hover_win.Hwnd(), WM_TIMER, livepin::LiveStickyWindow::kTimerToolbarHideId, 0);
        RECT rc_idle{};
        LP_EXPECT_TRUE(::GetWindowRect(hover_win.Hwnd(), &rc_idle) != FALSE);
        LP_EXPECT_FALSE(hover_win.IsToolbarVisible());
        LP_EXPECT_EQ(rc_idle.left, rc_initial.left);
        LP_EXPECT_EQ(rc_idle.top, rc_initial.top);
        LP_EXPECT_EQ(rc_idle.right - rc_idle.left, 260 + 4);
        LP_EXPECT_EQ(rc_idle.bottom - rc_idle.top, 140 + 4);

        // Mouse enters image -> toolbar immediately re-expands with zero image jump
        ::SendMessageW(hover_win.Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 40));
        RECT rc_hover{};
        LP_EXPECT_TRUE(::GetWindowRect(hover_win.Hwnd(), &rc_hover) != FALSE);
        LP_EXPECT_TRUE(hover_win.IsToolbarVisible());
        LP_EXPECT_EQ(rc_hover.left, rc_idle.left);
        LP_EXPECT_EQ(rc_hover.top, rc_idle.top);
        LP_EXPECT_TRUE((rc_hover.bottom - rc_hover.top) > (rc_idle.bottom - rc_idle.top));

        // Resting motionless on image until idle timer fires -> auto-hides AND suppresses synthetic same-pixel move
        ::SendMessageW(hover_win.Hwnd(), WM_TIMER, livepin::LiveStickyWindow::kTimerToolbarHideId, 0);
        LP_EXPECT_FALSE(hover_win.IsToolbarVisible());
        ::SendMessageW(hover_win.Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 40));
        LP_EXPECT_FALSE(hover_win.IsToolbarVisible());  // Same-pixel OS post-resize move must NOT bounce toolbar back

        // Real mouse move on image -> toolbar pops right back up
        ::SendMessageW(hover_win.Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(64, 48));
        LP_EXPECT_TRUE(hover_win.IsToolbarVisible());

        // Mouse leave + short grace timer -> collapses cleanly back to pure image bounds
        ::SendMessageW(hover_win.Hwnd(), WM_MOUSELEAVE, 0, 0);
        LP_EXPECT_TRUE(hover_win.IsToolbarVisible());
        ::SendMessageW(hover_win.Hwnd(), WM_TIMER, livepin::LiveStickyWindow::kTimerToolbarHideId, 0);
        RECT rc_collapsed{};
        LP_EXPECT_TRUE(::GetWindowRect(hover_win.Hwnd(), &rc_collapsed) != FALSE);
        LP_EXPECT_FALSE(hover_win.IsToolbarVisible());
        LP_EXPECT_EQ(rc_collapsed.left, rc_idle.left);
        LP_EXPECT_EQ(rc_collapsed.top, rc_idle.top);
        LP_EXPECT_EQ(rc_collapsed.right - rc_collapsed.left, 260 + 4);
        LP_EXPECT_EQ(rc_collapsed.bottom - rc_collapsed.top, 140 + 4);
        hover_win.Destroy();
    }

    // 4. Stress test: trigger OCR and immediately destroy window without waiting (must never UAF)
    for (int i = 0; i < 6; ++i) {
        livepin::LiveStickyWindow stress_win;
        livepin::StickyCreateOptions opt{};
        opt.session_id = static_cast<uint32_t>(1000 + i);
        opt.source_rect = {100, 100, 240, 120};
        opt.image_width = 240;
        opt.image_height = 120;
        opt.bgra_pixels.assign(240u * 120u * 4u, 240u);
        LP_EXPECT_TRUE(stress_win.Create(hi, &d2d, ocr, std::move(opt), nullptr).ok());
        // Ctrl+A triggers OCR when not yet ready, then immediately destroy mid-flight!
        ::SendMessageW(stress_win.Hwnd(), WM_KEYDOWN, 'A', 0);
        stress_win.Destroy();
        PumpMessages();
    }
    ocr->Unload();

    // 5. Privacy redaction fail-closed export & history sync regression gate
    {
        // 5a. If D2D factory is unavailable while redaction exists, BakeAnnotatedImageBgra MUST fail closed
        // and return an empty buffer instead of leaking raw unredacted pixels.
        livepin::LiveStickyWindow no_d2d_win;
        livepin::StickyCreateOptions opt{};
        opt.session_id = 2001;
        opt.source_rect = {100, 100, 80, 60};
        opt.image_width = 80;
        opt.image_height = 60;
        opt.bgra_pixels.assign(80u * 60u * 4u, 240u);
        LP_EXPECT_TRUE(no_d2d_win.Create(hi, nullptr, ocr, std::move(opt), nullptr).ok());

        livepin::AnnotationItem redact{};
        redact.tool = livepin::AnnotationTool::kRedact;
        redact.color = livepin::AnnotationColor{17, 24, 39, 255};
        redact.start = {0.0f, 0.0f};
        redact.end = {40.0f, 40.0f};
        no_d2d_win.AddAnnotation(redact);

        std::vector<uint8_t> leaked_guard(16u, 77u);
        LP_EXPECT_FALSE(no_d2d_win.BakeAnnotatedImageBgra(&leaked_guard));
        LP_EXPECT_TRUE(leaked_guard.empty());
        no_d2d_win.Destroy();

        // 5b. With valid D2D & PrivacySyncCallback, adding a redaction syncs redacted pixels to history
        // AND bakes the opaque redaction bar into exported BGRA.
        uint32_t synced_id = 0;
        std::vector<uint8_t> synced_bgra;
        livepin::LiveStickyWindow redact_win;
        livepin::StickyCreateOptions opt2{};
        opt2.session_id = 2002;
        opt2.recent_capture_id = 42;
        opt2.source_rect = {120, 120, 80, 60};
        opt2.image_width = 80;
        opt2.image_height = 60;
        opt2.bgra_pixels.assign(80u * 60u * 4u, 240u);
        LP_EXPECT_TRUE(redact_win.Create(
            hi, &d2d, ocr, std::move(opt2), nullptr,
            [&](uint32_t cid, int32_t /*w*/, int32_t /*h*/, std::vector<uint8_t> px) {
                synced_id = cid;
                synced_bgra = std::move(px);
            }).ok());
        redact_win.AddAnnotation(redact);
        LP_EXPECT_EQ(synced_id, 42u);
        LP_EXPECT_EQ(synced_bgra.size(), static_cast<size_t>(80u * 60u * 4u));
        const uint8_t* sp = &synced_bgra[(10u * 80u + 10u) * 4u];
        LP_EXPECT_EQ(sp[0], static_cast<uint8_t>(39));
        LP_EXPECT_EQ(sp[1], static_cast<uint8_t>(24));
        LP_EXPECT_EQ(sp[2], static_cast<uint8_t>(17));

        std::vector<uint8_t> baked;
        LP_EXPECT_TRUE(redact_win.BakeAnnotatedImageBgra(&baked));
        LP_EXPECT_EQ(baked.size(), static_cast<size_t>(80u * 60u * 4u));
        const uint8_t* bp = &baked[(10u * 80u + 10u) * 4u];
        LP_EXPECT_EQ(bp[0], static_cast<uint8_t>(39));
        LP_EXPECT_EQ(bp[1], static_cast<uint8_t>(24));
        LP_EXPECT_EQ(bp[2], static_cast<uint8_t>(17));
        redact_win.Destroy();
    }

    // 6. Verify native WIC PNG export writes a valid PNG signature
    wchar_t tmp_dir[MAX_PATH]{};
    const DWORD n = ::GetTempPathW(MAX_PATH, tmp_dir);
    LP_EXPECT_TRUE(n > 0 && n < MAX_PATH);
    const std::wstring png_path = std::wstring(tmp_dir) + L"LivePin_TestExport.png";
    std::vector<uint8_t> png_bgra(64u * 48u * 4u, 180u);
    LP_EXPECT_TRUE(livepin::SaveBgraImageToPngFile(png_path, png_bgra.data(), 64, 48, 64 * 4).ok());
    HANDLE pf = ::CreateFileW(png_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LP_EXPECT_TRUE(pf != INVALID_HANDLE_VALUE);
    if (pf != INVALID_HANDLE_VALUE) {
        uint8_t sig[8]{};
        DWORD got = 0;
        LP_EXPECT_TRUE(::ReadFile(pf, sig, 8, &got, nullptr) != FALSE && got == 8);
        LP_EXPECT_EQ(sig[0], static_cast<uint8_t>(0x89));
        LP_EXPECT_EQ(sig[1], static_cast<uint8_t>('P'));
        LP_EXPECT_EQ(sig[2], static_cast<uint8_t>('N'));
        LP_EXPECT_EQ(sig[3], static_cast<uint8_t>('G'));
        ::CloseHandle(pf);
    }
    ::DeleteFileW(png_path.c_str());
}

}  // namespace

int main() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    TestRealOfflineOcrChineseAndEnglish();
    TestStickyClipboardAndLifecycleZeroLeak();
    return livepin_test::FinalizeSuite("test_sticky_runtime");
}
