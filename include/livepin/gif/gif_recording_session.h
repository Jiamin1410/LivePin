#ifndef LIVEPIN_GIF_GIF_RECORDING_SESSION_H_
#define LIVEPIN_GIF_GIF_RECORDING_SESSION_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/json_config.h"
#include "livepin/core/status.h"
#include "livepin/gif/frame_ring.h"
#include "livepin/gif/screen_capturer.h"
#include "livepin/platform/raii_handles.h"

struct gif_encoder;

namespace livepin {

struct GifRecordingResult {
    bool success = false;
    std::string error_message;
    std::wstring file_path;
    std::vector<uint8_t> gif_bytes;
    int32_t width = 0;
    int32_t height = 0;
    double duration_s = 0.0;
    uint32_t frames_captured = 0;
    uint32_t frames_written = 0;
    uint32_t frames_merged = 0;
    uint32_t frames_dropped = 0;
    double finalize_ms = 0.0;  // stop request -> file written
    bool stopped_by_size_limit = false;
    bool stopped_by_duration_limit = false;
    CaptureBackend backend = CaptureBackend::kGdiBitBlt;
};

// Two-thread recording pipeline: capture thread (high-resolution waitable timer) pushes frames
// into an SPSC ring; encoder thread incrementally encodes them. When finished (stop or max
// duration), the encoder thread writes the file and posts `completion_msg` to `notify_hwnd`.
class GifRecordingSession {
public:
    static constexpr uint32_t kMaxDurationMs = 120000;

    GifRecordingSession() = default;
    ~GifRecordingSession() noexcept;
    GifRecordingSession(const GifRecordingSession&) = delete;
    GifRecordingSession& operator=(const GifRecordingSession&) = delete;

    Status Start(
        const PhysicalRect& region,
        const GifConfig& config,
        const std::wstring& output_path,
        HWND notify_hwnd,
        UINT completion_msg);

    void RequestStop() noexcept;   // keep frames, produce GIF
    void Cancel() noexcept;        // discard everything, no file
    // Optional test hook to lower the byte circuit breaker without generating a 25 MB file.
    void SetMaxOutputBytesOverride(uint64_t bytes) noexcept { max_output_bytes_override_ = bytes; }
    // Joins worker threads (blocking) and returns the result. Call after completion_msg.
    GifRecordingResult TakeResult() noexcept;

    bool IsActive() const noexcept { return active_; }
    double ElapsedSeconds() const noexcept;
    CaptureBackend Backend() const noexcept { return backend_; }

private:
    static DWORD WINAPI CaptureThreadProc(LPVOID param) noexcept;
    static DWORD WINAPI EncodeThreadProc(LPVOID param) noexcept;
    void RunCapture() noexcept;
    void RunEncode() noexcept;
    uint32_t NowMs() const noexcept;
    void JoinThreads() noexcept;

    PhysicalRect region_;
    GifConfig config_;
    std::wstring output_path_;
    HWND notify_hwnd_ = nullptr;
    UINT completion_msg_ = 0;
    CaptureBackend backend_ = CaptureBackend::kGdiBitBlt;

    std::unique_ptr<IScreenCapturer> capturer_;
    SpscFrameRing ring_;
    UniqueKernelHandle capture_thread_;
    UniqueKernelHandle encode_thread_;
    UniqueKernelHandle frame_ready_event_;
    LARGE_INTEGER qpc_freq_{};
    LARGE_INTEGER qpc_start_{};

    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> capture_done_{false};
    std::atomic<uint32_t> frames_captured_{0};
    std::atomic<uint32_t> frames_dropped_{0};
    std::atomic<uint32_t> last_timestamp_ms_{0};
    std::atomic<uint32_t> stop_request_ms_{0};
    std::atomic<bool> size_limit_hit_{false};
    std::atomic<bool> duration_limit_hit_{false};
    uint64_t max_output_bytes_ = 25u * 1024u * 1024u;
    uint64_t max_output_bytes_override_ = 0;
    bool active_ = false;
    GifRecordingResult result_;
};

}  // namespace livepin

#endif  // LIVEPIN_GIF_GIF_RECORDING_SESSION_H_
