#ifndef LIVEPIN_OVERLAY_REGION_SELECTOR_OVERLAY_H_
#define LIVEPIN_OVERLAY_REGION_SELECTOR_OVERLAY_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/selector_model.h"
#include "livepin/core/status.h"
#include "livepin/overlay/d2d_resources.h"
#include "livepin/platform/desktop_snapshot.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

struct SelectorBenchmarkReport {
    uint32_t cycles_executed = 0;
    double avg_wakeup_ms = 0.0;
    double max_wakeup_ms = 0.0;
    double p95_wakeup_ms = 0.0;
    uint32_t gdi_handles_before = 0;
    uint32_t gdi_handles_after = 0;
    uint32_t user_handles_before = 0;
    uint32_t user_handles_after = 0;
};

class RegionSelectorOverlay {
public:
    using CompletionCallback = std::function<void(SelectionOutcome)>;

    RegionSelectorOverlay() = default;
    ~RegionSelectorOverlay() noexcept;

    RegionSelectorOverlay(const RegionSelectorOverlay&) = delete;
    RegionSelectorOverlay& operator=(const RegionSelectorOverlay&) = delete;

    Status Initialize(HINSTANCE hinstance);
    void Shutdown() noexcept;

    void SetCompletionCallback(CompletionCallback callback);

    // Activates the cross-monitor Direct2D region selector (< 15 ms wakeup target).
    // If already active, updates entry intent and brings overlay to foreground.
    Status Activate(SelectorEntryIntent intent, double* out_first_frame_ms = nullptr);
    void DismissSession(bool notify_cancel);
    bool IsActive() const noexcept { return session_active_; }
    HWND Hwnd() const noexcept { return overlay_hwnd_.Get(); }

    // Automated quality-gate benchmark: executes `cycles` full open -> snapshot ->
    // Z-order scan -> Direct2D render frame -> cancel teardowns and collects telemetry.
    Result<SelectorBenchmarkReport> RunBenchmarkCycles(uint32_t cycles);

private:
    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    Status EnsureRenderTarget(int32_t width_px, int32_t height_px) noexcept;
    void ReleaseSessionGpuAndCpuSurfaces() noexcept;
    void DispatchCompletedSelection();

    void RenderFrame() noexcept;
    void RenderFloatingToolbar(
        const FloatingToolbarLayout& toolbar,
        SelectorAction hovered_action,
        float dpi_scale) noexcept;
    void RenderCrosshairMagnifier(
        const MagnifierLayout& mag,
        PhysicalPoint cursor_screen,
        float dpi_scale) noexcept;

    float ActiveCursorDpiScale() const noexcept;
    const MonitorDescriptor& ActiveCursorMonitor() const noexcept;
    PhysicalPoint ClientToScreenPhysical(int32_t client_x, int32_t client_y) const noexcept;
    D2D1_RECT_F ScreenToClientD2dRect(const PhysicalRect& screen_rect) const noexcept;
    void UpdateCursorShape() noexcept;
    void CopyHoveredHexColorToClipboard() const noexcept;

    HINSTANCE hinstance_ = nullptr;
    ATOM class_atom_ = 0;
    UniqueHwnd overlay_hwnd_;
    bool initialized_ = false;
    bool session_active_ = false;

    D2dSharedResources d2d_shared_;
    ComPtr<ID2D1HwndRenderTarget> render_target_;
    ComPtr<ID2D1Bitmap> desktop_bitmap_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    int32_t rt_width_px_ = 0;
    int32_t rt_height_px_ = 0;
    int32_t bmp_width_px_ = 0;
    int32_t bmp_height_px_ = 0;

    std::vector<MonitorDescriptor> monitors_;
    MonitorDescriptor fallback_monitor_;
    PhysicalRect virtual_bounds_;
    DesktopSnapshot snapshot_;
    SelectorStateMachine state_;
    FloatingToolbarLayout current_toolbar_;
    CompletionCallback completion_callback_;
};

}  // namespace livepin

#endif  // LIVEPIN_OVERLAY_REGION_SELECTOR_OVERLAY_H_
