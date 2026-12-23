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
    if (!ocr_manager_) {
        ocr_manager_ = std::make_shared<OcrEngineManager>();
    }
    ocr_manager_->SetModelsDirectory(models_dir);
    initialized_ = true;
    return Status::Ok();
}

void StickySessionManager::Shutdown() noexcept {
    CloseAllSessions();
    if (ocr_manager_) {
        ocr_manager_->Unload();
    }
    d2d_shared_.Shutdown();
    notify_hwnd_ = nullptr;
    initialized_ = false;
}

void StickySessionManager::SetStateChangedCallback(StateChangedCallback callback) {
    on_state_changed_ = std::move(callback);
}

void StickySessionManager::SetPrivacySyncCallback(PrivacySyncCallback callback) {
    on_privacy_sync_ = std::move(callback);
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
    if (selection.HasCapturedImage() &&
        selection.captured_width == rect.width &&
        selection.captured_height == rect.height) {
        return CreateFromBgra(rect, selection.captured_bgra, rect.width, rect.height, app_config);
    }

    auto capturer = CreateScreenCapturer(rect, true);  // fast, synchronous GDI snapshot of selected rect
    if (!capturer) {
        return Result<uint32_t>::Err(ErrorCode::kSystemApiFailure, "Failed to initialize sticky screen capturer");
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(rect.width) * static_cast<size_t>(rect.height) * 4u, 0);
    if (Status cap_st = capturer->CaptureInto(pixels.data(), rect.width * 4); !cap_st.ok()) {
        return Result<uint32_t>::FromStatus(cap_st);
    }
    return CreateFromBgra(rect, std::move(pixels), rect.width, rect.height, app_config);
}

Result<uint32_t> StickySessionManager::CreateFromBgra(
    const PhysicalRect& source_rect,
    std::vector<uint8_t> bgra_pixels,
    int32_t width,
    int32_t height,
    const AppConfig& app_config,
    uint32_t recent_capture_id) {
    if (!initialized_) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "StickySessionManager not initialized");
    }
    if (width <= 0 || height <= 0 ||
        bgra_pixels.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
        return Result<uint32_t>::Err(ErrorCode::kInvalidArgument, "Invalid BGRA image for Live Sticky");
    }

    const uint32_t id = next_session_id_++;
    StickyCreateOptions opts{};
    opts.session_id = id;
    opts.recent_capture_id = recent_capture_id;
    opts.source_rect = source_rect;
    opts.bgra_pixels = std::move(bgra_pixels);
    opts.image_width = width;
    opts.image_height = height;
    opts.snap_threshold_px = app_config.pip.snap_threshold_px;

    auto sticky = std::make_unique<LiveStickyWindow>();
    Status st = sticky->Create(
        hinstance_,
        &d2d_shared_,
        ocr_manager_,
        std::move(opts),
        [this](uint32_t sid, bool close_all) {
            if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_)) {
                ::PostMessageW(
                    notify_hwnd_,
                    kMsgDeferredCloseSticky,
                    static_cast<WPARAM>(sid),
                    close_all ? 1 : 0);
            }
        },
        on_privacy_sync_);
    if (!st.ok()) {
        return Result<uint32_t>::FromStatus(st);
    }

    LIVEPIN_LOG_INFO(
        "Sticky",
        "Created LiveSticky session #%u (%dx%d)",
        static_cast<unsigned>(id),
        static_cast<int>(width),
        static_cast<int>(height));

    sessions_.push_back(std::move(sticky));
    if (all_hidden_) {
        all_hidden_ = false;
        SetAllWindowsHidden(false);
    }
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
    if (sessions_.empty() && ocr_manager_) {
        // Reclaim OCR runtime memory cleanly when all sticky cards are closed!
        ocr_manager_->Unload();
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
    if (ocr_manager_) {
        ocr_manager_->Unload();
    }
    LIVEPIN_LOG_INFO("Sticky", "Closed all LiveSticky sessions");
    NotifyStateChanged();
}

void StickySessionManager::SetAllWindowsHidden(bool hidden) noexcept {
    all_hidden_ = hidden;
    for (auto& s : sessions_) {
        s->SetHiddenByBossKey(hidden);
    }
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
