#ifndef LIVEPIN_PIP_LIVE_PIP_WINDOW_H_
#define LIVEPIN_PIP_LIVE_PIP_WINDOW_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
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

struct PipFrameSnapshot {
    PhysicalRect screen_rect;
    std::vector<uint8_t> bgra_pixels;  // top-down width * height * 4
    int32_t width = 0;
    int32_t height = 0;
};

class LivePipWindow {
public:
    static constexpr int32_t kBorderThicknessPx = 2;

    using CloseRequestCallback = std::function<void(uint32_t session_id, bool close_all)>;
    using StateChangedCallback = std::function<void()>;
    using FrameActionCallback = std::function<void(uint32_t session_id, PipFrameSnapshot snapshot, bool convert_to_sticky)>;
    using WatchAlertCallback = std::function<void(uint32_t session_id, RegionWatchEvent event)>;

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
    PipWatchMode WatchMode() const noexcept { return watch_detector_.Mode(); }
    bool IsHiddenByBossKey() const noexcept { return hidden_by_boss_key_; }
    bool IsCaptureExclusionActive() const noexcept { return capture_exclusion_active_; }
    float CurrentScale() const noexcept { return scale_; }
    int32_t OpacityPercent() const noexcept { return opacity_percent_; }

    void SetFrameActionCallback(FrameActionCallback callback) { on_frame_action_ = std::move(callback); }
    void SetWatchAlertCallback(WatchAlertCallback callback) { on_watch_alert_ = std::move(callback); }

    void SetWatchMode(PipWatchMode mode) noexcept;
    void SetHiddenByBossKey(bool hidden) noexcept;
    void WakeSourceWindow() const noexcept;
    bool CaptureCurrentFrameBgra(PipFrameSnapshot* out_snapshot, bool allow_screen_fallback = true) const noexcept;
    void CopyCurrentFrameToClipboard() noexcept;
    void ConvertCurrentFrameToSticky() noexcept;

    // Called by PipSessionManager WinEventHook whenever source window moves, resizes,
    // minimizes, restores, or closes (zero polling when idle!).
    void RefreshSourceWindowState() noexcept;

private:
    static constexpr UINT kMsgWatchSampleReady = WM_APP + 0x330;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    bool InitializeDwmProjection() noexcept;
    bool WantNoRedirectionSurface() const noexcept;
    bool ApplyCaptureExclusion(bool log_on_failure) noexcept;
    void MoveOutsideSourceRectIfPossible() noexcept;
    COLORREF CurrentBorderColor() const noexcept;
    void UpdateNativeBorderColor() noexcept;
    Status CreateHostWindow(
        const PhysicalRect& bounds,
        bool use_no_redirection,
        bool use_layered_atomic = false) noexcept;
    void ActivateFallbackSurface(const PhysicalRect& bounds) noexcept;
    bool DowngradeFallbackFromUlw(const PhysicalRect& bounds) noexcept;
    void RepaintFallbackSurface() noexcept;
    bool EnsureSurfaceMatchesState() noexcept;
    void SyncDwmThumbnailProperties() noexcept;
    void SyncDwmThumbnailToClientSize(int32_t cw, int32_t ch) noexcept;
    void ResizeDwmWindowSmooth(const PhysicalRect& current_bounds, const PhysicalRect& target_bounds) noexcept;
    void ResizeFallbackWindowSmooth(const PhysicalRect& current_bounds, const PhysicalRect& target_bounds) noexcept;
    void PresentFallbackAtomic(const PhysicalRect& target_bounds, bool wait_for_vsync = false) noexcept;
    void StartOrStopFallbackTimer() noexcept;
    void StartOrStopWatchTimer() noexcept;
    void EnsureWatchWorkerStarted() noexcept;
    void StopWatchWorker() noexcept;
    void RunWatchTick() noexcept;
    void HandleWatchSampleReady() noexcept;
    void ProcessWatchSample(int32_t width, int32_t height, std::vector<uint8_t> sample_bgra) noexcept;
    static DWORD WINAPI WatchWorkerProc(LPVOID param) noexcept;
    void TriggerAlertBorderPulse() noexcept;
    // Returns true if captured screen region pixels changed since last frame.
    bool CaptureFallbackFrame() noexcept;

    void PaintWindow(HDC hdc) noexcept;
    void PaintContentToDc(HDC target_dc, int cw, int ch) noexcept;
    void PaintBorderStripsOnly(HDC hdc, int cw, int ch) const noexcept;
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
    struct PendingFallbackResizeBlit {
        bool active = false;
        int32_t width = 0;
        int32_t height = 0;
    };

    bool hidden_by_boss_key_ = false;
    bool using_no_redirection_ = false;
    bool using_layered_atomic_ = false;
    bool fallback_ulw_downgraded_ = false;
    bool capture_exclusion_active_ = false;
    bool self_capture_detected_ = false;
    bool user_repositioned_ = false;
    int self_capture_probe_ticks_remaining_ = 0;
    int32_t nc_delta_w_ = 0;
    int32_t nc_delta_h_ = 0;
    bool timer_armed_ = false;
    bool watch_timer_armed_ = false;
    bool watch_stagger_pending_ = false;
    bool pulse_timer_armed_ = false;
    int pulse_steps_remaining_ = 0;
    bool pulse_highlight_on_ = false;
    PendingDwmResizeSync pending_dwm_sync_;
    PendingFallbackResizeBlit pending_fallback_blit_;

    struct WatchWorkerState {
        std::atomic<bool> stop_requested{false};
        std::atomic<bool> task_pending{false};
        std::atomic<bool> busy{false};
        UniqueKernelHandle wake_event;

        SrwLock lock;
        HWND source_hwnd = nullptr;
        HWND target_hwnd = nullptr;
        NormalizedSubRect normalized_crop{};
        uint64_t request_generation = 0;

        bool has_result = false;
        uint64_t result_generation = 0;
        int32_t sample_w = 0;
        int32_t sample_h = 0;
        std::vector<uint8_t> sample_bgra;
    };

    // Region change watch state (allocated only while watch mode != kOff)
    RegionWatchDetector watch_detector_;
    std::vector<uint8_t> watch_prev_pixels_;
    PhysicalSize watch_prev_size_;
    uint64_t watch_generation_ = 0;
    std::shared_ptr<WatchWorkerState> watch_state_;
    UniqueKernelHandle watch_thread_;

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
    std::vector<uint8_t> pre_show_baseline_pixels_;

    // Offscreen double-buffer for flicker-free atomic WM_PAINT presentation
    UniqueMemoryDc paint_back_dc_;
    UniqueBitmap paint_back_bmp_;
    PhysicalSize paint_back_size_;

    CloseRequestCallback on_close_request_;
    StateChangedCallback on_state_changed_;
    FrameActionCallback on_frame_action_;
    WatchAlertCallback on_watch_alert_;
};

}  // namespace livepin

#endif  // LIVEPIN_PIP_LIVE_PIP_WINDOW_H_
