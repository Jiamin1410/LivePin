#ifndef LIVEPIN_GIF_GIF_RECORDER_CONTROLLER_H_
#define LIVEPIN_GIF_GIF_RECORDER_CONTROLLER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/json_config.h"
#include "livepin/core/status.h"
#include "livepin/gif/gif_recorder_hud.h"
#include "livepin/gif/gif_recording_session.h"

namespace livepin {

// Writes CF_HDROP + Preferred DropEffect + "HTML Format" + "image/gif" + "GIF" in ONE
// clipboard transaction. Retries OpenClipboard briefly if another process holds it.
Status WriteGifToClipboard(
    HWND owner_hwnd,
    const std::wstring& gif_path,
    const std::vector<uint8_t>& gif_bytes,
    int32_t width,
    int32_t height) noexcept;

// %TEMP%\LivePin\Clips (created on demand).
Result<std::wstring> EnsureClipCacheDirectory() noexcept;
// Deletes the oldest LivePin_*.gif so that at most keep_count remain.
size_t RotateClipCache(const std::wstring& directory, size_t keep_count) noexcept;

// Orchestrates HUD + recording session + clipboard delivery on the UI thread.
class GifRecorderController {
public:
    static constexpr UINT kMsgRecordingFinished = WM_APP + 0x330;
    static constexpr UINT kMsgStopRequested = WM_APP + 0x331;
    static constexpr UINT kMsgCancelRequested = WM_APP + 0x332;

    using StateChangedCallback = std::function<void(bool recording)>;

    GifRecorderController() = default;
    ~GifRecorderController() noexcept;
    GifRecorderController(const GifRecorderController&) = delete;
    GifRecorderController& operator=(const GifRecorderController&) = delete;

    Status Initialize(HINSTANCE hinstance, HWND notify_hwnd) noexcept;
    void Shutdown() noexcept;
    void SetStateChangedCallback(StateChangedCallback callback);

    Status StartRecording(const PhysicalRect& region, const GifConfig& config);
    void StopRecording() noexcept;
    void CancelRecording() noexcept;
    bool IsRecording() const noexcept;

    bool HandleHostMessage(UINT msg, WPARAM wparam, LPARAM lparam);

private:
    void OnRecordingFinished();

    HINSTANCE hinstance_ = nullptr;
    HWND notify_hwnd_ = nullptr;
    GifRecorderHud hud_;
    std::unique_ptr<GifRecordingSession> session_;
    std::wstring clips_dir_;
    size_t max_cached_clips_ = 20;
    bool cancelled_ = false;
    StateChangedCallback on_state_changed_;
};

}  // namespace livepin

#endif  // LIVEPIN_GIF_GIF_RECORDER_CONTROLLER_H_
