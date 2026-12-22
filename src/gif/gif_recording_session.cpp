#include "livepin/gif/gif_recording_session.h"

#include <algorithm>
#include <cstring>

#include "livepin/gif/gif_encoder.h"
#include "livepin/platform/logger.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace livepin {
namespace {

bool WriteBytesToFileAtomic(const std::wstring& path, const uint8_t* data, size_t size) noexcept {
    UniqueKernelHandle file(::CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file.IsValid()) {
        return false;
    }
    size_t written_total = 0;
    while (written_total < size) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - written_total, 4u * 1024u * 1024u));
        DWORD written = 0;
        if (!::WriteFile(file.Get(), data + written_total, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        written_total += written;
    }
    return true;
}

UniqueKernelHandle CreatePrecisionTimer() noexcept {
    // Prefer Win10 1803+ high-resolution waitable timer, falling back to classic timer.
    using CreateExFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    HMODULE k32 = ::GetModuleHandleW(L"kernel32.dll");
    if (k32 != nullptr) {
        auto fn = reinterpret_cast<CreateExFn>(
            reinterpret_cast<void*>(::GetProcAddress(k32, "CreateWaitableTimerExW")));
        if (fn != nullptr) {
            HANDLE h = fn(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (h != nullptr) {
                return UniqueKernelHandle(h);
            }
        }
    }
    return UniqueKernelHandle(::CreateWaitableTimerW(nullptr, FALSE, nullptr));
}

}  // namespace

uint32_t GifRecordingSession::SharedState::NowMs() const noexcept {
    if (qpc_freq.QuadPart <= 0) {
        return 0;
    }
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    const int64_t ticks = std::max<int64_t>(0, now.QuadPart - qpc_start.QuadPart);
    return static_cast<uint32_t>((ticks * 1000LL) / qpc_freq.QuadPart);
}

GifRecordingSession::~GifRecordingSession() noexcept {
    Cancel();
    JoinThreads();
}

Status GifRecordingSession::Start(
    const PhysicalRect& region,
    const GifConfig& config,
    const std::wstring& output_path,
    HWND notify_hwnd,
    UINT completion_msg) {
    if (active_) {
        return Status::Error(ErrorCode::kAlreadyExists, "A GIF recording session is already active");
    }
    if (region.IsEmpty() || output_path.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Invalid region or output path for GIF recording");
    }

    auto st = std::make_shared<SharedState>();
    st->region = region;
    st->config = config;
    st->config.target_fps = std::clamp(st->config.target_fps, 5, 30);
    st->config.max_file_size_mb = std::clamp(st->config.max_file_size_mb, 1, 200);
    st->max_output_bytes = (max_output_bytes_override_ > 0)
        ? max_output_bytes_override_
        : (static_cast<uint64_t>(st->config.max_file_size_mb) * 1024u * 1024u);
    st->output_path = output_path;
    st->notify_hwnd = notify_hwnd;
    st->completion_msg = completion_msg;

    st->capturer = CreateScreenCapturer(st->region, false);
    if (!st->capturer) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to initialize screen capturer");
    }
    st->backend = st->capturer->Backend();
    backend_ = st->backend;

    const size_t frame_bytes = static_cast<size_t>(st->region.width) * static_cast<size_t>(st->region.height) * 4u;
    // Dynamic ring slot budget (cap ~48 MiB, 3..7 slots) to keep 4K captures lightweight.
    constexpr size_t kRingBudgetBytes = 48u * 1024u * 1024u;
    const size_t slot_count = std::clamp<size_t>(
        (frame_bytes > 0) ? (kRingBudgetBytes / frame_bytes) : 7u,
        3u,
        7u);
    if (!st->ring.Initialize(slot_count, frame_bytes)) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to allocate SPSC GIF frame ring");
    }

    st->frame_ready_event.Reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!st->frame_ready_event.IsValid()) {
        return Status::Error(ErrorCode::kSystemApiFailure, "CreateEventW failed", ::GetLastError());
    }

    ::QueryPerformanceFrequency(&st->qpc_freq);
    ::QueryPerformanceCounter(&st->qpc_start);

    state_ = st;

    auto* enc_arg = new std::shared_ptr<SharedState>(st);
    encode_thread_.Reset(::CreateThread(nullptr, 0, &GifRecordingSession::EncodeThreadProc, enc_arg, 0, nullptr));
    if (!encode_thread_.IsValid()) {
        delete enc_arg;
        state_.reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to spawn GIF encode thread", ::GetLastError());
    }

    auto* cap_arg = new std::shared_ptr<SharedState>(st);
    capture_thread_.Reset(::CreateThread(nullptr, 0, &GifRecordingSession::CaptureThreadProc, cap_arg, 0, nullptr));
    if (!capture_thread_.IsValid()) {
        delete cap_arg;
        st->capture_done.store(true, std::memory_order_release);
        st->cancel_requested.store(true, std::memory_order_release);
        ::SetEvent(st->frame_ready_event.Get());
        JoinThreads();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to spawn GIF capture thread", ::GetLastError());
    }

    active_ = true;
    LIVEPIN_LOG_INFO(
        "GIF",
        "Started Instant GIF recording (%dx%d @ %dfps, ring=%zu slots, backend=%s)",
        static_cast<int>(st->region.width),
        static_cast<int>(st->region.height),
        static_cast<int>(st->config.target_fps),
        slot_count,
        st->backend == CaptureBackend::kDxgiDuplication ? "DXGI" : "GDI");
    return Status::Ok();
}

void GifRecordingSession::RequestStop() noexcept {
    if (!active_ || !state_) {
        return;
    }
    uint32_t expected = 0;
    (void)state_->stop_request_ms.compare_exchange_strong(expected, state_->NowMs(), std::memory_order_acq_rel);
    state_->stop_requested.store(true, std::memory_order_release);
}

void GifRecordingSession::Cancel() noexcept {
    if (!active_ || !state_) {
        return;
    }
    state_->cancel_requested.store(true, std::memory_order_release);
    state_->stop_requested.store(true, std::memory_order_release);
    if (state_->frame_ready_event.IsValid()) {
        ::SetEvent(state_->frame_ready_event.Get());
    }
}

void GifRecordingSession::JoinThreads() noexcept {
    bool all_joined = true;
    if (capture_thread_.IsValid()) {
        const DWORD rc = ::WaitForSingleObject(capture_thread_.Get(), 5000);
        if (rc != WAIT_OBJECT_0) {
            all_joined = false;
            LIVEPIN_LOG_WARN("GIF", "Capture thread wait timed out (rc=%lu); detaching shared state safely", static_cast<unsigned long>(rc));
        }
        capture_thread_.Reset();
    }
    if (encode_thread_.IsValid()) {
        const DWORD rc = ::WaitForSingleObject(encode_thread_.Get(), 10000);
        if (rc != WAIT_OBJECT_0) {
            all_joined = false;
            LIVEPIN_LOG_WARN("GIF", "Encode thread wait timed out (rc=%lu); detaching shared state safely", static_cast<unsigned long>(rc));
        }
        encode_thread_.Reset();
    }
    if (all_joined && state_) {
        state_->capturer.reset();
        state_->frame_ready_event.Reset();
    }
    active_ = false;
}

GifRecordingResult GifRecordingSession::TakeResult() noexcept {
    JoinThreads();
    GifRecordingResult out;
    if (state_) {
        {
            ScopedSrwLock g(state_->result_lock);
            out = std::move(state_->result);
        }
        state_.reset();  // Releases ring buffer memory immediately when workers have exited
    }
    return out;
}

double GifRecordingSession::ElapsedSeconds() const noexcept {
    if (!active_ || !state_ || state_->qpc_freq.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(state_->NowMs()) / 1000.0;
}

DWORD WINAPI GifRecordingSession::CaptureThreadProc(LPVOID param) noexcept {
    std::unique_ptr<std::shared_ptr<SharedState>> holder(static_cast<std::shared_ptr<SharedState>*>(param));
    if (holder && *holder) {
        RunCapture(*holder);
    }
    return 0;
}

DWORD WINAPI GifRecordingSession::EncodeThreadProc(LPVOID param) noexcept {
    std::unique_ptr<std::shared_ptr<SharedState>> holder(static_cast<std::shared_ptr<SharedState>*>(param));
    if (holder && *holder) {
        RunEncode(*holder);
    }
    return 0;
}

void GifRecordingSession::RunCapture(const std::shared_ptr<SharedState>& st) noexcept {
    const int32_t stride = st->region.width * 4;
    const bool need_overlay = st->config.draw_cursor || st->config.draw_click_ripple;

    UniqueMemoryDc overlay_dc;
    UniqueBitmap overlay_bmp;
    uint8_t* overlay_bits = nullptr;
    CursorOverlayPainter painter;
    painter.Configure(st->config.draw_cursor, st->config.draw_click_ripple);

    if (need_overlay) {
        ScopedWindowDc sdc(nullptr);
        if (sdc.IsValid()) {
            overlay_dc.Reset(::CreateCompatibleDC(sdc.Get()));
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = st->region.width;
            bmi.bmiHeader.biHeight = -st->region.height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* raw = nullptr;
            overlay_bmp.Reset(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
            overlay_bits = static_cast<uint8_t*>(raw);
        }
    }

    UniqueKernelHandle timer = CreatePrecisionTimer();
    const double frame_interval_ms = 1000.0 / static_cast<double>(st->config.target_fps);
    uint64_t tick_index = 0;

    while (!st->stop_requested.load(std::memory_order_acquire)) {
        const uint32_t ts_ms = st->NowMs();
        if (ts_ms >= kMaxDurationMs) {
            st->duration_limit_hit.store(true, std::memory_order_release);
            uint32_t expected = 0;
            (void)st->stop_request_ms.compare_exchange_strong(expected, ts_ms, std::memory_order_acq_rel);
            st->stop_requested.store(true, std::memory_order_release);
            break;
        }

        SpscFrameRing::Slot* slot = st->ring.BeginWrite();
        if (slot != nullptr) {
            const bool use_overlay_buf = (need_overlay && overlay_dc.IsValid() && overlay_bmp.IsValid() && overlay_bits != nullptr);
            uint8_t* target = use_overlay_buf ? overlay_bits : slot->pixels.data();
            Status cap_st = st->capturer->CaptureInto(target, stride);
            if (!cap_st.ok() && st->capturer->Backend() == CaptureBackend::kDxgiDuplication) {
                LIVEPIN_LOG_WARN("GIF", "DXGI capture lost (%s); switching to GDI fallback", cap_st.message.c_str());
                auto gdi = CreateScreenCapturer(st->region, true);
                if (gdi) {
                    st->capturer = std::move(gdi);
                    st->backend = CaptureBackend::kGdiBitBlt;
                    cap_st = st->capturer->CaptureInto(target, stride);
                }
            }

            if (cap_st.ok()) {
                if (use_overlay_buf) {
                    HGDIOBJ old_bmp = ::SelectObject(overlay_dc.Get(), overlay_bmp.Get());
                    painter.Paint(overlay_dc.Get(), st->region, ts_ms);
                    ::SelectObject(overlay_dc.Get(), old_bmp);
                    ::GdiFlush();
                    std::memcpy(slot->pixels.data(), overlay_bits, slot->pixels.size());
                }
                slot->timestamp_ms = ts_ms;
                st->ring.CommitWrite();
                st->frames_captured.fetch_add(1u, std::memory_order_relaxed);
                st->last_timestamp_ms.store(ts_ms, std::memory_order_release);
                ::SetEvent(st->frame_ready_event.Get());
            }
        } else {
            st->frames_dropped.fetch_add(1u, std::memory_order_relaxed);
        }

        tick_index++;
        const double next_target_ms = static_cast<double>(tick_index) * frame_interval_ms;
        const double now_ms = static_cast<double>(st->NowMs());
        const double wait_ms = next_target_ms - now_ms;
        if (wait_ms > 1.0 && !st->stop_requested.load(std::memory_order_acquire)) {
            if (timer.IsValid()) {
                LARGE_INTEGER due{};
                due.QuadPart = -static_cast<LONGLONG>(wait_ms * 10000.0);
                if (::SetWaitableTimer(timer.Get(), &due, 0, nullptr, nullptr, FALSE)) {
                    ::WaitForSingleObject(timer.Get(), static_cast<DWORD>(wait_ms) + 20u);
                }
            } else {
                ::Sleep(static_cast<DWORD>(wait_ms));
            }
        }
    }

    st->capture_done.store(true, std::memory_order_release);
    ::SetEvent(st->frame_ready_event.Get());
}

void GifRecordingSession::RunEncode(const std::shared_ptr<SharedState>& st) noexcept {
    gif_encoder_options opts{st->region.width, st->region.height, 0, st->max_output_bytes};
    gif_encoder* enc = gif_encoder_create(&opts);
    const int32_t stride = st->region.width * 4;

    GifRecordingResult local_res{};
    if (enc == nullptr) {
        local_res.success = false;
        local_res.error_message = "Failed to initialize GIF encoder";
    }

    while (true) {
        if (st->cancel_requested.load(std::memory_order_acquire)) {
            break;
        }
        const SpscFrameRing::Slot* slot = st->ring.BeginRead();
        if (slot != nullptr) {
            if (enc != nullptr) {
                const gif_result add_res = gif_encoder_add_frame(enc, slot->pixels.data(), stride, slot->timestamp_ms);
                if (add_res == GIF_ERR_SIZE_LIMIT) {
                    st->size_limit_hit.store(true, std::memory_order_release);
                    uint32_t expected = 0;
                    (void)st->stop_request_ms.compare_exchange_strong(expected, st->NowMs(), std::memory_order_acq_rel);
                    st->stop_requested.store(true, std::memory_order_release);
                    st->ring.EndRead();
                    break;
                }
            }
            st->ring.EndRead();
            continue;
        }
        if (st->capture_done.load(std::memory_order_acquire)) {
            break;
        }
        ::WaitForSingleObject(st->frame_ready_event.Get(), 20);
    }

    if (enc != nullptr && !st->cancel_requested.load(std::memory_order_acquire)) {
        const uint32_t end_ts = std::max(st->NowMs(), st->last_timestamp_ms.load(std::memory_order_acquire) + 20u);
        const gif_result fin = gif_encoder_finish(enc, end_ts);
        gif_encoder_stats stats{};
        gif_encoder_get_stats(enc, &stats);
        size_t gif_size = 0;
        const uint8_t* gif_ptr = gif_encoder_data(enc, &gif_size);

        local_res.width = st->region.width;
        local_res.height = st->region.height;
        local_res.file_path = st->output_path;
        local_res.frames_captured = st->frames_captured.load(std::memory_order_relaxed);
        local_res.frames_written = stats.frames_written;
        local_res.frames_merged = stats.frames_merged;
        local_res.frames_dropped = st->frames_dropped.load(std::memory_order_relaxed);
        local_res.duration_s = static_cast<double>(stats.total_delay_cs) / 100.0;
        local_res.stopped_by_size_limit = st->size_limit_hit.load(std::memory_order_acquire) || (stats.hit_size_limit != 0);
        local_res.stopped_by_duration_limit = st->duration_limit_hit.load(std::memory_order_acquire);
        local_res.backend = st->backend;

        if (fin == GIF_OK && stats.frames_written > 0 && gif_ptr != nullptr && gif_size > 0) {
            if (WriteBytesToFileAtomic(st->output_path, gif_ptr, gif_size)) {
                local_res.gif_bytes.assign(gif_ptr, gif_ptr + gif_size);
                local_res.success = true;
            } else {
                local_res.success = false;
                local_res.error_message = "Failed to write GIF cache file";
            }
        } else {
            local_res.success = false;
            local_res.error_message = (stats.frames_written == 0) ? "No frames captured" : "GIF finalization failed";
        }
        const uint32_t stop_ms = st->stop_request_ms.load(std::memory_order_acquire);
        const uint32_t done_ms = st->NowMs();
        local_res.finalize_ms = (stop_ms > 0 && done_ms >= stop_ms) ? static_cast<double>(done_ms - stop_ms) : 0.0;
    }

    {
        ScopedSrwLock g(st->result_lock);
        st->result = std::move(local_res);
    }

    gif_encoder_destroy(enc);

    if (!st->cancel_requested.load(std::memory_order_acquire) &&
        st->notify_hwnd != nullptr && ::IsWindow(st->notify_hwnd) && st->completion_msg != 0) {
        ::PostMessageW(st->notify_hwnd, st->completion_msg, 0, 0);
    }
}

}  // namespace livepin
