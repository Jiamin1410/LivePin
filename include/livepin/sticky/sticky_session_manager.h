#ifndef LIVEPIN_STICKY_STICKY_SESSION_MANAGER_H_
#define LIVEPIN_STICKY_STICKY_SESSION_MANAGER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "livepin/core/json_config.h"
#include "livepin/core/selector_model.h"
#include "livepin/core/status.h"
#include "livepin/overlay/d2d_resources.h"
#include "livepin/sticky/live_sticky_window.h"
#include "livepin/sticky/ocr_engine.h"

namespace livepin {

class StickySessionManager {
public:
    static constexpr UINT kMsgDeferredCloseSticky = WM_APP + 0x420;

    using StateChangedCallback = std::function<void(size_t active_count)>;
    using PrivacySyncCallback = LiveStickyWindow::PrivacySyncCallback;

    StickySessionManager() = default;
    ~StickySessionManager() noexcept;
    StickySessionManager(const StickySessionManager&) = delete;
    StickySessionManager& operator=(const StickySessionManager&) = delete;

    Status Initialize(
        HINSTANCE hinstance,
        HWND notify_hwnd,
        const std::wstring& models_dir);
    void Shutdown() noexcept;

    void SetStateChangedCallback(StateChangedCallback callback);
    void SetPrivacySyncCallback(PrivacySyncCallback callback);

    Result<uint32_t> CreateFromRegion(
        const SelectionOutcome& selection,
        const AppConfig& app_config);

    Result<uint32_t> CreateFromBgra(
        const PhysicalRect& source_rect,
        std::vector<uint8_t> bgra_pixels,
        int32_t width,
        int32_t height,
        const AppConfig& app_config,
        uint32_t recent_capture_id = 0);

    void CloseSession(uint32_t session_id) noexcept;
    void CloseAllSessions() noexcept;
    void SetAllWindowsHidden(bool hidden) noexcept;
    bool AreWindowsHidden() const noexcept { return all_hidden_; }
    size_t ActiveSessionCount() const noexcept { return sessions_.size(); }

    bool HandleHostMessage(UINT msg, WPARAM wparam, LPARAM lparam);

private:
    void NotifyStateChanged();

    HINSTANCE hinstance_ = nullptr;
    HWND notify_hwnd_ = nullptr;
    D2dSharedResources d2d_shared_;
    std::shared_ptr<OcrEngineManager> ocr_manager_ = std::make_shared<OcrEngineManager>();
    std::vector<std::unique_ptr<LiveStickyWindow>> sessions_;
    uint32_t next_session_id_ = 1;
    StateChangedCallback on_state_changed_;
    PrivacySyncCallback on_privacy_sync_;
    bool all_hidden_ = false;
    bool initialized_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_STICKY_STICKY_SESSION_MANAGER_H_
