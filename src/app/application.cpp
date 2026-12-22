#include "livepin/app/application.h"

#include <commctrl.h>
#include <shellapi.h>

#include <cinttypes>
#include <cstdio>

#include "livepin/core/utf8.h"
#include "livepin/platform/autostart.h"
#include "livepin/platform/crash_handler.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr wchar_t kHostWindowClassName[] = L"LivePin.HostWindow.v1";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\LivePin_SingleInstance_Mutex_v1";
constexpr UINT_PTR kSmokeTestTimerId = 0x5010;

bool EnsureDirectoryExistsWide(const std::wstring& dir_path) noexcept {
    if (dir_path.empty()) {
        return false;
    }
    if (::CreateDirectoryW(dir_path.c_str(), nullptr)) {
        return true;
    }
    return ::GetLastError() == ERROR_ALREADY_EXISTS;
}

std::string ResolveDefaultDataDirectory() {
    wchar_t env_buf[MAX_PATH * 2]{};
    const DWORD len = ::GetEnvironmentVariableW(
        L"LOCALAPPDATA",
        env_buf,
        static_cast<DWORD>(sizeof(env_buf) / sizeof(env_buf[0])));
    std::wstring base_dir;
    if (len > 0 && len < (sizeof(env_buf) / sizeof(env_buf[0]))) {
        base_dir.assign(env_buf, len);
        if (!base_dir.empty() && base_dir.back() != L'\\' && base_dir.back() != L'/') {
            base_dir.push_back(L'\\');
        }
        base_dir += L"LivePin";
    } else {
        wchar_t exe_path[MAX_PATH * 2]{};
        const DWORD exe_len = ::GetModuleFileNameW(
            nullptr,
            exe_path,
            static_cast<DWORD>(sizeof(exe_path) / sizeof(exe_path[0])));
        base_dir.assign(exe_path, exe_len);
        const size_t slash = base_dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            base_dir.resize(slash);
        }
        base_dir += L"\\data";
    }
    EnsureDirectoryExistsWide(base_dir);
    EnsureDirectoryExistsWide(base_dir + L"\\logs");
    return WideToUtf8Lossy(base_dir);
}

std::string ExtractParentDirectoryUtf8(std::string_view file_path) {
    const size_t slash = file_path.find_last_of("\\/");
    if (slash == std::string_view::npos) {
        return ".";
    }
    return std::string(file_path.substr(0, slash));
}

}  // namespace

Application::~Application() noexcept {
    Shutdown();
}

Status Application::EnsureSingleInstance() noexcept {
    if (options_.allow_multi_instance) {
        return Status::Ok();
    }
    UniqueKernelHandle mutex(::CreateMutexW(nullptr, FALSE, kSingleInstanceMutexName));
    const DWORD err = ::GetLastError();
    if (!mutex.IsValid()) {
        return Status::Error(ErrorCode::kSystemApiFailure, "CreateMutexW failed", err);
    }
    if (err == ERROR_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kAlreadyExists, "LivePin is already running in system tray");
    }
    instance_mutex_ = std::move(mutex);
    return Status::Ok();
}

Status Application::ResolvePathsAndLoadConfig(const std::string& custom_config_path) {
    if (!custom_config_path.empty()) {
        config_path_ = custom_config_path;
        app_data_dir_ = ExtractParentDirectoryUtf8(config_path_);
        const auto wide_dir = Utf8ToWideLossy(app_data_dir_);
        EnsureDirectoryExistsWide(wide_dir);
        EnsureDirectoryExistsWide(wide_dir + L"\\logs");
    } else {
        app_data_dir_ = ResolveDefaultDataDirectory();
        config_path_ = app_data_dir_ + "\\config.json";
    }
    log_path_ = app_data_dir_ + "\\logs\\livepin.log";

    Logger::Instance().ConfigureFileSink(log_path_);

    auto loaded = LoadAppConfigFromFile(config_path_);
    if (loaded.ok()) {
        config_ = loaded.TakeValue();
        Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
        LIVEPIN_LOG_INFO("App", "Loaded configuration from %s", config_path_.c_str());
    } else if (loaded.status().code == ErrorCode::kNotFound) {
        config_ = AppConfig::WithDefaults();
        Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
        const Status save_st = SaveAppConfigToFileAtomic(config_path_, config_);
        if (save_st.ok()) {
            LIVEPIN_LOG_INFO("App", "Initialized default configuration at %s", config_path_.c_str());
        } else {
            LIVEPIN_LOG_WARN("App", "Could not persist initial config (%s)", save_st.message.c_str());
        }
    } else {
        config_ = AppConfig::WithDefaults();
        LIVEPIN_LOG_WARN(
            "App",
            "Config parse/read failed (%s); falling back to safe defaults",
            loaded.status().message.c_str());
    }
    return Status::Ok();
}

Status Application::CreateHostWindow() noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Application::HostWndProc;
    wc.hInstance = hinstance_;
    wc.lpszClassName = kHostWindowClassName;

    window_class_atom_ = ::RegisterClassExW(&wc);
    if (window_class_atom_ == 0) {
        const DWORD err = ::GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            LIVEPIN_LOG_WIN32("App", "RegisterClassExW", err);
            return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register host window class", err);
        }
    }

    // Hidden top-level window (not HWND_MESSAGE) so it receives system-wide broadcasts
    // such as Explorer's "TaskbarCreated" recovery message while occupying zero screen pixels.
    HWND hwnd = ::CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kHostWindowClassName,
        L"LivePinHost",
        WS_POPUP,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        hinstance_,
        this);
    if (hwnd == nullptr) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("App", "CreateWindowExW", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create hidden host window", err);
    }

    host_hwnd_.Reset(hwnd);
    return Status::Ok();
}

Status Application::Initialize(HINSTANCE hinstance, const AppLaunchOptions& options) {
    if (initialized_) {
        return Status::Ok();
    }
    hinstance_ = hinstance;
    options_ = options;

    EnablePerMonitorDpiAwarenessV2();

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    ::InitCommonControlsEx(&icc);

    if (Status single_st = EnsureSingleInstance(); !single_st.ok()) {
        return single_st;
    }

    if (Status cfg_st = ResolvePathsAndLoadConfig(options_.custom_config_path); !cfg_st.ok()) {
        return cfg_st;
    }

    InstallCrashDumpHandler(app_data_dir_ + "\\crashes");
    config_.start_with_windows = IsWindowsAutostartEnabled();

    const auto monitors = EnumerateDisplayMonitors();
    const PhysicalRect virtual_bounds = ComputeVirtualDesktopBounds(monitors.data(), monitors.size());
    LIVEPIN_LOG_INFO(
        "App",
        "LivePin v1.0.0 starting (monitors=%u, virtual_desktop=%dx%d @ %d,%d)",
        static_cast<unsigned>(monitors.size()),
        static_cast<int>(virtual_bounds.width),
        static_cast<int>(virtual_bounds.height),
        static_cast<int>(virtual_bounds.x),
        static_cast<int>(virtual_bounds.y));

    if (Status win_st = CreateHostWindow(); !win_st.ok()) {
        return win_st;
    }

    if (Status sel_st = selector_overlay_.Initialize(hinstance_); !sel_st.ok()) {
        host_hwnd_.Reset();
        return sel_st;
    }
    selector_overlay_.SetCompletionCallback([this](const SelectionOutcome& outcome) {
        OnSelectionCompleted(outcome);
    });

    if (Status pip_st = pip_manager_.Initialize(hinstance_, host_hwnd_.Get()); !pip_st.ok()) {
        selector_overlay_.Shutdown();
        host_hwnd_.Reset();
        return pip_st;
    }
    pip_manager_.SetStateChangedCallback([this]() {
        tray_controller_.UpdatePipSessionCounts(
            pip_manager_.ActiveSessionCount(),
            pip_manager_.ClickThroughSessionCount());
    });

    if (Status gif_st = gif_recorder_.Initialize(hinstance_, host_hwnd_.Get()); !gif_st.ok()) {
        pip_manager_.Shutdown();
        selector_overlay_.Shutdown();
        host_hwnd_.Reset();
        return gif_st;
    }
    gif_recorder_.SetStateChangedCallback([this](bool recording) {
        tray_controller_.UpdateGifRecordingState(recording);
    });

    const std::wstring models_dir = Utf8ToWideLossy(app_data_dir_ + "\\models");
    if (Status sticky_st = sticky_manager_.Initialize(hinstance_, host_hwnd_.Get(), models_dir); !sticky_st.ok()) {
        gif_recorder_.Shutdown();
        pip_manager_.Shutdown();
        selector_overlay_.Shutdown();
        host_hwnd_.Reset();
        return sticky_st;
    }
    sticky_manager_.SetStateChangedCallback([this](size_t count) {
        tray_controller_.UpdateStickySessionCount(count);
    });

    hotkey_manager_.AttachWindow(host_hwnd_.Get());
    hotkey_manager_.SetCallback([this](HotkeyAction action) { OnHotkeyTriggered(action); });
    hotkey_manager_.ApplyConfig(config_.hotkeys);

    tray_controller_.SetCommandCallback([this](TrayCommand cmd) { OnTrayCommand(cmd); });
    if (Status tray_st = tray_controller_.Initialize(
            host_hwnd_.Get(),
            hinstance_,
            L"LivePin - 动态屏幕效率工具");
        !tray_st.ok()) {
        selector_overlay_.Shutdown();
        hotkey_manager_.UnregisterAll();
        host_hwnd_.Reset();
        return tray_st;
    }
    tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());

    if (options_.benchmark_selector_cycles > 0) {
        auto bench = selector_overlay_.RunBenchmarkCycles(options_.benchmark_selector_cycles);
        if (bench.ok()) {
            const auto& r = bench.value();
            LIVEPIN_LOG_INFO(
                "Benchmark",
                "Selector %u cycles: avg=%.2f ms, p95=%.2f ms, max=%.2f ms | GDI %u->%u | USER %u->%u",
                static_cast<unsigned>(r.cycles_executed),
                r.avg_wakeup_ms,
                r.p95_wakeup_ms,
                r.max_wakeup_ms,
                static_cast<unsigned>(r.gdi_handles_before),
                static_cast<unsigned>(r.gdi_handles_after),
                static_cast<unsigned>(r.user_handles_before),
                static_cast<unsigned>(r.user_handles_after));
        } else {
            LIVEPIN_LOG_ERROR("Benchmark", "Selector benchmark failed: %s", bench.status().message.c_str());
        }
    }

    if (options_.smoke_test_exit_ms > 0) {
        ::SetTimer(host_hwnd_.Get(), kSmokeTestTimerId, options_.smoke_test_exit_ms, nullptr);
        LIVEPIN_LOG_INFO("App", "Smoke-test auto-exit armed for %u ms", options_.smoke_test_exit_ms);
    }

    initialized_ = true;
    return Status::Ok();
}

int Application::RunMessageLoop() noexcept {
    if (!initialized_ || !host_hwnd_.IsValid()) {
        return 1;
    }

    // Pure blocking kernel event loop: zero busy polling -> 0.0% idle CPU.
    MSG msg{};
    while (true) {
        const BOOL ret = ::GetMessageW(&msg, nullptr, 0, 0);
        if (ret == 0) {
            break;
        }
        if (ret == -1) {
            LIVEPIN_LOG_WIN32("App", "GetMessageW", ::GetLastError());
            return 1;
        }
        if (settings_window_.IsOpen() && ::IsDialogMessageW(settings_window_.Hwnd(), &msg)) {
            continue;
        }
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void Application::Shutdown() noexcept {
    if (!initialized_ && !host_hwnd_.IsValid() && !instance_mutex_.IsValid()) {
        return;
    }
    LIVEPIN_LOG_INFO("App", "Shutting down LivePin cleanly");

    settings_window_.Close();
    sticky_manager_.Shutdown();
    gif_recorder_.Shutdown();
    pip_manager_.Shutdown();
    selector_overlay_.Shutdown();
    tray_controller_.Shutdown();
    hotkey_manager_.UnregisterAll();
    host_hwnd_.Reset();

    if (window_class_atom_ != 0 && hinstance_ != nullptr) {
        ::UnregisterClassW(kHostWindowClassName, hinstance_);
        window_class_atom_ = 0;
    }

    instance_mutex_.Reset();
    initialized_ = false;
    UninstallCrashDumpHandler();
    Logger::Instance().Shutdown();
}

LRESULT CALLBACK Application::HostWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    Application* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<Application*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Application*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr) {
        return self->HandleMessage(hwnd, msg, wparam, lparam);
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT Application::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    if (tray_controller_.HandleWindowMessage(msg, wparam, lparam)) {
        return 0;
    }
    if (pip_manager_.HandleHostMessage(msg, wparam, lparam)) {
        return 0;
    }
    if (gif_recorder_.HandleHostMessage(msg, wparam, lparam)) {
        return 0;
    }
    if (sticky_manager_.HandleHostMessage(msg, wparam, lparam)) {
        return 0;
    }

    switch (msg) {
        case WM_HOTKEY:
            if (hotkey_manager_.HandleHotkeyMessage(wparam)) {
                return 0;
            }
            break;

        case WM_TIMER:
            if (wparam == kSmokeTestTimerId) {
                ::KillTimer(hwnd, kSmokeTestTimerId);
                LIVEPIN_LOG_INFO("App", "Smoke-test timer elapsed; requesting clean exit");
                ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            break;

        case WM_CLOSE:
            sticky_manager_.CloseAllSessions();
            gif_recorder_.Shutdown();
            pip_manager_.CloseAllSessions();
            tray_controller_.Shutdown();
            hotkey_manager_.UnregisterAll();
            ::DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            // Release ownership from UniqueHwnd since DestroyWindow has already completed.
            if (host_hwnd_.Get() == hwnd) {
                (void)host_hwnd_.Release();
            }
            ::PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

void Application::OnHotkeyTriggered(HotkeyAction action) {
    LIVEPIN_LOG_INFO("App", "Hotkey action triggered: %s", HotkeyActionToDisplayName(action));
    if (gif_recorder_.IsRecording() &&
        (action == HotkeyAction::kInstantGif || action == HotkeyAction::kRegionSelect)) {
        gif_recorder_.StopRecording();
        return;
    }
    SelectorEntryIntent intent = SelectorEntryIntent::kUnifiedPrompt;
    switch (action) {
        case HotkeyAction::kRegionSelect:
            intent = SelectorEntryIntent::kUnifiedPrompt;
            break;
        case HotkeyAction::kLiveSticky:
            intent = SelectorEntryIntent::kDirectLiveSticky;
            break;
        case HotkeyAction::kLivePip:
            intent = SelectorEntryIntent::kDirectLivePip;
            break;
        case HotkeyAction::kInstantGif:
            intent = SelectorEntryIntent::kDirectInstantGif;
            break;
    }

    double wakeup_ms = 0.0;
    const Status st = selector_overlay_.Activate(intent, &wakeup_ms);
    if (!st.ok()) {
        LIVEPIN_LOG_ERROR("App", "Failed to activate region selector: %s", st.message.c_str());
    } else {
        LIVEPIN_LOG_INFO("App", "Region selector activated in %.2f ms", wakeup_ms);
    }
}

void Application::OnSelectionCompleted(const SelectionOutcome& outcome) {
    if (outcome.action == SelectorAction::kCancel || outcome.action == SelectorAction::kNone) {
        LIVEPIN_LOG_INFO("App", "Region selection cancelled by user");
        return;
    }

    const char* action_name = "Unknown";
    const wchar_t* action_cn = L"未知动作";
    switch (outcome.action) {
        case SelectorAction::kConfirmLivePip:
            action_name = "LivePiP";
            action_cn = L"画中画置顶 (M2 接入)";
            break;
        case SelectorAction::kConfirmInstantGif:
            action_name = "InstantGIF";
            action_cn = L"极速录 GIF (M3 接入)";
            break;
        case SelectorAction::kConfirmLiveSticky:
            action_name = "LiveSticky";
            action_cn = L"活贴纸截图 (M4 接入)";
            break;
        default:
            break;
    }

    LIVEPIN_LOG_INFO(
        "App",
        "Selection confirmed -> %s | rect=(%d,%d %dx%d) | target_hwnd=0x%" PRIX64 " | rel=(%d,%d %dx%d)",
        action_name,
        static_cast<int>(outcome.selection_rect.x),
        static_cast<int>(outcome.selection_rect.y),
        static_cast<int>(outcome.selection_rect.width),
        static_cast<int>(outcome.selection_rect.height),
        outcome.target_window_id,
        static_cast<int>(outcome.window_relative_rect.x),
        static_cast<int>(outcome.window_relative_rect.y),
        static_cast<int>(outcome.window_relative_rect.width),
        static_cast<int>(outcome.window_relative_rect.height));

    if (outcome.action == SelectorAction::kConfirmLivePip) {
        auto pip_res = pip_manager_.CreateSession(outcome, config_.pip);
        if (!pip_res.ok()) {
            tray_controller_.ShowBalloonNotification(
                L"画中画创建失败",
                Utf8ToWideLossy(pip_res.status().message));
        }
        return;
    }
    if (outcome.action == SelectorAction::kConfirmInstantGif) {
        const Status gif_st = gif_recorder_.StartRecording(outcome.selection_rect, config_.gif);
        if (!gif_st.ok()) {
            tray_controller_.ShowBalloonNotification(
                L"极速录 GIF 启动失败",
                Utf8ToWideLossy(gif_st.message));
        }
        return;
    }
    if (outcome.action == SelectorAction::kConfirmLiveSticky) {
        auto sticky_res = sticky_manager_.CreateFromRegion(outcome, config_);
        if (!sticky_res.ok()) {
            tray_controller_.ShowBalloonNotification(
                L"活贴纸创建失败",
                Utf8ToWideLossy(sticky_res.status().message));
        }
        return;
    }

    wchar_t summary[160]{};
    std::swprintf(
        summary,
        sizeof(summary) / sizeof(summary[0]),
        L"已锁定选区 %d \u00D7 %d @ (%d, %d) -> %ls",
        static_cast<int>(outcome.selection_rect.width),
        static_cast<int>(outcome.selection_rect.height),
        static_cast<int>(outcome.selection_rect.x),
        static_cast<int>(outcome.selection_rect.y),
        action_cn);
    tray_controller_.ShowBalloonNotification(L"LivePin 智能框选完成", summary);
}

void Application::OnTrayCommand(TrayCommand cmd) {
    switch (cmd) {
        case TrayCommand::kRegionSelect:
            OnHotkeyTriggered(HotkeyAction::kRegionSelect);
            break;
        case TrayCommand::kLiveSticky:
            OnHotkeyTriggered(HotkeyAction::kLiveSticky);
            break;
        case TrayCommand::kLivePip:
            OnHotkeyTriggered(HotkeyAction::kLivePip);
            break;
        case TrayCommand::kInstantGif:
            OnHotkeyTriggered(HotkeyAction::kInstantGif);
            break;
        case TrayCommand::kRestorePipClickThrough:
            pip_manager_.DisableAllClickThrough();
            break;
        case TrayCommand::kCloseAllPips:
            pip_manager_.CloseAllSessions();
            break;
        case TrayCommand::kStopGifRecording:
            gif_recorder_.StopRecording();
            break;
        case TrayCommand::kCloseAllStickies:
            sticky_manager_.CloseAllSessions();
            break;
        case TrayCommand::kOpenSettings:
            OpenSettingsWindow();
            break;
        case TrayCommand::kReloadConfig:
            ReloadConfiguration();
            break;
        case TrayCommand::kOpenConfigFolder:
            OpenConfigurationFolder();
            break;
        case TrayCommand::kExitApp:
            if (host_hwnd_.IsValid()) {
                ::PostMessageW(host_hwnd_.Get(), WM_CLOSE, 0, 0);
            }
            break;
    }
}

void Application::OpenSettingsWindow() {
    const bool already_open = settings_window_.IsOpen();
    config_.start_with_windows = IsWindowsAutostartEnabled();
    if (!already_open) {
        // Temporarily suspend global hotkeys so pressing existing chords (e.g. Alt+1)
        // is captured directly by the Settings hotkey recorder instead of triggering actions.
        hotkey_manager_.UnregisterAll();
    }
    const Status st = settings_window_.Show(
        hinstance_,
        nullptr,
        config_,
        [this](const AppConfig& next_cfg) { return ApplyAndSaveConfiguration(next_cfg); },
        [this]() {
            if (initialized_ && host_hwnd_.IsValid()) {
                hotkey_manager_.ApplyConfig(config_.hotkeys);
                tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());
            }
        });
    if (!st.ok()) {
        if (!already_open) {
            hotkey_manager_.ApplyConfig(config_.hotkeys);
            tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());
        }
        LIVEPIN_LOG_WARN("App", "Failed to open SettingsWindow: %s", st.message.c_str());
    }
}

bool Application::ApplyAndSaveConfiguration(const AppConfig& next_config) {
    const Status save_st = SaveAppConfigToFileAtomic(config_path_, next_config);
    if (!save_st.ok()) {
        LIVEPIN_LOG_WARN("App", "Failed to save config: %s", save_st.message.c_str());
        ::MessageBoxW(
            settings_window_.Hwnd(),
            Utf8ToWideLossy(save_st.message).c_str(),
            L"LivePin \u4FDD\u5B58\u914D\u7F6E\u5931\u8D25",
            MB_ICONERROR | MB_OK);
        return false;
    }

    config_ = next_config;
    Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
    hotkey_manager_.ApplyConfig(config_.hotkeys);
    tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());

    const Status auto_st = SetWindowsAutostartEnabled(config_.start_with_windows);
    if (!auto_st.ok()) {
        LIVEPIN_LOG_WARN("App", "Autostart registry sync failed: %s", auto_st.message.c_str());
    }

    LIVEPIN_LOG_INFO("App", "Settings saved and applied live");
    tray_controller_.ShowBalloonNotification(L"LivePin \u8BBE\u7F6E\u5DF2\u751F\u6548", L"\u65B0\u7684\u5FEB\u6377\u952E\u4E0E\u53C2\u6570\u5DF2\u4FDD\u5B58\u5E76\u5B9E\u65F6\u5E94\u7528");
    return true;
}

void Application::ReloadConfiguration() {
    auto loaded = LoadAppConfigFromFile(config_path_);
    if (!loaded.ok()) {
        LIVEPIN_LOG_WARN("App", "Failed to reload config: %s", loaded.status().message.c_str());
        tray_controller_.ShowBalloonNotification(L"LivePin 配置重载失败", Utf8ToWideLossy(loaded.status().message));
        return;
    }
    config_ = loaded.TakeValue();
    Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
    hotkey_manager_.ApplyConfig(config_.hotkeys);
    tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());
    LIVEPIN_LOG_INFO("App", "Configuration reloaded successfully");
    tray_controller_.ShowBalloonNotification(L"LivePin", L"配置文件与全局快捷键已重新加载");
}

void Application::OpenConfigurationFolder() const noexcept {
    const std::wstring wide_dir = Utf8ToWideLossy(app_data_dir_);
    const HINSTANCE res = ::ShellExecuteW(
        nullptr,
        L"open",
        wide_dir.c_str(),
        nullptr,
        nullptr,
        SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) <= 32) {
        LIVEPIN_LOG_WARN("App", "ShellExecuteW failed to open folder %s", app_data_dir_.c_str());
    }
}

}  // namespace livepin
