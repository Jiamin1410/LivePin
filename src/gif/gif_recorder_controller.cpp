#include "livepin/gif/gif_recorder_controller.h"

#include <algorithm>
#include <cstdio>

#include "livepin/core/clip_payload.h"
#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"

namespace livepin {

GifRecorderController::~GifRecorderController() noexcept {
    Shutdown();
}

Status GifRecorderController::Initialize(HINSTANCE hinstance, HWND notify_hwnd) noexcept {
    if (hinstance == nullptr || notify_hwnd == nullptr || !::IsWindow(notify_hwnd)) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid GifRecorderController init arguments");
    }
    hinstance_ = hinstance;
    notify_hwnd_ = notify_hwnd;
    if (Status hud_st = hud_.Initialize(hinstance_); !hud_st.ok()) {
        return hud_st;
    }
    hud_.SetCallbacks(
        [this]() -> double {
            return session_ ? session_->ElapsedSeconds() : 0.0;
        },
        [this]() {
            if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_)) {
                ::PostMessageW(notify_hwnd_, kMsgStopRequested, 0, 0);
            }
        },
        [this]() {
            if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_)) {
                ::PostMessageW(notify_hwnd_, kMsgCancelRequested, 0, 0);
            }
        });
    return Status::Ok();
}

void GifRecorderController::Shutdown() noexcept {
    if (session_) {
        session_->Cancel();
        (void)session_->TakeResult();
        session_.reset();
    }
    hud_.Shutdown();
}

void GifRecorderController::SetStateChangedCallback(StateChangedCallback callback) {
    on_state_changed_ = std::move(callback);
}

bool GifRecorderController::IsRecording() const noexcept {
    return session_ != nullptr && session_->IsActive();
}

Status GifRecorderController::StartRecording(const PhysicalRect& region, const GifConfig& config) {
    if (IsRecording()) {
        return Status::Error(ErrorCode::kAlreadyExists, "GIF recording already in progress");
    }
    if (region.IsEmpty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Empty region for GIF recording");
    }

    auto dir_res = EnsureClipCacheDirectory();
    if (!dir_res.ok()) {
        return dir_res.status();
    }
    clips_dir_ = dir_res.TakeValue();
    max_cached_clips_ = static_cast<size_t>(std::clamp(config.max_cached_clips, 1, 200));

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    const std::wstring filename = FormatClipFileName(
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const std::wstring full_path = clips_dir_ + L"\\" + filename;

    cancelled_ = false;
    session_ = std::make_unique<GifRecordingSession>();
    Status start_st = session_->Start(region, config, full_path, notify_hwnd_, kMsgRecordingFinished);
    if (!start_st.ok()) {
        session_.reset();
        return start_st;
    }

    if (Status hud_st = hud_.ShowRecording(region); !hud_st.ok()) {
        LIVEPIN_LOG_WARN("GIF", "HUD show warning: %s", hud_st.message.c_str());
    }
    if (on_state_changed_) {
        on_state_changed_(true);
    }
    return Status::Ok();
}

void GifRecorderController::StopRecording() noexcept {
    if (!session_) {
        return;
    }
    hud_.ShowEncoding();
    session_->RequestStop();
}

void GifRecorderController::CancelRecording() noexcept {
    if (!session_) {
        return;
    }
    cancelled_ = true;
    hud_.Hide();
    session_->Cancel();
}

bool GifRecorderController::HandleHostMessage(UINT msg, WPARAM /*wparam*/, LPARAM /*lparam*/) {
    if (msg == kMsgStopRequested) {
        StopRecording();
        return true;
    }
    if (msg == kMsgCancelRequested) {
        CancelRecording();
        return true;
    }
    if (msg == kMsgRecordingFinished) {
        OnRecordingFinished();
        return true;
    }
    return false;
}

void GifRecorderController::OnRecordingFinished() {
    if (!session_) {
        return;
    }
    GifRecordingResult res = session_->TakeResult();
    session_.reset();

    if (on_state_changed_) {
        on_state_changed_(false);
    }

    if (cancelled_) {
        hud_.Hide();
        LIVEPIN_LOG_INFO("GIF", "GIF recording cancelled by user");
        return;
    }

    if (!res.success) {
        LIVEPIN_LOG_ERROR("GIF", "GIF recording failed: %s", res.error_message.c_str());
        hud_.ShowCompletion(Tr(L"GIF \u5F55\u5236\u5931\u8D25", L"GIF recording failed"), false, 2200);
        return;
    }

    const Status clip_st = WriteGifToClipboard(
        notify_hwnd_, res.file_path, res.gif_bytes, res.width, res.height);
    const size_t evicted = RotateClipCache(clips_dir_, max_cached_clips_);

    const std::string utf8_path = WideToUtf8Lossy(res.file_path);
    LIVEPIN_LOG_INFO(
        "GIF",
        "GIF ready: %s (%zu bytes, %.2fs, captured=%u, written=%u, merged=%u, dropped=%u, finalize=%.1fms, evicted=%zu)",
        utf8_path.c_str(),
        res.gif_bytes.size(),
        res.duration_s,
        static_cast<unsigned>(res.frames_captured),
        static_cast<unsigned>(res.frames_written),
        static_cast<unsigned>(res.frames_merged),
        static_cast<unsigned>(res.frames_dropped),
        res.finalize_ms,
        evicted);

    if (!clip_st.ok()) {
        LIVEPIN_LOG_WARN("GIF", "Clipboard injection failed: %s", clip_st.message.c_str());
        hud_.ShowCompletion(Tr(L"GIF \u5DF2\u4FDD\u5B58\uFF0C\u4F46\u526A\u8D34\u677F\u5199\u5165\u5931\u8D25", L"GIF saved, clipboard write failed"), false, 2500);
        return;
    }

    const std::wstring size_str = FormatByteSizeShort(static_cast<uint64_t>(res.gif_bytes.size()));
    wchar_t toast[160]{};
    UINT visible_ms = 1800;
    if (res.stopped_by_size_limit) {
        LIVEPIN_LOG_INFO("GIF", "Auto-stopped by max file size circuit breaker (%zu bytes)", res.gif_bytes.size());
        std::swprintf(
            toast, sizeof(toast) / sizeof(toast[0]),
            Tr(L"\u2713 \u5DF2\u8FBE\u4F53\u79EF\u4E0A\u9650\uFF0CGIF \u5DF2\u5B58\u526A\u8D34\u677F (%ls \u00B7 %.1fs)",
               L"\u2713 Size cap reached; GIF copied (%ls \u00B7 %.1fs)"),
            size_str.c_str(),
            res.duration_s);
        visible_ms = 2600;
    } else if (res.stopped_by_duration_limit) {
        LIVEPIN_LOG_INFO("GIF", "Auto-stopped by max recording duration limit (%.1fs)", res.duration_s);
        std::swprintf(
            toast, sizeof(toast) / sizeof(toast[0]),
            Tr(L"\u2713 \u5DF2\u8FBE\u65F6\u957F\u4E0A\u9650\uFF0CGIF \u5DF2\u5B58\u526A\u8D34\u677F (%ls \u00B7 %.1fs)",
               L"\u2713 Duration limit reached; GIF copied (%ls \u00B7 %.1fs)"),
            size_str.c_str(),
            res.duration_s);
        visible_ms = 2600;
    } else {
        std::swprintf(
            toast, sizeof(toast) / sizeof(toast[0]),
            Tr(L"\u2713 GIF \u5DF2\u5B58\u5165\u526A\u8D34\u677F (%ls \u00B7 %.1fs)",
               L"\u2713 GIF copied to clipboard (%ls \u00B7 %.1fs)"),
            size_str.c_str(),
            res.duration_s);
    }
    hud_.ShowCompletion(toast, true, visible_ms);
}

}  // namespace livepin
