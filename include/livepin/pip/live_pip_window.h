#ifndef LIVEPIN_PIP_LIVE_PIP_WINDOW_H_
#define LIVEPIN_PIP_LIVE_PIP_WINDOW_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/pip_math.h"
#include "livepin/core/selector_model.h"
#include "livepin/core/status.h"
#include "livepin/platform/dwm_thumbnail.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

enum class PipProjectionMode : uint8_t {
    kDwmWindowThumbnail = 0,  // Zero-CPU DWM GPU compositor live window sub-region
    kFixedScreenCapture = 1   // Fallback: fixed screen-coordinate live sampler (30 FPS)
};

enum class PipSourceState : uint8_t {
    kActive = 0,
    kSourceMinimized = 1,
    kSourceClosed = 2
};

struct PipWindowCreateOptions {
    uint32_t session_id = 0;
    SelectionOutcome selection;
    int32_t snap_threshold_px = 12;
    int32_t default_opacity_percent = 100;
};

class LivePipWindow {
public:
    static constexpr int32_t kBorderThicknessPx = 2;

    using CloseRequestCallback = std::function<void(uint32_t session_id, bool close_all)>;
    using StateChangedCallback = std::function<void()>;

    LivePipWindow() = default;
    ~LivePipWindow() noexcept;

    LivePipWindow(const LivePipWindow&) = delete;
    LivePipWindow& operator=(const LivePipWindow&) = delete;

    static Status EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept;

    Status Create(
        HINSTANCE hinstance,
        const PipWindowCreateOptions& options,
        CloseRequestCallback on_close_request,
        StateChangedCallback on_state_changed = {});

    void Destroy() noexcept;

    uint32_t SessionId() const noexcept { return session_id_; }
    HWND Hwnd() const noexcept { return hwnd_.Get(); }
    HWND SourceHwnd() const noexcept { return source_hwnd_; }
    PipProjectionMode ProjectionMode() const noexcept { return mode_; }
    PipSourceState SourceState() const noexcept { return source_state_; }
    bool IsClickThrough() const noexcept { return click_through_; }
    float CurrentScale() const noexcept { return scale_; }
    int32_t OpacityPercent() const noexcept { return opacity_percent_; }

    void SetClickThrough(bool enabled) noexcept;
    void SwitchProjectionMode(PipProjectionMode new_mode) noexcept;
    void ResetScaleAndOpacity() noexcept;
    void WakeSourceWindow() const noexcept;

    // Called by PipSessionManager WinEventHook whenever source window moves, resizes,
    // minimizes, restores, or closes (zero polling when idle!).
    void RefreshSourceWindowState() noexcept;

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    bool InitializeDwmProjection() noexcept;
    bool WantNoRedirectionSurface() const noexcept;
    Status CreateHostWindow(const PhysicalRect& bounds, bool use_no_redirection) noexcept;
    void ActivateFallbackSurface(const PhysicalRect& bounds) noexcept;
    bool EnsureSurfaceMatchesState() noexcept;
    void SyncDwmThumbnailProperties() noexcept;
    void SyncDwmThumbnailToClientSize(int32_t cw, int32_t ch) noexcept;
    void ResizeDwmWindowSmooth(const PhysicalRect& current_bounds, const PhysicalRect& target_bounds) noexcept;
    void StartOrStopFallbackTimer() noexcept;
    // Returns true if captured screen region pixels changed since last frame.
    bool CaptureFallbackFrame() noexcept;

    void PaintWindow(HDC hdc) noexcept;
    void PaintContentToDc(HDC target_dc, int cw, int ch) noexcept;
    void PaintBorderStripsOnly(HDC hdc, int cw, int ch) const noexcept;
    void PresentFallbackAtomic(const PhysicalRect& target_bounds) noexcept;
    void ShowContextMenu(POINT screen_pt) noexcept;
    void ApplyWindowAlpha() noexcept;
    PhysicalRect CurrentMonitorWorkArea() const noexcept;

    uint32_t session_id_ = 0;
    HINSTANCE hinstance_ = nullptr;
    UniqueHwnd hwnd_;
    HWND source_hwnd_ = nullptr;

    PipProjectionMode mode_ = PipProjectionMode::kDwmWindowThumbnail;
    PipSourceState source_state_ = PipSourceState::kActive;
    UniqueDwmThumbnail dwm_thumbnail_;

    PhysicalRect fixed_screen_source_rect_;
    NormalizedSubRect normalized_crop_;
    PhysicalSize base_content_size_;
    float scale_ = 1.0f;
    int32_t opacity_percent_ = 100;
    int32_t snap_threshold_px_ = 12;
    struct PendingDwmResizeSync {
        bool active = false;
        bool has_thumb_update = false;
        PhysicalRect src_crop;
        PhysicalRect dst_rect;
        uint8_t opacity = 255;
        bool visible = true;
    };

    bool click_through_ = false;
    bool using_no_redirection_ = false;
    int32_t nc_delta_w_ = 0;
    int32_t nc_delta_h_ = 0;
    bool timer_armed_ = false;
    PendingDwmResizeSync pending_dwm_sync_;

    // Drag state
    bool dragging_ = false;
    PhysicalPoint drag_start_cursor_;
    PhysicalRect drag_start_window_;

    // Fallback screen capture DIB & frame-delta buffer (allocated only in kFixedScreenCapture mode)
    UniqueMemoryDc fallback_dc_;
    UniqueBitmap fallback_bmp_;
    uint8_t* fallback_pixels_ = nullptr;
    PhysicalSize fallback_bmp_size_;
    std::vector<uint8_t> prev_fallback_pixels_;

    // Offscreen double-buffer for flicker-free atomic WM_PAINT presentation
    UniqueMemoryDc paint_back_dc_;
    UniqueBitmap paint_back_bmp_;
    PhysicalSize paint_back_size_;

    CloseRequestCallback on_close_request_;
    StateChangedCallback on_state_changed_;
};

}  // namespace livepin

#endif  // LIVEPIN_PIP_LIVE_PIP_WINDOW_H_
