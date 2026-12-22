#include "livepin/sticky/sticky_session_manager.h"

#include <algorithm>

#include "livepin/gif/screen_capturer.h"
#include "livepin/platform/logger.h"

namespace livepin {

StickySessionManager::~StickySessionManager() noexcept {
    Shutdown();
}

Status StickySessionManager::Initialize(
    HINSTANCE hinstance,
    HWND notify_hwnd,
    const std::wstring& models_dir) {
    if (hinstance == nullptr || notify_hwnd == nullptr || !::IsWindow(notify_hwnd)) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid StickySessionManager init arguments");
    }
    if (Status d2d_st = d2d_shared_.EnsureInitialized(); !d2d_st.ok()) {
        return d2d_st;
    }
    hinstance_ = hinstance;
    notify_hwnd_ = notify_hwnd;
    ocr_manager_.SetModelsDirectory(models_dir);
    initialized_ = true;
    return Status::Ok();
}

void StickySessionManager::Shutdown() noexcept {
    CloseAllSessions();
    ocr_manager_.Unload();
    d2d_shared_.Shutdown();
    notify_hwnd_ = nullptr;
    initialized_ = false;
}

void StickySessionManager::SetStateChangedCallback(StateChangedCallback callback) {
    on_state_changed_ = std::move(callback);
}

void StickySessionManager::UpdateTranslationConfig(const TranslationConfig& cfg) {
    for (auto& s : sessions_) {
        s->UpdateTranslationConfig(cfg);
    }
}

Result<uint32_t> StickySessionManager::CreateFromRegion(
    const SelectionOutcome& selection,
    const AppConfig& app_config) {
    if (!initialized_) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "StickySessionManager not initialized");
    }
    if (selection.selection_rect.IsEmpty()) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "Empty selection rectangle for Live Sticky");
    }

    const PhysicalRect& rect = selection.selection_rect;
    auto capturer = CreateScreenCapturer(rect, true);  // fast, synchronous GDI snapshot of selected rect
    if (!capturer) {
        return Result<uint32_t>::Err(ErrorCode::kSystemApiFailure, "Failed to initialize sticky screen capturer");
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(rect.width) * static_cast<size_t>(rect.height) * 4u, 0);
    if (Status cap_st = capturer->CaptureInto(pixels.data(), rect.width * 4); !cap_st.ok()) {
        return Result<uint32_t>::FromStatus(cap_st);
    }

    const uint32_t id = next_session_id_++;
    StickyCreateOptions opts{};
    opts.session_id = id;
    opts.source_rect = rect;
    opts.bgra_pixels = std::move(pixels);
    opts.image_width = rect.width;
    opts.image_height = rect.height;
    opts.snap_threshold_px = app_config.pip.snap_threshold_px;
    opts.translation_config = app_config.translation;

    auto sticky = std::make_unique<LiveStickyWindow>();
    Status st = sticky->Create(
        hinstance_,
        &d2d_shared_,
        &ocr_manager_,
        std::move(opts),
        [this](uint32_t sid, bool close_all) {
            if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_)) {
                ::PostMessageW(
                    notify_hwnd_,
                    kMsgDeferredCloseSticky,
                    static_cast<WPARAM>(sid),
                    close_all ? 1 : 0);
            }
        });
    if (!st.ok()) {
        return Result<uint32_t>::FromStatus(st);
    }

    LIVEPIN_LOG_INFO(
        "Sticky",
        "Created LiveSticky session #%u (%dx%d)",
        static_cast<unsigned>(id),
        static_cast<int>(rect.width),
        static_cast<int>(rect.height));

    sessions_.push_back(std::move(sticky));
    NotifyStateChanged();
    return Result<uint32_t>::Ok(id);
}

void StickySessionManager::CloseSession(uint32_t session_id) noexcept {
    const auto it = std::find_if(
        sessions_.begin(),
        sessions_.end(),
        [session_id](const std::unique_ptr<LiveStickyWindow>& w) {
            return w->SessionId() == session_id;
        });
    if (it == sessions_.end()) {
        return;
    }
    (*it)->Destroy();
    sessions_.erase(it);
    LIVEPIN_LOG_INFO(
        "Sticky",
        "Closed LiveSticky session #%u (remaining=%u)",
        static_cast<unsigned>(session_id),
        static_cast<unsigned>(sessions_.size()));
    if (sessions_.empty()) {
        // Reclaim OCR runtime memory cleanly when all sticky cards are closed!
        ocr_manager_.Unload();
    }
    NotifyStateChanged();
}

void StickySessionManager::CloseAllSessions() noexcept {
    if (sessions_.empty()) {
        return;
    }
    for (auto& s : sessions_) {
        s->Destroy();
    }
    sessions_.clear();
    ocr_manager_.Unload();
    LIVEPIN_LOG_INFO("Sticky", "Closed all LiveSticky sessions");
    NotifyStateChanged();
}

bool StickySessionManager::HandleHostMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == kMsgDeferredCloseSticky) {
        if (lparam != 0) {
            CloseAllSessions();
        } else {
            CloseSession(static_cast<uint32_t>(wparam));
        }
        return true;
    }
    return false;
}

void StickySessionManager::NotifyStateChanged() {
    if (on_state_changed_) {
        on_state_changed_(sessions_.size());
    }
}

}  // namespace livepin
