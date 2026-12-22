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

    region_ = region;
    config_ = config;
    config_.target_fps = std::clamp(config_.target_fps, 5, 30);
    config_.max_file_size_mb = std::clamp(config_.max_file_size_mb, 1, 200);
    max_output_bytes_ = (max_output_bytes_override_ > 0)
        ? max_output_bytes_override_
        : (static_cast<uint64_t>(config_.max_file_size_mb) * 1024u * 1024u);
    output_path_ = output_path;
    notify_hwnd_ = notify_hwnd;
    completion_msg_ = completion_msg;
    result_ = GifRecordingResult{};

    capturer_ = CreateScreenCapturer(region_, false);
    if (!capturer_) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to initialize screen capturer");
    }
    backend_ = capturer_->Backend();

    const size_t frame_bytes = static_cast<size_t>(region_.width) * static_cast<size_t>(region_.height) * 4u;
    if (!ring_.Initialize(7u, frame_bytes)) {  // 6 usable frame slots
        capturer_.reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to allocate SPSC GIF frame ring");
    }

    frame_ready_event_.Reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!frame_ready_event_.IsValid()) {
        capturer_.reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "CreateEventW failed", ::GetLastError());
    }

    stop_requested_.store(false, std::memory_order_relaxed);
    cancel_requested_.store(false, std::memory_order_relaxed);
    capture_done_.store(false, std::memory_order_relaxed);
    frames_captured_.store(0, std::memory_order_relaxed);
    frames_dropped_.store(0, std::memory_order_relaxed);
    last_timestamp_ms_.store(0, std::memory_order_relaxed);
    stop_request_ms_.store(0, std::memory_order_relaxed);
    size_limit_hit_.store(false, std::memory_order_relaxed);
    duration_limit_hit_.store(false, std::memory_order_relaxed);

    ::QueryPerformanceFrequency(&qpc_freq_);
    ::QueryPerformanceCounter(&qpc_start_);

    encode_thread_.Reset(::CreateThread(nullptr, 0, &GifRecordingSession::EncodeThreadProc, this, 0, nullptr));
    if (!encode_thread_.IsValid()) {
        frame_ready_event_.Reset();
        capturer_.reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to spawn GIF encode thread", ::GetLastError());
    }

    capture_thread_.Reset(::CreateThread(nullptr, 0, &GifRecordingSession::CaptureThreadProc, this, 0, nullptr));
    if (!capture_thread_.IsValid()) {
        capture_done_.store(true, std::memory_order_release);
        cancel_requested_.store(true, std::memory_order_release);
        ::SetEvent(frame_ready_event_.Get());
        JoinThreads();
        capturer_.reset();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to spawn GIF capture thread", ::GetLastError());
    }

    active_ = true;
    LIVEPIN_LOG_INFO(
        "GIF",
        "Started Instant GIF recording (%dx%d @ %dfps, backend=%s)",
        static_cast<int>(region_.width),
        static_cast<int>(region_.height),
        static_cast<int>(config_.target_fps),
        backend_ == CaptureBackend::kDxgiDuplication ? "DXGI" : "GDI");
    return Status::Ok();
}

void GifRecordingSession::RequestStop() noexcept {
    if (!active_) {
        return;
    }
    uint32_t expected = 0;
    (void)stop_request_ms_.compare_exchange_strong(expected, NowMs(), std::memory_order_acq_rel);
    stop_requested_.store(true, std::memory_order_release);
}

void GifRecordingSession::Cancel() noexcept {
    if (!active_) {
        return;
    }
    cancel_requested_.store(true, std::memory_order_release);
    stop_requested_.store(true, std::memory_order_release);
    if (frame_ready_event_.IsValid()) {
        ::SetEvent(frame_ready_event_.Get());
    }
}

void GifRecordingSession::JoinThreads() noexcept {
    if (capture_thread_.IsValid()) {
        ::WaitForSingleObject(capture_thread_.Get(), 5000);
        capture_thread_.Reset();
    }
    if (encode_thread_.IsValid()) {
        ::WaitForSingleObject(encode_thread_.Get(), 10000);
        encode_thread_.Reset();
    }
    capturer_.reset();
    frame_ready_event_.Reset();
    active_ = false;
}

GifRecordingResult GifRecordingSession::TakeResult() noexcept {
    JoinThreads();
    return std::move(result_);
}

double GifRecordingSession::ElapsedSeconds() const noexcept {
    if (!active_ || qpc_freq_.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(NowMs()) / 1000.0;
}

uint32_t GifRecordingSession::NowMs() const noexcept {
    if (qpc_freq_.QuadPart <= 0) {
        return 0;
    }
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    const int64_t ticks = std::max<int64_t>(0, now.QuadPart - qpc_start_.QuadPart);
    return static_cast<uint32_t>((ticks * 1000LL) / qpc_freq_.QuadPart);
}

DWORD WINAPI GifRecordingSession::CaptureThreadProc(LPVOID param) noexcept {
    static_cast<GifRecordingSession*>(param)->RunCapture();
    return 0;
}

DWORD WINAPI GifRecordingSession::EncodeThreadProc(LPVOID param) noexcept {
    static_cast<GifRecordingSession*>(param)->RunEncode();
    return 0;
}

void GifRecordingSession::RunCapture() noexcept {
    const int32_t stride = region_.width * 4;
    const bool need_overlay = config_.draw_cursor || config_.draw_click_ripple;

    UniqueMemoryDc overlay_dc;
    UniqueBitmap overlay_bmp;
    uint8_t* overlay_bits = nullptr;
    CursorOverlayPainter painter;
    painter.Configure(config_.draw_cursor, config_.draw_click_ripple);

    if (need_overlay) {
        ScopedWindowDc sdc(nullptr);
        if (sdc.IsValid()) {
            overlay_dc.Reset(::CreateCompatibleDC(sdc.Get()));
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = region_.width;
            bmi.bmiHeader.biHeight = -region_.height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* raw = nullptr;
            overlay_bmp.Reset(::CreateDIBSection(sdc.Get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
            overlay_bits = static_cast<uint8_t*>(raw);
        }
    }

    UniqueKernelHandle timer = CreatePrecisionTimer();
    const double frame_interval_ms = 1000.0 / static_cast<double>(config_.target_fps);
    uint64_t tick_index = 0;

    while (!stop_requested_.load(std::memory_order_acquire)) {
        const uint32_t ts_ms = NowMs();
        if (ts_ms >= kMaxDurationMs) {
            duration_limit_hit_.store(true, std::memory_order_release);
            uint32_t expected = 0;
            (void)stop_request_ms_.compare_exchange_strong(expected, ts_ms, std::memory_order_acq_rel);
            stop_requested_.store(true, std::memory_order_release);
            break;
        }

        SpscFrameRing::Slot* slot = ring_.BeginWrite();
        if (slot != nullptr) {
            const bool use_overlay_buf = (need_overlay && overlay_dc.IsValid() && overlay_bmp.IsValid() && overlay_bits != nullptr);
            uint8_t* target = use_overlay_buf ? overlay_bits : slot->pixels.data();
            Status st = capturer_->CaptureInto(target, stride);
            if (!st.ok() && capturer_->Backend() == CaptureBackend::kDxgiDuplication) {
                // Seamless mid-session fallback to GDI if DXGI access is lost (e.g., UAC/mode switch).
                LIVEPIN_LOG_WARN("GIF", "DXGI capture lost (%s); switching to GDI fallback", st.message.c_str());
                auto gdi = CreateScreenCapturer(region_, true);
                if (gdi) {
                    capturer_ = std::move(gdi);
                    backend_ = CaptureBackend::kGdiBitBlt;
                    st = capturer_->CaptureInto(target, stride);
                }
            }

            if (st.ok()) {
                if (use_overlay_buf) {
                    HGDIOBJ old_bmp = ::SelectObject(overlay_dc.Get(), overlay_bmp.Get());
                    painter.Paint(overlay_dc.Get(), region_, ts_ms);
                    ::SelectObject(overlay_dc.Get(), old_bmp);
                    ::GdiFlush();
                    std::memcpy(slot->pixels.data(), overlay_bits, slot->pixels.size());
                }
                slot->timestamp_ms = ts_ms;
                ring_.CommitWrite();
                frames_captured_.fetch_add(1u, std::memory_order_relaxed);
                last_timestamp_ms_.store(ts_ms, std::memory_order_release);
                ::SetEvent(frame_ready_event_.Get());
            }
        } else {
            frames_dropped_.fetch_add(1u, std::memory_order_relaxed);
        }

        tick_index++;
        const double next_target_ms = static_cast<double>(tick_index) * frame_interval_ms;
        const double now_ms = static_cast<double>(NowMs());
        const double wait_ms = next_target_ms - now_ms;
        if (wait_ms > 1.0 && !stop_requested_.load(std::memory_order_acquire)) {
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

    capture_done_.store(true, std::memory_order_release);
    ::SetEvent(frame_ready_event_.Get());
}

void GifRecordingSession::RunEncode() noexcept {
    gif_encoder_options opts{region_.width, region_.height, 0};
    gif_encoder* enc = gif_encoder_create(&opts);
    const int32_t stride = region_.width * 4;

    if (enc == nullptr) {
        result_.success = false;
        result_.error_message = "Failed to initialize GIF encoder";
    }

    while (true) {
        if (cancel_requested_.load(std::memory_order_acquire)) {
            break;
        }
        const SpscFrameRing::Slot* slot = ring_.BeginRead();
        if (slot != nullptr) {
            if (enc != nullptr) {
                (void)gif_encoder_add_frame(enc, slot->pixels.data(), stride, slot->timestamp_ms);
                gif_encoder_stats cur_st{};
                gif_encoder_get_stats(enc, &cur_st);
                if (max_output_bytes_ > 0 && cur_st.output_bytes >= max_output_bytes_) {
                    size_limit_hit_.store(true, std::memory_order_release);
                    uint32_t expected = 0;
                    (void)stop_request_ms_.compare_exchange_strong(expected, NowMs(), std::memory_order_acq_rel);
                    stop_requested_.store(true, std::memory_order_release);
                    ring_.EndRead();
                    break;
                }
            }
            ring_.EndRead();
            continue;
        }
        if (capture_done_.load(std::memory_order_acquire)) {
            break;
        }
        ::WaitForSingleObject(frame_ready_event_.Get(), 20);
    }

    if (enc != nullptr && !cancel_requested_.load(std::memory_order_acquire)) {
        const uint32_t end_ts = std::max(NowMs(), last_timestamp_ms_.load(std::memory_order_acquire) + 20u);
        const gif_result fin = gif_encoder_finish(enc, end_ts);
        gif_encoder_stats st{};
        gif_encoder_get_stats(enc, &st);
        size_t gif_size = 0;
        const uint8_t* gif_ptr = gif_encoder_data(enc, &gif_size);

        result_.width = region_.width;
        result_.height = region_.height;
        result_.file_path = output_path_;
        result_.frames_captured = frames_captured_.load(std::memory_order_relaxed);
        result_.frames_written = st.frames_written;
        result_.frames_merged = st.frames_merged;
        result_.frames_dropped = frames_dropped_.load(std::memory_order_relaxed);
        result_.duration_s = static_cast<double>(st.total_delay_cs) / 100.0;
        result_.stopped_by_size_limit = size_limit_hit_.load(std::memory_order_acquire);
        result_.stopped_by_duration_limit = duration_limit_hit_.load(std::memory_order_acquire);
        result_.backend = backend_;

        if (fin == GIF_OK && st.frames_written > 0 && gif_ptr != nullptr && gif_size > 0) {
            if (WriteBytesToFileAtomic(output_path_, gif_ptr, gif_size)) {
                result_.gif_bytes.assign(gif_ptr, gif_ptr + gif_size);
                result_.success = true;
            } else {
                result_.success = false;
                result_.error_message = "Failed to write GIF cache file";
            }
        } else {
            result_.success = false;
            result_.error_message = (st.frames_written == 0) ? "No frames captured" : "GIF finalization failed";
        }
        const uint32_t stop_ms = stop_request_ms_.load(std::memory_order_acquire);
        const uint32_t done_ms = NowMs();
        result_.finalize_ms = (stop_ms > 0 && done_ms >= stop_ms) ? static_cast<double>(done_ms - stop_ms) : 0.0;
    }

    gif_encoder_destroy(enc);

    if (notify_hwnd_ != nullptr && ::IsWindow(notify_hwnd_) && completion_msg_ != 0) {
        ::PostMessageW(notify_hwnd_, completion_msg_, 0, 0);
    }
}

}  // namespace livepin
