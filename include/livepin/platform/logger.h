#ifndef LIVEPIN_PLATFORM_LOGGER_H_
#define LIVEPIN_PLATFORM_LOGGER_H_

#include <cstdint>
#include <cstdio>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

enum class LogLevel : uint8_t {
    kDebug = 0,
    kInfo = 1,
    kWarn = 2,
    kError = 3,
    kOff = 4
};

LogLevel ParseLogLevel(std::string_view level_str) noexcept;
const char* LogLevelToString(LogLevel level) noexcept;

class Logger {
public:
    static Logger& Instance() noexcept;

    void SetMinLevel(LogLevel level) noexcept;
    LogLevel GetMinLevel() const noexcept;

    // Enables or switches UTF-8 file logging; pass empty path to disable file sink.
    Status ConfigureFileSink(std::string_view utf8_log_path, size_t max_bytes = 2 * 1024 * 1024);
    void Shutdown() noexcept;

    void SetDebugOutputEnabled(bool enabled) noexcept;

    void Log(
        LogLevel level,
        const char* module,
        const char* file,
        int line,
        const char* fmt,
        ...) noexcept
#if defined(__MINGW_PRINTF_FORMAT)
        __attribute__((format(__MINGW_PRINTF_FORMAT, 6, 7)))
#elif defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 6, 7)))
#endif
        ;

    void LogWin32Error(
        const char* module,
        const char* api_name,
        uint32_t win32_err,
        const char* file,
        int line) noexcept;

    void LogHResult(
        const char* module,
        const char* api_name,
        int32_t hr,
        const char* file,
        int line) noexcept;

private:
    Logger() noexcept;
    ~Logger() noexcept;
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
};

}  // namespace livepin

#define LIVEPIN_LOG_DEBUG(mod, ...) \
    ::livepin::Logger::Instance().Log(::livepin::LogLevel::kDebug, (mod), __FILE__, __LINE__, __VA_ARGS__)

#define LIVEPIN_LOG_INFO(mod, ...) \
    ::livepin::Logger::Instance().Log(::livepin::LogLevel::kInfo, (mod), __FILE__, __LINE__, __VA_ARGS__)

#define LIVEPIN_LOG_WARN(mod, ...) \
    ::livepin::Logger::Instance().Log(::livepin::LogLevel::kWarn, (mod), __FILE__, __LINE__, __VA_ARGS__)

#define LIVEPIN_LOG_ERROR(mod, ...) \
    ::livepin::Logger::Instance().Log(::livepin::LogLevel::kError, (mod), __FILE__, __LINE__, __VA_ARGS__)

#define LIVEPIN_LOG_WIN32(mod, api_name, err_code) \
    ::livepin::Logger::Instance().LogWin32Error((mod), (api_name), static_cast<uint32_t>(err_code), __FILE__, __LINE__)

#define LIVEPIN_LOG_HRESULT(mod, api_name, hr) \
    ::livepin::Logger::Instance().LogHResult((mod), (api_name), static_cast<int32_t>(hr), __FILE__, __LINE__)

#endif  // LIVEPIN_PLATFORM_LOGGER_H_
