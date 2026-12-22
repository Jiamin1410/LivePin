#ifndef LIVEPIN_PIP_PIP_SESSION_MANAGER_H_
#define LIVEPIN_PIP_PIP_SESSION_MANAGER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "livepin/core/json_config.h"
#include "livepin/core/selector_model.h"
#include "livepin/core/status.h"
#include "livepin/pip/live_pip_window.h"

namespace livepin {

class PipSessionManager {
public:
    using StateChangedCallback = std::function<void()>;

    PipSessionManager() = default;
    ~PipSessionManager() noexcept;

    PipSessionManager(const PipSessionManager&) = delete;
    PipSessionManager& operator=(const PipSessionManager&) = delete;

    Status Initialize(HINSTANCE hinstance, HWND notify_hwnd);
    void Shutdown() noexcept;

    void SetStateChangedCallback(StateChangedCallback callback);
    void SetFrameActionCallback(LivePipWindow::FrameActionCallback callback);
    void SetWatchAlertCallback(LivePipWindow::WatchAlertCallback callback);

    // Spawns a new floating Live PiP window from the user's region selection.
    Result<uint32_t> CreateSession(
        const SelectionOutcome& selection,
        const PipConfig& pip_config);

    void CloseSession(uint32_t session_id) noexcept;
    void CloseAllSessions() noexcept;
    size_t DisableAllClickThrough() noexcept;
    void SetAllWindowsHidden(bool hidden) noexcept;
    bool AreWindowsHidden() const noexcept { return all_hidden_; }

    // Dispatches deferred session close or WinEvent source-state notifications on UI thread.
    bool HandleHostMessage(UINT msg, WPARAM wparam, LPARAM lparam);

    size_t ActiveSessionCount() const noexcept { return sessions_.size(); }
    size_t ClickThroughSessionCount() const noexcept;
    const std::vector<std::unique_ptr<LivePipWindow>>& Sessions() const noexcept {
        return sessions_;
    }

    static constexpr UINT kMsgDeferredCloseSession = WM_APP + 20;
    static constexpr UINT kMsgSourceWindowEvent = WM_APP + 21;

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hook,
        DWORD event,
        HWND hwnd,
        LONG id_object,
        LONG id_child,
        DWORD event_thread,
        DWORD event_time) noexcept;

    void InstallWinEventHooksIfNeeded() noexcept;
    void UninstallWinEventHooks() noexcept;
    void NotifyStateChanged();

    static PipSessionManager* active_instance_;

    HINSTANCE hinstance_ = nullptr;
    HWND notify_hwnd_ = nullptr;
    HWINEVENTHOOK hook_destroy_location_ = nullptr;
    HWINEVENTHOOK hook_minimize_ = nullptr;
    uint32_t next_session_id_ = 1;
    std::vector<std::unique_ptr<LivePipWindow>> sessions_;
    StateChangedCallback on_state_changed_;
    LivePipWindow::FrameActionCallback on_frame_action_;
    LivePipWindow::WatchAlertCallback on_watch_alert_;
    bool all_hidden_ = false;
    bool initialized_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_PIP_PIP_SESSION_MANAGER_H_
