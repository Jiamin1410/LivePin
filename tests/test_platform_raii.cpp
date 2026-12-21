#include "livepin/platform/raii_handles.h"

#include <string>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/win32_dpi.h"
#include "test_harness.h"

namespace {

class MockComObject final : public IUnknown {
public:
    explicit MockComObject(int* live_counter) noexcept
        : ref_count_(1), live_counter_(live_counter) {
        ++(*live_counter_);
    }

    ~MockComObject() {
        --(*live_counter_);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (riid == IID_IUnknown) {
            *ppv = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const long next = --ref_count_;
        if (next == 0) {
            delete this;
        }
        return static_cast<ULONG>(next);
    }

    long RefCount() const noexcept { return ref_count_; }

private:
    long ref_count_;
    int* live_counter_;
};

void TestComPtrZeroLeakSemantics() {
    int live_objects = 0;
    {
        livepin::ComPtr<MockComObject> p1;
        p1.Attach(new MockComObject(&live_objects));
        LP_EXPECT_EQ(live_objects, 1);
        LP_EXPECT_EQ(p1->RefCount(), 1L);

        livepin::ComPtr<MockComObject> p2(p1);
        LP_EXPECT_EQ(p1->RefCount(), 2L);

        livepin::ComPtr<MockComObject> p3(std::move(p2));
        LP_EXPECT_FALSE(static_cast<bool>(p2));
        LP_EXPECT_EQ(p3->RefCount(), 2L);

        MockComObject** slot = p1.ReleaseAndGetAddressOf();
        LP_EXPECT_TRUE(slot != nullptr && *slot == nullptr);
        LP_EXPECT_EQ(p3->RefCount(), 1L);
    }
    LP_EXPECT_EQ(live_objects, 0);
}

struct MockHandleTraits {
    static inline int close_calls = 0;
    static intptr_t Invalid() noexcept { return 0; }
    static bool IsValid(intptr_t h) noexcept { return h != 0; }
    static void Close(intptr_t /*h*/) noexcept { ++close_calls; }
};

void TestUniqueWinHandleDeterministicLifecycle() {
    MockHandleTraits::close_calls = 0;
    {
        using MockUniqueHandle = livepin::UniqueWinHandle<intptr_t, MockHandleTraits>;
        MockUniqueHandle h1(101);
        LP_EXPECT_TRUE(h1.IsValid());

        MockUniqueHandle h2(std::move(h1));
        LP_EXPECT_FALSE(h1.IsValid());
        LP_EXPECT_EQ(h2.Get(), static_cast<intptr_t>(101));
        LP_EXPECT_EQ(MockHandleTraits::close_calls, 0);

        h2.Reset(202);
        LP_EXPECT_EQ(MockHandleTraits::close_calls, 1);

        MockUniqueHandle h3(303);
        h3 = std::move(h2);
        LP_EXPECT_EQ(MockHandleTraits::close_calls, 2);

        const intptr_t released = h3.Release();
        LP_EXPECT_EQ(released, static_cast<intptr_t>(202));
        LP_EXPECT_FALSE(h3.IsValid());
    }
    LP_EXPECT_EQ(MockHandleTraits::close_calls, 2);
}

void TestGdiAndUserHandleZeroLeak() {
    auto run_allocation_batch = []() {
        for (int i = 0; i < 200; ++i) {
            livepin::UniqueBrush brush(::CreateSolidBrush(RGB(40, 128, 64)));
            livepin::UniquePen pen(::CreatePen(PS_SOLID, 1, RGB(10, 20, 30)));
            livepin::UniqueBitmap bmp(::CreateBitmap(32, 32, 1, 32, nullptr));
            livepin::UniqueMemoryDc mem_dc(::CreateCompatibleDC(nullptr));
            livepin::UniqueMenu menu(::CreatePopupMenu());
            livepin::UniqueKernelHandle ev(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
            LP_EXPECT_TRUE(brush.IsValid());
            LP_EXPECT_TRUE(pen.IsValid());
            LP_EXPECT_TRUE(bmp.IsValid());
            LP_EXPECT_TRUE(mem_dc.IsValid());
            LP_EXPECT_TRUE(menu.IsValid());
            LP_EXPECT_TRUE(ev.IsValid());
        }
        ::GdiFlush();
    };

    // Pass 1 reaches Windows GDI/USER internal lookaside cache steady-state
    run_allocation_batch();
    const DWORD gdi_steady_before = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user_steady_before = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    // Pass 2 allocates & destroys another 800 GDI + 200 USER + 200 Kernel handles; delta must be 0
    run_allocation_batch();
    const DWORD gdi_steady_after = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user_steady_after = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    LP_EXPECT_EQ(gdi_steady_after, gdi_steady_before);
    LP_EXPECT_EQ(user_steady_after, user_steady_before);
}

void TestStructuredLoggerAndDpiEnumeration() {
    livepin::EnablePerMonitorDpiAwarenessV2();
    const uint32_t sys_dpi = livepin::QuerySystemDpi();
    LP_EXPECT_TRUE(sys_dpi >= 96u && sys_dpi <= 480u);

    const auto monitors = livepin::EnumerateDisplayMonitors();
    LP_EXPECT_TRUE(!monitors.empty());
    if (!monitors.empty()) {
        LP_EXPECT_FALSE(monitors[0].bounds.IsEmpty());
    }

    wchar_t temp_dir[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, temp_dir);
    const std::wstring log_wpath = std::wstring(temp_dir) + L"livepin_unit_test_" +
                                   std::to_wstring(::GetCurrentProcessId()) + L".log";
    const std::string log_u8 = livepin::WideToUtf8Lossy(log_wpath);

    auto& logger = livepin::Logger::Instance();
    logger.SetDebugOutputEnabled(false);
    logger.SetMinLevel(livepin::LogLevel::kDebug);
    LP_EXPECT_TRUE(logger.ConfigureFileSink(log_u8, 4096).ok());

    LIVEPIN_LOG_INFO("UnitTest", "Structured logger test value=%d", 42);
    LIVEPIN_LOG_WIN32("UnitTest", "OpenClipboard", ERROR_ACCESS_DENIED);
    LIVEPIN_LOG_HRESULT("UnitTest", "D2D1CreateFactory", static_cast<int32_t>(0x80070005u));
    logger.Shutdown();

    const DWORD attrs = ::GetFileAttributesW(log_wpath.c_str());
    LP_EXPECT_TRUE(attrs != INVALID_FILE_ATTRIBUTES);
    ::DeleteFileW(log_wpath.c_str());
}

}  // namespace

int main() {
    TestComPtrZeroLeakSemantics();
    TestUniqueWinHandleDeterministicLifecycle();
    TestGdiAndUserHandleZeroLeak();
    TestStructuredLoggerAndDpiEnumeration();
    return livepin_test::FinalizeSuite("test_platform_raii");
}
