#include "livepin/platform/crash_handler.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/version.h"

namespace livepin {
namespace {

// Minimal MiniDump types matching <dbghelp.h> so we have zero link-time dependency on dbghelp.lib.
struct MiniDumpExceptionInfo {
    DWORD thread_id;
    PEXCEPTION_POINTERS exception_pointers;
    BOOL client_pointers;
};

constexpr DWORD kMiniDumpNormal = 0x00000000;
constexpr DWORD kMiniDumpWithIndirectlyReferencedMemory = 0x00000040;
constexpr DWORD kMiniDumpWithThreadInfo = 0x00001000;

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
    HANDLE process,
    DWORD process_id,
    HANDLE file,
    DWORD dump_type,
    const MiniDumpExceptionInfo* exception_param,
    const void* user_stream_param,
    const void* callback_param);

struct RtlOsVersionInfoW {
    ULONG dwOSVersionInfoSize;
    ULONG dwMajorVersion;
    ULONG dwMinorVersion;
    ULONG dwBuildNumber;
    ULONG dwPlatformId;
    WCHAR szCSDVersion[128];
};
using RtlGetVersionFn = LONG(WINAPI*)(RtlOsVersionInfoW*);

struct ProcessMemoryCountersExLite {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivateUsage;
};
using GetProcessMemoryInfoFn = BOOL(WINAPI*)(HANDLE, ProcessMemoryCountersExLite*, DWORD);

wchar_t g_dump_dir[MAX_PATH]{};
wchar_t g_log_path[MAX_PATH]{};
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;
std::terminate_handler g_prev_terminate = nullptr;
bool g_handler_installed = false;
uint64_t g_start_tick_ms = 0;

struct HangWatchdogState {
    HWND ui_hwnd = nullptr;
    uint32_t probe_interval_ms = 3000;
    uint32_t hang_timeout_ms = 5000;
    std::atomic<bool> stop_requested{false};
    UniqueKernelHandle stop_event;
    UniqueKernelHandle thread;
};
HangWatchdogState g_watchdog{};

void EnsureDirectoryWide(const wchar_t* dir) noexcept {
    if (dir == nullptr || dir[0] == L'\0') return;
    ::CreateDirectoryW(dir, nullptr);
}

void AppendFormatted(std::string& out, const char* fmt, ...) noexcept {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n > 0) {
        const size_t len = (static_cast<size_t>(n) < sizeof(buf)) ? static_cast<size_t>(n) : (sizeof(buf) - 1);
        out.append(buf, len);
    }
}

std::string FormatAddressModuleOffset(const void* addr) {
    if (addr == nullptr) {
        return "0x0";
    }
    HMODULE mod = nullptr;
    char out[256]{};
    if (::GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr),
            &mod) &&
        mod != nullptr) {
        wchar_t mod_path[MAX_PATH]{};
        const DWORD len = ::GetModuleFileNameW(mod, mod_path, MAX_PATH);
        const wchar_t* base = mod_path;
        if (len > 0) {
            for (DWORD i = len; i > 0; --i) {
                if (mod_path[i - 1] == L'\\' || mod_path[i - 1] == L'/') {
                    base = mod_path + i;
                    break;
                }
            }
        }
        const std::string mod_u8 = WideToUtf8Lossy(base);
        const uintptr_t offset = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
        std::snprintf(out, sizeof(out), "%s+0x%llX (0x%llX)",
                      mod_u8.c_str(),
                      static_cast<unsigned long long>(offset),
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(addr)));
        return out;
    }
    std::snprintf(out, sizeof(out), "0x%llX",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(addr)));
    return out;
}

std::string ReadLogTailUtf8(const std::wstring& wpath, size_t max_bytes = 16384) {
    if (wpath.empty()) return {};
    HANDLE f = ::CreateFileW(
        wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    struct Guard {
        HANDLE h;
        ~Guard() noexcept { if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    } g{f};

    LARGE_INTEGER sz{};
    if (!::GetFileSizeEx(f, &sz) || sz.QuadPart <= 0) return {};
    const uint64_t total = static_cast<uint64_t>(sz.QuadPart);
    const uint64_t to_read = (total > max_bytes) ? max_bytes : total;
    if (total > to_read) {
        LARGE_INTEGER seek{};
        seek.QuadPart = static_cast<LONGLONG>(total - to_read);
        ::SetFilePointerEx(f, seek, nullptr, FILE_BEGIN);
    }
    std::string buf(static_cast<size_t>(to_read), '\0');
    DWORD got = 0;
    if (!::ReadFile(f, buf.data(), static_cast<DWORD>(to_read), &got, nullptr) || got == 0) {
        return {};
    }
    buf.resize(got);
    // Align to the first complete line if we sought into the middle of the file.
    if (total > to_read) {
        const size_t nl = buf.find('\n');
        if (nl != std::string::npos && nl + 1 < buf.size()) {
            buf.erase(0, nl + 1);
        }
    }
    return buf;
}

BOOL CALLBACK MonitorInfoReportEnumProc(HMONITOR hmon, HDC /*hdc*/, LPRECT /*rc*/, LPARAM lp) noexcept {
    auto* out = reinterpret_cast<std::string*>(lp);
    if (out == nullptr) return FALSE;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(hmon, &mi)) {
        return TRUE;
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    DWORD hz = 0;
    if (::EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
        hz = dm.dmDisplayFrequency;
    }
    const auto mons = EnumerateDisplayMonitors();
    const PhysicalRect mon_rc{
        mi.rcMonitor.left,
        mi.rcMonitor.top,
        mi.rcMonitor.right - mi.rcMonitor.left,
        mi.rcMonitor.bottom - mi.rcMonitor.top};
    const int idx = FindMonitorIndexForRect(mon_rc, mons.data(), mons.size());
    const uint32_t dpi = (idx >= 0) ? mons[static_cast<size_t>(idx)].dpi_x : QuerySystemDpi();
    const int scale_pct = static_cast<int>(dpi * 100u / 96u);
    const std::string dev_u8 = WideToUtf8Lossy(mi.szDevice);
    AppendFormatted(
        *out,
        "  - %s%s: %ldx%ld @ (%ld,%ld) | WorkArea %ldx%ld | DPI=%u (%d%%) | Refresh=%lu Hz\r\n",
        dev_u8.c_str(),
        ((mi.dwFlags & MONITORINFOF_PRIMARY) != 0) ? " [Primary]" : "",
        static_cast<long>(mi.rcMonitor.right - mi.rcMonitor.left),
        static_cast<long>(mi.rcMonitor.bottom - mi.rcMonitor.top),
        static_cast<long>(mi.rcMonitor.left),
        static_cast<long>(mi.rcMonitor.top),
        static_cast<long>(mi.rcWork.right - mi.rcWork.left),
        static_cast<long>(mi.rcWork.bottom - mi.rcWork.top),
        static_cast<unsigned>(dpi),
        scale_pct,
        static_cast<unsigned long>(hz));
    return TRUE;
}

void BuildTimestampedBasePath(const wchar_t* prefix, wchar_t* out_base, size_t cap) noexcept {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    std::swprintf(
        out_base,
        cap,
        L"%ls\\%ls_%04u%02u%02u_%02u%02u%02u_pid%lu",
        g_dump_dir,
        prefix,
        static_cast<unsigned>(st.wYear),
        static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay),
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond),
        static_cast<unsigned long>(::GetCurrentProcessId()));
}

LONG WINAPI LivePinUnhandledExceptionFilter(EXCEPTION_POINTERS* ex) noexcept {
    if (g_dump_dir[0] != L'\0') {
        EnsureDirectoryWide(g_dump_dir);
        wchar_t base[MAX_PATH]{};
        BuildTimestampedBasePath(L"LivePin_Crash", base, MAX_PATH);
        const std::string dmp_u8 = WideToUtf8Lossy(std::wstring(base) + L".dmp");
        const std::string txt_u8 = WideToUtf8Lossy(std::wstring(base) + L".txt");
        const std::string log_u8 = WideToUtf8Lossy(g_log_path);

        const DWORD code = (ex != nullptr && ex->ExceptionRecord != nullptr)
                               ? ex->ExceptionRecord->ExceptionCode
                               : 0u;
        const void* fault_addr = (ex != nullptr && ex->ExceptionRecord != nullptr)
                                     ? ex->ExceptionRecord->ExceptionAddress
                                     : nullptr;
        char summary[256]{};
        std::snprintf(
            summary, sizeof(summary),
            "Unhandled SEH exception 0x%08lX at %s",
            static_cast<unsigned long>(code),
            FormatAddressModuleOffset(fault_addr).c_str());

        const Status wr = WriteMiniDumpToFile(dmp_u8, ex);
        (void)WriteDiagnosticReportToFile(txt_u8, "CRASH_SEH", summary, log_u8, ex);

        LIVEPIN_LOG_ERROR(
            "Crash",
            "%s | minidump=%s (%s) | report=%s",
            summary,
            dmp_u8.c_str(),
            wr.ok() ? "saved" : wr.message.c_str(),
            txt_u8.c_str());
    }
    return (g_prev_filter != nullptr) ? g_prev_filter(ex) : EXCEPTION_CONTINUE_SEARCH;
}

void LivePinTerminateHandler() noexcept {
    if (g_dump_dir[0] != L'\0') {
        EnsureDirectoryWide(g_dump_dir);
        wchar_t base[MAX_PATH]{};
        BuildTimestampedBasePath(L"LivePin_Terminate", base, MAX_PATH);
        const std::string dmp_u8 = WideToUtf8Lossy(std::wstring(base) + L".dmp");
        const std::string txt_u8 = WideToUtf8Lossy(std::wstring(base) + L".txt");
        const std::string log_u8 = WideToUtf8Lossy(g_log_path);

        (void)WriteMiniDumpToFile(dmp_u8, nullptr);
        (void)WriteDiagnosticReportToFile(
            txt_u8, "CRASH_TERMINATE", "Unhandled C++ exception (std::terminate invoked)", log_u8, nullptr);
        LIVEPIN_LOG_ERROR("Crash", "std::terminate invoked | report=%s", txt_u8.c_str());
    }
    if (g_prev_terminate != nullptr) {
        g_prev_terminate();
    }
    std::abort();
}

DWORD WINAPI HangWatchdogThreadProc(LPVOID /*param*/) noexcept {
    constexpr uint32_t kMaxHangDumpsPerSession = 3;
    constexpr uint64_t kHangCooldownMs = 60000;
    uint32_t dumps_written = 0;
    uint64_t last_dump_tick = 0;

    while (!g_watchdog.stop_requested.load(std::memory_order_acquire)) {
        const DWORD w = ::WaitForSingleObject(g_watchdog.stop_event.Get(), g_watchdog.probe_interval_ms);
        if (w == WAIT_OBJECT_0 || g_watchdog.stop_requested.load(std::memory_order_acquire)) {
            break;
        }
        HWND ui = g_watchdog.ui_hwnd;
        if (ui == nullptr || !::IsWindow(ui)) {
            continue;
        }

        DWORD_PTR res = 0;
        const LRESULT ok = ::SendMessageTimeoutW(
            ui, WM_NULL, 0, 0,
            SMTO_ABORTIFHUNG | SMTO_NORMAL,
            g_watchdog.hang_timeout_ms,
            &res);
        if (ok != 0 || g_watchdog.stop_requested.load(std::memory_order_acquire)) {
            continue;
        }

        const DWORD err = ::GetLastError();
        if (err != ERROR_TIMEOUT) {
            continue;
        }

        const uint64_t now = ::GetTickCount64();
        if (dumps_written < kMaxHangDumpsPerSession &&
            (last_dump_tick == 0 || now >= last_dump_tick + kHangCooldownMs) &&
            g_dump_dir[0] != L'\0') {
            EnsureDirectoryWide(g_dump_dir);
            wchar_t base[MAX_PATH]{};
            BuildTimestampedBasePath(L"LivePin_Hang", base, MAX_PATH);
            const std::string dmp_u8 = WideToUtf8Lossy(std::wstring(base) + L".dmp");
            const std::string txt_u8 = WideToUtf8Lossy(std::wstring(base) + L".txt");
            const std::string log_u8 = WideToUtf8Lossy(g_log_path);

            char summary[160]{};
            std::snprintf(
                summary, sizeof(summary),
                "Main UI thread unresponsive for >= %u ms (SendMessageTimeoutW ERROR_TIMEOUT)",
                static_cast<unsigned>(g_watchdog.hang_timeout_ms));

            LIVEPIN_LOG_ERROR("Watchdog", "%s | writing hang report=%s", summary, txt_u8.c_str());
            (void)WriteDiagnosticReportToFile(txt_u8, "UI_HANG", summary, log_u8, nullptr);
            (void)WriteMiniDumpToFile(dmp_u8, nullptr);
            ++dumps_written;
            last_dump_tick = now;
        }
    }
    return 0;
}

}  // namespace

void InstallCrashDumpHandler(
    std::string_view dump_dir_utf8,
    std::string_view log_file_path_utf8) noexcept {
    if (g_start_tick_ms == 0) {
        g_start_tick_ms = ::GetTickCount64();
    }
    const std::wstring wdir = Utf8ToWideLossy(dump_dir_utf8);
    if (!wdir.empty() && wdir.size() < MAX_PATH - 64) {
        std::wmemcpy(g_dump_dir, wdir.c_str(), wdir.size());
        g_dump_dir[wdir.size()] = L'\0';
        EnsureDirectoryWide(g_dump_dir);
    }
    const std::wstring wlog = Utf8ToWideLossy(log_file_path_utf8);
    if (!wlog.empty() && wlog.size() < MAX_PATH - 4) {
        std::wmemcpy(g_log_path, wlog.c_str(), wlog.size());
        g_log_path[wlog.size()] = L'\0';
    }
    if (!g_handler_installed) {
        g_prev_filter = ::SetUnhandledExceptionFilter(&LivePinUnhandledExceptionFilter);
        g_prev_terminate = std::set_terminate(&LivePinTerminateHandler);
        g_handler_installed = true;
    }
}

void UninstallCrashDumpHandler() noexcept {
    StopUiHangWatchdog();
    if (g_handler_installed) {
        ::SetUnhandledExceptionFilter(g_prev_filter);
        g_prev_filter = nullptr;
        std::set_terminate(g_prev_terminate);
        g_prev_terminate = nullptr;
        g_handler_installed = false;
    }
}

void StartUiHangWatchdog(
    HWND ui_hwnd,
    uint32_t probe_interval_ms,
    uint32_t hang_timeout_ms) noexcept {
    StopUiHangWatchdog();
    if (ui_hwnd == nullptr || !::IsWindow(ui_hwnd)) {
        return;
    }
    g_watchdog.ui_hwnd = ui_hwnd;
    g_watchdog.probe_interval_ms = (probe_interval_ms >= 500u) ? probe_interval_ms : 500u;
    g_watchdog.hang_timeout_ms = (hang_timeout_ms >= 1000u) ? hang_timeout_ms : 1000u;
    g_watchdog.stop_requested.store(false, std::memory_order_release);
    g_watchdog.stop_event.Reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!g_watchdog.stop_event.IsValid()) {
        return;
    }
    g_watchdog.thread.Reset(::CreateThread(nullptr, 0, &HangWatchdogThreadProc, nullptr, 0, nullptr));
    if (!g_watchdog.thread.IsValid()) {
        g_watchdog.stop_event.Reset();
    }
}

void StopUiHangWatchdog() noexcept {
    g_watchdog.stop_requested.store(true, std::memory_order_release);
    if (g_watchdog.stop_event.IsValid()) {
        ::SetEvent(g_watchdog.stop_event.Get());
    }
    if (g_watchdog.thread.IsValid()) {
        (void)::WaitForSingleObject(g_watchdog.thread.Get(), 1000);
        g_watchdog.thread.Reset();
    }
    g_watchdog.stop_event.Reset();
    g_watchdog.ui_hwnd = nullptr;
}

Status WriteMiniDumpToFile(
    std::string_view dump_file_path_utf8,
    EXCEPTION_POINTERS* exception_pointers) noexcept {
    if (dump_file_path_utf8.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Dump file path is empty");
    }

    UniqueModule dbghelp(::LoadLibraryW(L"dbghelp.dll"));
    if (!dbghelp.IsValid()) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to load dbghelp.dll", ::GetLastError());
    }
    auto write_fn = reinterpret_cast<MiniDumpWriteDumpFn>(
        reinterpret_cast<void*>(::GetProcAddress(dbghelp.Get(), "MiniDumpWriteDump")));
    if (write_fn == nullptr) {
        return Status::Error(ErrorCode::kSystemApiFailure, "MiniDumpWriteDump entry point missing");
    }

    const std::wstring wpath = Utf8ToWideLossy(dump_file_path_utf8);
    HANDLE raw_file = ::CreateFileW(
        wpath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (raw_file == INVALID_HANDLE_VALUE) {
        return Status::Error(ErrorCode::kIoError, "Failed to create crash dump file", ::GetLastError());
    }
    struct FileGuard {
        HANDLE h;
        ~FileGuard() noexcept { if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h); }
    } guard{raw_file};

    MiniDumpExceptionInfo info{};
    const MiniDumpExceptionInfo* info_ptr = nullptr;
    if (exception_pointers != nullptr) {
        info.thread_id = ::GetCurrentThreadId();
        info.exception_pointers = exception_pointers;
        info.client_pointers = FALSE;
        info_ptr = &info;
    }

    const DWORD flags = kMiniDumpNormal | kMiniDumpWithIndirectlyReferencedMemory | kMiniDumpWithThreadInfo;
    const BOOL ok = write_fn(
        ::GetCurrentProcess(),
        ::GetCurrentProcessId(),
        raw_file,
        flags,
        info_ptr,
        nullptr,
        nullptr);
    if (!ok) {
        return Status::Error(ErrorCode::kSystemApiFailure, "MiniDumpWriteDump failed", ::GetLastError());
    }
    return Status::Ok();
}

Status WriteDiagnosticReportToFile(
    std::string_view report_file_path_utf8,
    std::string_view event_kind,
    std::string_view summary_utf8,
    std::string_view log_file_path_utf8,
    EXCEPTION_POINTERS* exception_pointers) noexcept {
    if (report_file_path_utf8.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Report file path is empty");
    }

    std::string body;
    body.reserve(4096);

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    const uint64_t uptime_s = (g_start_tick_ms > 0) ? ((::GetTickCount64() - g_start_tick_ms) / 1000u) : 0u;

    body += "============================================================\r\n";
    AppendFormatted(body, "LivePin Diagnostic Report (v%s)\r\n", LIVEPIN_VERSION_STRING);
    body += "============================================================\r\n";
    AppendFormatted(
        body,
        "Timestamp : %04u-%02u-%02u %02u:%02u:%02u\r\n",
        static_cast<unsigned>(st.wYear),
        static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay),
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond));
    AppendFormatted(body, "Event     : %.*s\r\n", static_cast<int>(event_kind.size()), event_kind.data());
    AppendFormatted(body, "Summary   : %.*s\r\n", static_cast<int>(summary_utf8.size()), summary_utf8.data());
    AppendFormatted(
        body,
        "Process   : PID=%lu | TID=%lu | Uptime=%llus\r\n",
        static_cast<unsigned long>(::GetCurrentProcessId()),
        static_cast<unsigned long>(::GetCurrentThreadId()),
        static_cast<unsigned long long>(uptime_s));

    // OS Version via RtlGetVersion
    if (HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll"); ntdll != nullptr) {
        auto rtl_ver = reinterpret_cast<RtlGetVersionFn>(
            reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion")));
        if (rtl_ver != nullptr) {
            RtlOsVersionInfoW vi{};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (rtl_ver(&vi) == 0) {
                AppendFormatted(
                    body,
                    "Windows   : %lu.%lu (Build %lu)\r\n",
                    static_cast<unsigned long>(vi.dwMajorVersion),
                    static_cast<unsigned long>(vi.dwMinorVersion),
                    static_cast<unsigned long>(vi.dwBuildNumber));
            }
        }
    }

    SYSTEM_INFO si{};
    ::GetNativeSystemInfo(&si);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (::GlobalMemoryStatusEx(&ms)) {
        AppendFormatted(
            body,
            "Hardware  : Cores=%lu | RAM=%.1f / %.1f GB (%lu%% used)\r\n",
            static_cast<unsigned long>(si.dwNumberOfProcessors),
            static_cast<double>(ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0),
            static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0),
            static_cast<unsigned long>(ms.dwMemoryLoad));
    }

    const DWORD gdi_cnt = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD usr_cnt = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    DWORD handle_cnt = 0;
    ::GetProcessHandleCount(::GetCurrentProcess(), &handle_cnt);
    AppendFormatted(
        body,
        "Handles   : GDI=%lu | USER=%lu | Kernel=%lu\r\n",
        static_cast<unsigned long>(gdi_cnt),
        static_cast<unsigned long>(usr_cnt),
        static_cast<unsigned long>(handle_cnt));

    if (HMODULE k32 = ::GetModuleHandleW(L"kernel32.dll"); k32 != nullptr) {
        auto pm_fn = reinterpret_cast<GetProcessMemoryInfoFn>(
            reinterpret_cast<void*>(::GetProcAddress(k32, "K32GetProcessMemoryInfo")));
        if (pm_fn != nullptr) {
            ProcessMemoryCountersExLite pmc{};
            pmc.cb = sizeof(pmc);
            if (pm_fn(::GetCurrentProcess(), &pmc, sizeof(pmc))) {
                AppendFormatted(
                    body,
                    "Memory    : Private=%.2f MB | WorkingSet=%.2f MB (Peak=%.2f MB)\r\n",
                    static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0),
                    static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0),
                    static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0));
            }
        }
    }

    body += "\r\n--- Display Monitors ---\r\n";
    ::EnumDisplayMonitors(nullptr, nullptr, &MonitorInfoReportEnumProc, reinterpret_cast<LPARAM>(&body));

    if (exception_pointers != nullptr && exception_pointers->ExceptionRecord != nullptr) {
        const auto* rec = exception_pointers->ExceptionRecord;
        body += "\r\n--- Exception Details ---\r\n";
        AppendFormatted(body, "Code      : 0x%08lX\r\n", static_cast<unsigned long>(rec->ExceptionCode));
        AppendFormatted(body, "Address   : %s\r\n", FormatAddressModuleOffset(rec->ExceptionAddress).c_str());
    }

    // Module-relative backtrace of current thread (works with zero PDB/symbols).
    void* frames[24]{};
    const USHORT captured = ::RtlCaptureStackBackTrace(0, 24, frames, nullptr);
    if (captured > 0) {
        body += "\r\n--- Call Stack (Module+Offset) ---\r\n";
        for (USHORT i = 0; i < captured; ++i) {
            AppendFormatted(body, "  #%02u %s\r\n", static_cast<unsigned>(i), FormatAddressModuleOffset(frames[i]).c_str());
        }
    }

    const std::wstring wlog = !log_file_path_utf8.empty()
                                  ? Utf8ToWideLossy(log_file_path_utf8)
                                  : std::wstring(g_log_path);
    const std::string log_tail = ReadLogTailUtf8(wlog);
    if (!log_tail.empty()) {
        body += "\r\n--- Recent Log Tail (livepin.log) ---\r\n";
        body += log_tail;
        if (body.back() != '\n') {
            body += "\r\n";
        }
    }

    body += "\r\n--- Feedback ---\r\n";
    body += "Please attach this file (and any matching .dmp file in the same folder)\r\n";
    body += "when reporting an issue at https://github.com/YH10086/LivePin/issues\r\n";

    const std::wstring wpath = Utf8ToWideLossy(report_file_path_utf8);
    HANDLE raw_file = ::CreateFileW(
        wpath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (raw_file == INVALID_HANDLE_VALUE) {
        return Status::Error(ErrorCode::kIoError, "Failed to create diagnostic report file", ::GetLastError());
    }
    DWORD written = 0;
    const BOOL ok = ::WriteFile(
        raw_file, body.data(), static_cast<DWORD>(body.size()), &written, nullptr);
    ::CloseHandle(raw_file);
    if (!ok || written != static_cast<DWORD>(body.size())) {
        return Status::Error(ErrorCode::kIoError, "Failed to write diagnostic report file", ::GetLastError());
    }
    return Status::Ok();
}

Result<std::string> ExportDiagnosticReportBundle(
    std::string_view dump_dir_utf8,
    std::string_view log_file_path_utf8) noexcept {
    const std::wstring wdir = Utf8ToWideLossy(dump_dir_utf8);
    if (wdir.empty()) {
        return Result<std::string>::Err(ErrorCode::kInvalidArgument, "Dump directory is empty");
    }
    EnsureDirectoryWide(wdir.c_str());

    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t path[MAX_PATH]{};
    std::swprintf(
        path,
        MAX_PATH,
        L"%ls\\LivePin_Report_%04u%02u%02u_%02u%02u%02u.txt",
        wdir.c_str(),
        static_cast<unsigned>(st.wYear),
        static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay),
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond));

    const std::string report_u8 = WideToUtf8Lossy(path);
    const Status wr = WriteDiagnosticReportToFile(
        report_u8,
        "MANUAL_REPORT",
        "User-exported diagnostic report from system tray",
        log_file_path_utf8,
        nullptr);
    if (!wr.ok()) {
        return Result<std::string>::FromStatus(wr);
    }
    return Result<std::string>::Ok(report_u8);
}

}  // namespace livepin
