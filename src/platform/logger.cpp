#include "livepin/platform/logger.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "livepin/core/utf8.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

struct LoggerState {
    SrwLock lock;
    std::atomic<uint8_t> min_level{static_cast<uint8_t>(LogLevel::kInfo)};
    std::atomic<bool> debug_output{
#ifdef NDEBUG
        false
#else
        true
#endif
    };
    UniqueKernelHandle file_handle;
    std::wstring file_path;
    size_t max_bytes = 2 * 1024 * 1024;
};

LoggerState& GetState() noexcept {
    static LoggerState state;
    return state;
}

const char* ExtractBasename(const char* path) noexcept {
    if (path == nullptr) {
        return "?";
    }
    const char* last_slash = std::strrchr(path, '/');
    const char* last_bslash = std::strrchr(path, '\\');
    const char* sep = (last_slash > last_bslash) ? last_slash : last_bslash;
    return (sep != nullptr) ? (sep + 1) : path;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

}  // namespace

LogLevel ParseLogLevel(std::string_view level_str) noexcept {
    if (EqualsIgnoreCase(level_str, "debug")) return LogLevel::kDebug;
    if (EqualsIgnoreCase(level_str, "info")) return LogLevel::kInfo;
    if (EqualsIgnoreCase(level_str, "warn") || EqualsIgnoreCase(level_str, "warning")) return LogLevel::kWarn;
    if (EqualsIgnoreCase(level_str, "error")) return LogLevel::kError;
    if (EqualsIgnoreCase(level_str, "off") || EqualsIgnoreCase(level_str, "none")) return LogLevel::kOff;
    return LogLevel::kInfo;
}

const char* LogLevelToString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::kDebug: return "DEBUG";
        case LogLevel::kInfo:  return "INFO";
        case LogLevel::kWarn:  return "WARN";
        case LogLevel::kError: return "ERROR";
        case LogLevel::kOff:   return "OFF";
    }
    return "INFO";
}

Logger& Logger::Instance() noexcept {
    static Logger instance;
    return instance;
}

Logger::Logger() noexcept {
    // Guarantee LoggerState completes construction before Logger so C++ reverse-order
    // static destruction always runs ~Logger() BEFORE ~LoggerState().
    (void)GetState();
}

Logger::~Logger() noexcept {
    Shutdown();
}

void Logger::SetMinLevel(LogLevel level) noexcept {
    GetState().min_level.store(static_cast<uint8_t>(level), std::memory_order_relaxed);
}

LogLevel Logger::GetMinLevel() const noexcept {
    return static_cast<LogLevel>(GetState().min_level.load(std::memory_order_relaxed));
}

void Logger::SetDebugOutputEnabled(bool enabled) noexcept {
    GetState().debug_output.store(enabled, std::memory_order_relaxed);
}

Status Logger::ConfigureFileSink(std::string_view utf8_log_path, size_t max_bytes) {
    LoggerState& st = GetState();
    ScopedSrwLock guard(st.lock);

    st.file_handle.Reset();
    st.file_path.clear();
    st.max_bytes = max_bytes;

    if (utf8_log_path.empty()) {
        return Status::Ok();
    }

    auto wide = Utf8ToWideStrict(utf8_log_path);
    if (!wide.ok()) {
        return wide.status();
    }

    UniqueKernelHandle handle(::CreateFileW(
        wide.value().c_str(),
        FILE_APPEND_DATA | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!handle.IsValid()) {
        return Status::Error(ErrorCode::kIoError, "Failed to open log file", ::GetLastError());
    }

    st.file_path = wide.TakeValue();
    st.file_handle = std::move(handle);
    return Status::Ok();
}

void Logger::Shutdown() noexcept {
    LoggerState& st = GetState();
    ScopedSrwLock guard(st.lock);
    st.file_handle.Reset();
    st.file_path.clear();
}

void Logger::Log(
    LogLevel level,
    const char* module,
    const char* file,
    int line,
    const char* fmt,
    ...) noexcept {
    LoggerState& st = GetState();
    if (static_cast<uint8_t>(level) < st.min_level.load(std::memory_order_relaxed) ||
        level == LogLevel::kOff) {
        return;
    }

    char msg_buf[768];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg_buf, sizeof(msg_buf), (fmt != nullptr) ? fmt : "", args);
    va_end(args);
    msg_buf[sizeof(msg_buf) - 1] = '\0';

    SYSTEMTIME local_time{};
    ::GetLocalTime(&local_time);
    const DWORD tid = ::GetCurrentThreadId();

    char line_buf[1024];
    const int total_len = std::snprintf(
        line_buf,
        sizeof(line_buf),
        "%04u-%02u-%02u %02u:%02u:%02u.%03u [T:%lu] [%-5s] [%s] (%s:%d) %s\r\n",
        static_cast<unsigned>(local_time.wYear),
        static_cast<unsigned>(local_time.wMonth),
        static_cast<unsigned>(local_time.wDay),
        static_cast<unsigned>(local_time.wHour),
        static_cast<unsigned>(local_time.wMinute),
        static_cast<unsigned>(local_time.wSecond),
        static_cast<unsigned>(local_time.wMilliseconds),
        static_cast<unsigned long>(tid),
        LogLevelToString(level),
        (module != nullptr) ? module : "Core",
        ExtractBasename(file),
        line,
        msg_buf);

    if (total_len <= 0) {
        return;
    }
    const size_t bytes_to_write = (static_cast<size_t>(total_len) < sizeof(line_buf))
        ? static_cast<size_t>(total_len)
        : (sizeof(line_buf) - 1);

    if (st.debug_output.load(std::memory_order_relaxed)) {
        const std::wstring wide_line = Utf8ToWideLossy(std::string_view(line_buf, bytes_to_write));
        ::OutputDebugStringW(wide_line.c_str());
    }

    ScopedSrwLock guard(st.lock);
    if (st.file_handle.IsValid()) {
        LARGE_INTEGER current_size{};
        if (st.max_bytes > 0 && ::GetFileSizeEx(st.file_handle.Get(), &current_size) &&
            static_cast<uint64_t>(current_size.QuadPart) >= st.max_bytes &&
            !st.file_path.empty()) {
            st.file_handle.Reset();
            const std::wstring bak_path = st.file_path + L".1";
            ::MoveFileExW(st.file_path.c_str(), bak_path.c_str(), MOVEFILE_REPLACE_EXISTING);
            st.file_handle.Reset(::CreateFileW(
                st.file_path.c_str(),
                FILE_APPEND_DATA | SYNCHRONIZE,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr));
        }
        if (st.file_handle.IsValid()) {
            DWORD written = 0;
            ::WriteFile(
                st.file_handle.Get(),
                line_buf,
                static_cast<DWORD>(bytes_to_write),
                &written,
                nullptr);
        }
    }
}

void Logger::LogWin32Error(
    const char* module,
    const char* api_name,
    uint32_t win32_err,
    const char* file,
    int line) noexcept {
    Log(LogLevel::kError,
        module,
        file,
        line,
        "Win32 API '%s' failed with code %u (0x%08X)",
        (api_name != nullptr) ? api_name : "?",
        static_cast<unsigned>(win32_err),
        static_cast<unsigned>(win32_err));
}

void Logger::LogHResult(
    const char* module,
    const char* api_name,
    int32_t hr,
    const char* file,
    int line) noexcept {
    Log(LogLevel::kError,
        module,
        file,
        line,
        "COM API '%s' failed with HRESULT 0x%08X",
        (api_name != nullptr) ? api_name : "?",
        static_cast<unsigned>(static_cast<uint32_t>(hr)));
}

}  // namespace livepin
