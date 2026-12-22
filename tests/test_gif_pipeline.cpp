#include "livepin/core/clip_payload.h"
#include "livepin/gif/frame_ring.h"
#include "livepin/gif/gif_recorder_controller.h"
#include "livepin/gif/gif_recording_session.h"
#include "livepin/gif/screen_capturer.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "test_harness.h"

namespace {

void TestSpscRingSingleAndThreaded() {
    livepin::SpscFrameRing ring;
    LP_EXPECT_TRUE(ring.Initialize(5u, 16u));  // 4 usable slots
    LP_EXPECT_EQ(ring.Capacity(), static_cast<size_t>(4));
    LP_EXPECT_TRUE(ring.BeginRead() == nullptr);

    for (uint32_t i = 0; i < 4u; ++i) {
        auto* s = ring.BeginWrite();
        LP_EXPECT_TRUE(s != nullptr);
        s->timestamp_ms = i * 10u;
        s->pixels[0] = static_cast<uint8_t>(i + 1u);
        ring.CommitWrite();
    }
    LP_EXPECT_TRUE(ring.BeginWrite() == nullptr);  // full

    for (uint32_t i = 0; i < 4u; ++i) {
        const auto* r = ring.BeginRead();
        LP_EXPECT_TRUE(r != nullptr);
        LP_EXPECT_EQ(r->timestamp_ms, i * 10u);
        LP_EXPECT_EQ(r->pixels[0], static_cast<uint8_t>(i + 1u));
        ring.EndRead();
    }
    LP_EXPECT_TRUE(ring.BeginRead() == nullptr);

    // Dual-thread SPSC stress (1000 frames)
    struct StressCtx {
        livepin::SpscFrameRing* ring = nullptr;
        uint32_t total = 1000u;
        std::atomic<uint32_t> bad{0};
    } ctx{&ring, 1000u, {0}};

    auto prod = [](LPVOID p) -> DWORD WINAPI {
        auto* c = static_cast<StressCtx*>(p);
        for (uint32_t i = 0; i < c->total; ++i) {
            livepin::SpscFrameRing::Slot* s = nullptr;
            while ((s = c->ring->BeginWrite()) == nullptr) {
                ::SwitchToThread();
            }
            s->timestamp_ms = i;
            std::memset(s->pixels.data(), static_cast<int>(i & 0xFFu), s->pixels.size());
            c->ring->CommitWrite();
        }
        return 0;
    };
    livepin::UniqueKernelHandle th(::CreateThread(nullptr, 0, prod, &ctx, 0, nullptr));
    LP_EXPECT_TRUE(th.IsValid());

    for (uint32_t i = 0; i < ctx.total; ++i) {
        const livepin::SpscFrameRing::Slot* r = nullptr;
        while ((r = ring.BeginRead()) == nullptr) {
            ::SwitchToThread();
        }
        if (r->timestamp_ms != i || r->pixels[0] != static_cast<uint8_t>(i & 0xFFu) ||
            r->pixels[15] != static_cast<uint8_t>(i & 0xFFu)) {
            ctx.bad.fetch_add(1u);
        }
        ring.EndRead();
    }
    ::WaitForSingleObject(th.Get(), 5000);
    LP_EXPECT_EQ(ctx.bad.load(), 0u);
}

void TestClipboardPayloadsAndCachePolicy() {
    // 1. DROPFILES binary structure
    const std::wstring path = L"C:\\Temp\\LivePin_20261222_001500.gif";
    const auto drop = livepin::BuildDropFilesPayload({path});
    LP_EXPECT_TRUE(drop.size() == 20u + (path.size() + 2u) * 2u);
    uint32_t pfiles = 0, fwide = 0;
    std::memcpy(&pfiles, drop.data(), 4u);
    std::memcpy(&fwide, drop.data() + 16u, 4u);
    LP_EXPECT_EQ(pfiles, 20u);
    LP_EXPECT_EQ(fwide, 1u);
    // Double NUL at end
    LP_EXPECT_EQ(drop[drop.size() - 4], 0u);
    LP_EXPECT_EQ(drop[drop.size() - 3], 0u);
    LP_EXPECT_EQ(drop[drop.size() - 2], 0u);
    LP_EXPECT_EQ(drop[drop.size() - 1], 0u);

    // 2. File URL percent encoding (spaces & CJK)
    const std::string url = livepin::FilePathToFileUrl(L"C:\\My Clips\\测试.gif");
    LP_EXPECT_EQ(url, std::string("file:///C:/My%20Clips/%E6%B5%8B%E8%AF%95.gif"));

    // 3. CF_HTML exact byte offsets
    const std::string frag = livepin::BuildGifImgFragment(path, 640, 480);
    const std::string cf = livepin::BuildCfHtmlPayload(frag);
    size_t sh = 0, eh = 0, sf = 0, ef = 0;
    LP_EXPECT_EQ(
        std::sscanf(cf.c_str(), "Version:0.9\r\nStartHTML:%zu\r\nEndHTML:%zu\r\nStartFragment:%zu\r\nEndFragment:%zu\r\n",
                    &sh, &eh, &sf, &ef),
        4);
    LP_EXPECT_EQ(eh, cf.size());
    LP_EXPECT_EQ(cf.substr(sf, ef - sf), frag);
    LP_EXPECT_TRUE(cf.substr(sh, 6) == "<html>");

    // 4. Naming, byte formatting & chronological cache eviction (preserving foreign files)
    LP_EXPECT_EQ(livepin::FormatClipFileName(2026, 12, 22, 9, 5, 3), std::wstring(L"LivePin_20261222_090503.gif"));
    LP_EXPECT_EQ(livepin::FormatByteSizeShort(642u * 1024u), std::wstring(L"642 KB"));
    const std::vector<std::wstring> files = {
        L"LivePin_20261222_000003.gif",
        L"notes.txt",
        L"LivePin_20261222_000001.gif",
        L"LivePin_20261222_000004.gif",
        L"LivePin_20261222_000002.gif",
        L"other.gif"
    };
    const auto evict = livepin::SelectClipsToEvict(files, 2u);
    LP_EXPECT_EQ(evict.size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(evict[0], std::wstring(L"LivePin_20261222_000001.gif"));
    LP_EXPECT_EQ(evict[1], std::wstring(L"LivePin_20261222_000002.gif"));
}

static LRESULT CALLBACK ColorBoxWndProc(HWND h, UINT m, WPARAM w, LPARAM l) noexcept {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = ::BeginPaint(h, &ps);
        RECT rc{};
        ::GetClientRect(h, &rc);
        const COLORREF c = static_cast<COLORREF>(::GetWindowLongPtrW(h, GWLP_USERDATA));
        livepin::UniqueBrush br(::CreateSolidBrush(c));
        ::FillRect(dc, &rc, br.Get());
        ::EndPaint(h, &ps);
        return 0;
    }
    return ::DefWindowProcW(h, m, w, l);
}

void TestLiveCaptureSessionAndMultiFormatClipboard() {
    HINSTANCE hi = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &ColorBoxWndProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"LivePin.TestGifColorBox.v1";
    ::RegisterClassExW(&wc);

    livepin::UniqueHwnd box(::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName, L"GifTestBox", WS_POPUP | WS_VISIBLE,
        140, 140, 160, 120, nullptr, nullptr, hi, nullptr));
    LP_EXPECT_TRUE(box.IsValid());
    ::SetWindowLongPtrW(box.Get(), GWLP_USERDATA, static_cast<LONG_PTR>(RGB(34, 197, 94)));
    ::InvalidateRect(box.Get(), nullptr, FALSE);
    ::UpdateWindow(box.Get());
    ::Sleep(60);

    // 1. Verify GDI capturer reads the exact bright green pixel RGB(34, 197, 94)
    const livepin::PhysicalRect region{160, 160, 120, 80};
    auto gdi_cap = livepin::CreateScreenCapturer(region, true);
    LP_EXPECT_TRUE(gdi_cap != nullptr);
    std::vector<uint8_t> buf(static_cast<size_t>(region.width) * static_cast<size_t>(region.height) * 4u, 0);
    LP_EXPECT_TRUE(gdi_cap->CaptureInto(buf.data(), region.width * 4).ok());
    const size_t mid = (static_cast<size_t>(region.height / 2) * static_cast<size_t>(region.width) +
                        static_cast<size_t>(region.width / 2)) * 4u;
    LP_EXPECT_TRUE(buf[mid + 1] > 170u && buf[mid + 2] < 60u);  // G > 170, R < 60

    // 2. End-to-end GifRecordingSession (2 colors over ~350 ms) + multi-format clipboard write
    auto dir_res = livepin::EnsureClipCacheDirectory();
    LP_EXPECT_TRUE(dir_res.ok());
    const std::wstring out_path = dir_res.value() + L"\\TestRun_Verify.gif";

    livepin::GifConfig cfg{};
    cfg.target_fps = 15;
    cfg.draw_cursor = false;
    cfg.draw_click_ripple = false;

    livepin::GifRecordingSession session;
    LP_EXPECT_TRUE(session.Start(region, cfg, out_path, nullptr, 0).ok());
    ::Sleep(160);
    ::SetWindowLongPtrW(box.Get(), GWLP_USERDATA, static_cast<LONG_PTR>(RGB(59, 130, 246)));
    ::InvalidateRect(box.Get(), nullptr, FALSE);
    ::UpdateWindow(box.Get());
    ::Sleep(180);

    session.RequestStop();
    const livepin::GifRecordingResult res = session.TakeResult();
    LP_EXPECT_TRUE(res.success);
    LP_EXPECT_TRUE(res.frames_captured >= 2u);
    LP_EXPECT_TRUE(res.frames_written >= 1u);
    LP_EXPECT_TRUE(res.gif_bytes.size() > 32u);
    LP_EXPECT_TRUE(std::memcmp(res.gif_bytes.data(), "GIF89a", 6u) == 0);
    LP_EXPECT_EQ(res.gif_bytes.back(), static_cast<uint8_t>(0x3Bu));
    LP_EXPECT_TRUE(res.finalize_ms < 300.0);

    std::printf(
        "[TELEMETRY] E2E GIF session: backend=%s, captured=%u, written=%u, merged=%u, bytes=%zu, finalize=%.1f ms\n",
        res.backend == livepin::CaptureBackend::kDxgiDuplication ? "DXGI" : "GDI",
        static_cast<unsigned>(res.frames_captured),
        static_cast<unsigned>(res.frames_written),
        static_cast<unsigned>(res.frames_merged),
        res.gif_bytes.size(),
        res.finalize_ms);

    // Verify single-transaction multi-format clipboard injection
    LP_EXPECT_TRUE(livepin::WriteGifToClipboard(box.Get(), res.file_path, res.gif_bytes, res.width, res.height).ok());
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(CF_HDROP) != FALSE);
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"HTML Format")) != FALSE);
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"image/gif")) != FALSE);
    LP_EXPECT_TRUE(::IsClipboardFormatAvailable(::RegisterClipboardFormatW(L"GIF")) != FALSE);

    ::DeleteFileW(out_path.c_str());

    // 3. Verify strict max output size circuit breaker keeps final GIF strictly <= limit
    const std::wstring cb_path = dir_res.value() + L"\\TestRun_SizeBreaker.gif";
    livepin::GifRecordingSession cb_session;
    constexpr uint64_t kStrictCapBytes = 420u;
    cb_session.SetMaxOutputBytesOverride(kStrictCapBytes);
    LP_EXPECT_TRUE(cb_session.Start(region, cfg, cb_path, nullptr, 0).ok());

    const COLORREF palette[5] = {
        RGB(239, 68, 68), RGB(245, 158, 11), RGB(16, 185, 129), RGB(59, 130, 246), RGB(168, 85, 247)
    };
    for (int i = 0; i < 14; ++i) {
        ::SetWindowLongPtrW(box.Get(), GWLP_USERDATA, static_cast<LONG_PTR>(palette[i % 5]));
        ::InvalidateRect(box.Get(), nullptr, FALSE);
        ::UpdateWindow(box.Get());
        ::Sleep(75);
    }
    const livepin::GifRecordingResult cb_res = cb_session.TakeResult();
    LP_EXPECT_TRUE(cb_res.success);
    LP_EXPECT_TRUE(cb_res.stopped_by_size_limit);
    LP_EXPECT_FALSE(cb_res.stopped_by_duration_limit);
    LP_EXPECT_TRUE(cb_res.gif_bytes.size() > 32u && cb_res.gif_bytes.size() <= kStrictCapBytes);
    LP_EXPECT_TRUE(std::memcmp(cb_res.gif_bytes.data(), "GIF89a", 6u) == 0);
    LP_EXPECT_EQ(cb_res.gif_bytes.back(), static_cast<uint8_t>(0x3Bu));
    ::DeleteFileW(cb_path.c_str());

    // 4. Rapid start + immediate Cancel/Destroy stress test (must never deadlock or UAF)
    for (int i = 0; i < 6; ++i) {
        const std::wstring cancel_path = dir_res.value() + L"\\TestRun_CancelStress.gif";
        livepin::GifRecordingSession s;
        LP_EXPECT_TRUE(s.Start(region, cfg, cancel_path, nullptr, 0).ok());
        ::Sleep(25);
        s.Cancel();
        // Destructor joins/detaches safely without writing a file
        ::DeleteFileW(cancel_path.c_str());
    }
}

}  // namespace

int main() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    TestSpscRingSingleAndThreaded();
    TestClipboardPayloadsAndCachePolicy();
    TestLiveCaptureSessionAndMultiFormatClipboard();
    return livepin_test::FinalizeSuite("test_gif_pipeline");
}
