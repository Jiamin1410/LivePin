#include "livepin/platform/crash_handler.h"

#include <cstdio>
#include <cstring>

#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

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

wchar_t g_dump_dir[MAX_PATH]{};
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;
bool g_handler_installed = false;

void EnsureDirectoryWide(const wchar_t* dir) noexcept {
    if (dir == nullptr || dir[0] == L'\0') return;
    ::CreateDirectoryW(dir, nullptr);
}

LONG WINAPI LivePinUnhandledExceptionFilter(EXCEPTION_POINTERS* ex) noexcept {
    if (g_dump_dir[0] != L'\0') {
        EnsureDirectoryWide(g_dump_dir);
        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        wchar_t path[MAX_PATH]{};
        std::swprintf(
            path,
            MAX_PATH,
            L"%ls\\LivePin_%04u%02u%02u_%02u%02u%02u_pid%lu.dmp",
            g_dump_dir,
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond),
            static_cast<unsigned long>(::GetCurrentProcessId()));

        const std::string utf8_path = WideToUtf8Lossy(path);
        const Status wr = WriteMiniDumpToFile(utf8_path, ex);
        const DWORD code = (ex != nullptr && ex->ExceptionRecord != nullptr)
                               ? ex->ExceptionRecord->ExceptionCode
                               : 0u;
        LIVEPIN_LOG_ERROR(
            "Crash",
            "Unhandled SEH exception 0x%08lX | minidump=%s (%s)",
            static_cast<unsigned long>(code),
            utf8_path.c_str(),
            wr.ok() ? "saved" : wr.message.c_str());
    }
    return (g_prev_filter != nullptr) ? g_prev_filter(ex) : EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void InstallCrashDumpHandler(std::string_view dump_dir_utf8) noexcept {
    const std::wstring wdir = Utf8ToWideLossy(dump_dir_utf8);
    if (!wdir.empty() && wdir.size() < MAX_PATH - 64) {
        std::wmemcpy(g_dump_dir, wdir.c_str(), wdir.size());
        g_dump_dir[wdir.size()] = L'\0';
        EnsureDirectoryWide(g_dump_dir);
    }
    if (!g_handler_installed) {
        g_prev_filter = ::SetUnhandledExceptionFilter(&LivePinUnhandledExceptionFilter);
        g_handler_installed = true;
    }
}

void UninstallCrashDumpHandler() noexcept {
    if (g_handler_installed) {
        ::SetUnhandledExceptionFilter(g_prev_filter);
        g_prev_filter = nullptr;
        g_handler_installed = false;
    }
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

}  // namespace livepin
