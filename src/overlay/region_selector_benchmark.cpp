#include "livepin/overlay/region_selector_overlay.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace livepin {

Result<SelectorBenchmarkReport> RegionSelectorOverlay::RunBenchmarkCycles(uint32_t cycles) {
    if (!initialized_ || cycles == 0) {
        return Result<SelectorBenchmarkReport>::Err(
            ErrorCode::kInvalidArgument,
            "Invalid benchmark parameters");
    }

    // Warm-up cycle 0 loads system graphics driver DLL pages to measure steady-state leak & latency
    double warmup_ms = 0.0;
    if (Status st = Activate(SelectorEntryIntent::kUnifiedPrompt, &warmup_ms); !st.ok()) {
        return Result<SelectorBenchmarkReport>::FromStatus(st);
    }
    DismissSession(false);

    MSG msg{};
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    ::GdiFlush();

    SelectorBenchmarkReport report{};
    report.gdi_handles_before = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    report.user_handles_before = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    std::vector<double> samples;
    samples.reserve(cycles);
    double sum_ms = 0.0;

    for (uint32_t i = 0; i < cycles; ++i) {
        // Allow previous cycle's async GPU/DWM composition to settle (simulating real hotkey wakeup from idle)
        ::Sleep(16);
        double frame_ms = 0.0;
        if (Status st = Activate(SelectorEntryIntent::kUnifiedPrompt, &frame_ms); !st.ok()) {
            DismissSession(false);
            return Result<SelectorBenchmarkReport>::FromStatus(st);
        }

        // Exercise synthetic cursor hover + drag + toolbar layout + second D2D frame render
        const PhysicalPoint mid{
            virtual_bounds_.x + virtual_bounds_.width / 3,
            virtual_bounds_.y + virtual_bounds_.height / 3};
        state_.OnMouseMove(mid);
        state_.OnLeftButtonDown(mid, ActiveCursorDpiScale());
        state_.OnMouseMove({mid.x + 240, mid.y + 160});
        state_.OnLeftButtonUp({mid.x + 240, mid.y + 160}, true);
        RenderFrame();

        DismissSession(false);
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        samples.push_back(frame_ms);
        sum_ms += frame_ms;
        if (frame_ms > report.max_wakeup_ms) {
            report.max_wakeup_ms = frame_ms;
        }
    }

    ::GdiFlush();
    std::sort(samples.begin(), samples.end());

    report.cycles_executed = cycles;
    report.avg_wakeup_ms = sum_ms / static_cast<double>(cycles);
    const size_t p95_idx = std::min(
        samples.size() - 1,
        static_cast<size_t>(std::ceil(static_cast<double>(samples.size()) * 0.95)) - 1);
    report.p95_wakeup_ms = samples[p95_idx];
    report.gdi_handles_after = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    report.user_handles_after = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);

    return Result<SelectorBenchmarkReport>::Ok(report);
}

}  // namespace livepin
