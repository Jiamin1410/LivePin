#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <cwchar>

#include "livepin/app/application.h"
#include "livepin/core/utf8.h"

namespace {

class ScopedLocalArgv {
public:
    explicit ScopedLocalArgv(LPWSTR* argv) noexcept : argv_(argv) {}
    ~ScopedLocalArgv() noexcept {
        if (argv_ != nullptr) {
            ::LocalFree(argv_);
        }
    }
    ScopedLocalArgv(const ScopedLocalArgv&) = delete;
    ScopedLocalArgv& operator=(const ScopedLocalArgv&) = delete;

    LPWSTR* Get() const noexcept { return argv_; }

private:
    LPWSTR* argv_;
};

livepin::AppLaunchOptions ParseCommandLineOptions() {
    livepin::AppLaunchOptions opts{};
    int argc = 0;
    ScopedLocalArgv argv(::CommandLineToArgvW(::GetCommandLineW(), &argc));
    if (argv.Get() == nullptr || argc <= 1) {
        return opts;
    }

    for (int i = 1; i < argc; ++i) {
        const wchar_t* arg = argv.Get()[i];
        if (std::wcscmp(arg, L"--allow-multi-instance") == 0) {
            opts.allow_multi_instance = true;
        } else if (std::wcscmp(arg, L"--smoke-test-ms") == 0 && i + 1 < argc) {
            wchar_t* end_ptr = nullptr;
            const unsigned long ms = std::wcstoul(argv.Get()[++i], &end_ptr, 10);
            if (ms > 0 && ms <= 600000UL) {
                opts.smoke_test_exit_ms = static_cast<uint32_t>(ms);
            }
        } else if (std::wcscmp(arg, L"--benchmark-selector") == 0 && i + 1 < argc) {
            wchar_t* end_ptr = nullptr;
            const unsigned long cycles = std::wcstoul(argv.Get()[++i], &end_ptr, 10);
            if (cycles > 0 && cycles <= 5000UL) {
                opts.benchmark_selector_cycles = static_cast<uint32_t>(cycles);
            }
        } else if (std::wcscmp(arg, L"--config") == 0 && i + 1 < argc) {
            opts.custom_config_path = livepin::WideToUtf8Lossy(argv.Get()[++i]);
        }
    }
    return opts;
}

}  // namespace

int WINAPI WinMain(
    HINSTANCE hinstance,
    HINSTANCE /*prev_instance*/,
    LPSTR /*cmd_line*/,
    int /*show_cmd*/) {
    const livepin::AppLaunchOptions options = ParseCommandLineOptions();

    livepin::Application app;
    const livepin::Status init_status = app.Initialize(hinstance, options);
    if (!init_status.ok()) {
        if (init_status.code == livepin::ErrorCode::kAlreadyExists) {
            return 0;
        }
        const std::wstring err_msg = livepin::Utf8ToWideLossy(init_status.message);
        ::MessageBoxW(
            nullptr,
            err_msg.c_str(),
            L"LivePin 启动失败",
            MB_ICONERROR | MB_OK);
        return 1;
    }

    const int exit_code = app.RunMessageLoop();
    app.Shutdown();
    return exit_code;
}
