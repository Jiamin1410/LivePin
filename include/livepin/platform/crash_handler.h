#ifndef LIVEPIN_PLATFORM_CRASH_HANDLER_H_
#define LIVEPIN_PLATFORM_CRASH_HANDLER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

// Installs a process-wide SEH unhandled exception filter that dynamically loads dbghelp.dll
// ONLY upon a fatal crash (0 KB idle memory overhead) and writes a timestamped .dmp file under dump_dir.
void InstallCrashDumpHandler(std::string_view dump_dir_utf8) noexcept;

// Restores the previous unhandled exception filter.
void UninstallCrashDumpHandler() noexcept;

// Writes a Windows MiniDump directly to `dump_file_path_utf8` using dynamically loaded dbghelp.dll.
// If `exception_pointers` is nullptr, captures a live snapshot dump (useful for diagnostics & CTest).
Status WriteMiniDumpToFile(
    std::string_view dump_file_path_utf8,
    EXCEPTION_POINTERS* exception_pointers = nullptr) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_CRASH_HANDLER_H_
