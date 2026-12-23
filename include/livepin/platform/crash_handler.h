#ifndef LIVEPIN_PLATFORM_CRASH_HANDLER_H_
#define LIVEPIN_PLATFORM_CRASH_HANDLER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

// Installs a process-wide SEH unhandled exception filter and C++ std::terminate handler
// that dynamically load dbghelp.dll ONLY upon a fatal crash (0 KB idle memory overhead)
// and write both a MiniDump (.dmp) and a human-readable diagnostic report (.txt) under dump_dir.
void InstallCrashDumpHandler(
    std::string_view dump_dir_utf8,
    std::string_view log_file_path_utf8 = {}) noexcept;

// Restores the previous unhandled exception filter and terminate handler.
void UninstallCrashDumpHandler() noexcept;

// Starts a low-overhead background UI hang watchdog that probes `ui_hwnd` periodically
// via SendMessageTimeoutW(WM_NULL). If the UI thread fails to respond for `hang_timeout_ms`,
// it automatically writes a hang diagnostic report (.txt) and MiniDump (.dmp) under dump_dir.
void StartUiHangWatchdog(
    HWND ui_hwnd,
    uint32_t probe_interval_ms = 3000,
    uint32_t hang_timeout_ms = 5000) noexcept;

// Stops and joins the UI hang watchdog thread cleanly.
void StopUiHangWatchdog() noexcept;

// Writes a Windows MiniDump directly to `dump_file_path_utf8` using dynamically loaded dbghelp.dll.
// If `exception_pointers` is nullptr, captures a live snapshot dump (useful for diagnostics & CTest).
Status WriteMiniDumpToFile(
    std::string_view dump_file_path_utf8,
    EXCEPTION_POINTERS* exception_pointers = nullptr) noexcept;

// Writes a privacy-safe, human-readable UTF-8 diagnostic report (.txt) containing:
// app version, event reason, OS build, memory/GDI/USER handles, monitor DPI & refresh rates (Hz),
// module-relative backtrace, and recent livepin.log tail.
Status WriteDiagnosticReportToFile(
    std::string_view report_file_path_utf8,
    std::string_view event_kind,
    std::string_view summary_utf8,
    std::string_view log_file_path_utf8 = {},
    EXCEPTION_POINTERS* exception_pointers = nullptr) noexcept;

// Convenience helper: generates a timestamped manual diagnostic report under `dump_dir_utf8`
// and returns the created UTF-8 file path.
Result<std::string> ExportDiagnosticReportBundle(
    std::string_view dump_dir_utf8,
    std::string_view log_file_path_utf8) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_CRASH_HANDLER_H_
