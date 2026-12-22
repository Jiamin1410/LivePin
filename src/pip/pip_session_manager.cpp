#include "livepin/pip/pip_session_manager.h"

#include <algorithm>
#include <cinttypes>

#include "livepin/platform/logger.h"

namespace livepin {

PipSessionManager* PipSessionManager::active_instance_ = nullptr;

PipSessionManager::~PipSessionManager() noexcept {
    Shutdown();
}

Status PipSessionManager::Initialize(HINSTANCE hinstance, HWND notify_hwnd) {
    if (notify_hwnd == nullptr || !::IsWindow(notify_hwnd)) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid notify HWND for PipSessionManager");
    }
    hinstance_ = hinstance;
    notify_hwnd_ = notify_hwnd;
    active_instance_ = this;
    initialized_ = true;
    return Status::Ok();
}

void PipSessionManager::Shutdown() noexcept {
    CloseAllSessions();
    UninstallWinEventHooks();
    if (active_instance_ == this) {
        active_instance_ = nullptr;
    }
    notify_hwnd_ = nullptr;
    initialized_ = false;
}

void PipSessionManager::SetStateChangedCallback(StateChangedCallback callback) {
    on_state_changed_ = std::move(callback);
}

void PipSessionManager::SetFrameActionCallback(LivePipWindow::FrameActionCallback callback) {
    on_frame_action_ = std::move(callback);
}

void PipSessionManager::SetWatchAlertCallback(LivePipWindow::WatchAlertCallback callback) {
    on_watch_alert_ = std::move(callback);
}

Result<uint32_t> PipSessionManager::CreateSession(
    const SelectionOutcome& selection,
    const PipConfig& pip_config) {
    if (!initialized_) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "PipSessionManager not initialized");
    }
    if (selection.selection_rect.IsEmpty()) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "Empty selection rectangle");
    }

    const uint32_t id = next_session_id_++;
    PipWindowCreateOptions opts{};
    opts.session_id = id;
    opts.selection = selection;
    opts.snap_threshold_px = pip_config.snap_threshold_px;
    opts.default_opacity_percent = pip_config.default_opacity_percent;

    auto pip_win = std::make_unique<LivePipWindow>();
    if (on_frame_action_) {
        pip_win->SetFrameActionCallback(on_frame_action_);
    }
    if (on_watch_alert_) {
        pip_win->SetWatchAlertCallback(on_watch_alert_);
    }
    const Status st = pip_win->Create(
        hinstance_,
        opts,
        [this](uint32_t sid, bool close_all) {
            // Defer destruction via PostMessage so WndProc stack unwinds cleanly first
            if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_)) {
                ::PostMessageW(
                    notify_hwnd_,
                    kMsgDeferredCloseSession,
                    static_cast<WPARAM>(sid),
                    close_all ? 1 : 0);
            }
        },
        [this]() {
            NotifyStateChanged();
        });
    if (!st.ok()) {
        return Result<uint32_t>::FromStatus(st);
    }

    LIVEPIN_LOG_INFO(
        "PiP",
        "Created LivePiP session #%u (mode=%s, src_hwnd=0x%" PRIX64 ", size=%dx%d)",
        static_cast<unsigned>(id),
        pip_win->ProjectionMode() == PipProjectionMode::kDwmWindowThumbnail ? "DWM" : "ScreenFallback",
        selection.target_window_id,
        static_cast<int>(selection.selection_rect.width),
        static_cast<int>(selection.selection_rect.height));

    sessions_.push_back(std::move(pip_win));
    if (all_hidden_) {
        all_hidden_ = false;
        SetAllWindowsHidden(false);
    }
    InstallWinEventHooksIfNeeded();
    NotifyStateChanged();
    return Result<uint32_t>::Ok(id);
}

void PipSessionManager::CloseSession(uint32_t session_id) noexcept {
    const auto it = std::find_if(
        sessions_.begin(),
        sessions_.end(),
        [session_id](const std::unique_ptr<LivePipWindow>& w) {
            return w->SessionId() == session_id;
        });
    if (it == sessions_.end()) {
        return;
    }
    (*it)->Destroy();
    sessions_.erase(it);
    LIVEPIN_LOG_INFO(
        "PiP",
        "Closed LivePiP session #%u (remaining=%u)",
        static_cast<unsigned>(session_id),
        static_cast<unsigned>(sessions_.size()));

    if (sessions_.empty()) {
        UninstallWinEventHooks();
    }
    NotifyStateChanged();
}

void PipSessionManager::CloseAllSessions() noexcept {
    if (sessions_.empty()) {
        return;
    }
    for (auto& win : sessions_) {
        win->Destroy();
    }
    sessions_.clear();
    UninstallWinEventHooks();
    LIVEPIN_LOG_INFO("PiP", "Closed all LivePiP sessions");
    NotifyStateChanged();
}

size_t PipSessionManager::DisableAllClickThrough() noexcept {
    size_t restored = 0;
    for (auto& win : sessions_) {
        if (win->IsClickThrough()) {
            win->SetClickThrough(false);
            restored += 1;
        }
    }
    if (restored > 0) {
        NotifyStateChanged();
    }
    return restored;
}

void PipSessionManager::SetAllWindowsHidden(bool hidden) noexcept {
    all_hidden_ = hidden;
    for (auto& win : sessions_) {
        win->SetHiddenByBossKey(hidden);
    }
}

size_t PipSessionManager::ClickThroughSessionCount() const noexcept {
    size_t count = 0;
    for (const auto& win : sessions_) {
        if (win->IsClickThrough()) {
            count += 1;
        }
    }
    return count;
}

bool PipSessionManager::HandleHostMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == kMsgDeferredCloseSession) {
        if (lparam != 0) {
            CloseAllSessions();
        } else {
            CloseSession(static_cast<uint32_t>(wparam));
        }
        return true;
    }

    if (msg == kMsgSourceWindowEvent) {
        const HWND event_hwnd = reinterpret_cast<HWND>(wparam);
        for (auto& win : sessions_) {
            if (win->SourceHwnd() == event_hwnd) {
                win->RefreshSourceWindowState();
            }
        }
        NotifyStateChanged();
        return true;
    }

    return false;
}

void PipSessionManager::InstallWinEventHooksIfNeeded() noexcept {
    if (sessions_.empty()) {
        return;
    }
    constexpr DWORD kFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    if (hook_minimize_ == nullptr) {
        hook_minimize_ = ::SetWinEventHook(
            EVENT_SYSTEM_MINIMIZESTART,
            EVENT_SYSTEM_MINIMIZEEND,
            nullptr,
            &PipSessionManager::WinEventProc,
            0,
            0,
            kFlags);
    }
    if (hook_destroy_location_ == nullptr) {
        hook_destroy_location_ = ::SetWinEventHook(
            EVENT_OBJECT_DESTROY,
            EVENT_OBJECT_LOCATIONCHANGE,
            nullptr,
            &PipSessionManager::WinEventProc,
            0,
            0,
            kFlags);
    }
}

void PipSessionManager::UninstallWinEventHooks() noexcept {
    if (hook_minimize_ != nullptr) {
        ::UnhookWinEvent(hook_minimize_);
        hook_minimize_ = nullptr;
    }
    if (hook_destroy_location_ != nullptr) {
        ::UnhookWinEvent(hook_destroy_location_);
        hook_destroy_location_ = nullptr;
    }
}

void CALLBACK PipSessionManager::WinEventProc(
    HWINEVENTHOOK /*hook*/,
    DWORD event,
    HWND hwnd,
    LONG id_object,
    LONG id_child,
    DWORD /*event_thread*/,
    DWORD /*event_time*/) noexcept {
    if (id_object != OBJID_WINDOW || id_child != CHILDID_SELF || hwnd == nullptr) {
        return;
    }
    if (event != EVENT_OBJECT_DESTROY &&
        event != EVENT_OBJECT_LOCATIONCHANGE &&
        event != EVENT_SYSTEM_MINIMIZESTART &&
        event != EVENT_SYSTEM_MINIMIZEEND) {
        return;
    }

    PipSessionManager* mgr = active_instance_;
    if (mgr == nullptr || mgr->notify_hwnd_ == nullptr) {
        return;
    }

    for (const auto& win : mgr->sessions_) {
        if (win->SourceHwnd() == hwnd) {
            ::PostMessageW(
                mgr->notify_hwnd_,
                kMsgSourceWindowEvent,
                reinterpret_cast<WPARAM>(hwnd),
                static_cast<LPARAM>(event));
            break;
        }
    }
}

void PipSessionManager::NotifyStateChanged() {
    if (on_state_changed_) {
        on_state_changed_();
    }
}

}  // namespace livepin
