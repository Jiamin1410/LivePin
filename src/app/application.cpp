#include "livepin/app/application.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <cinttypes>
#include <cstdio>
#include <vector>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/gif/screen_capturer.h"
#include "livepin/platform/autostart.h"
#include "livepin/platform/crash_handler.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/sticky_clipboard.h"
#include "livepin/version.h"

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
    SetUiLanguage(ParseUiLanguage(config_.ui_language));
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

    InstallCrashDumpHandler(app_data_dir_ + "\\crashes", log_path_);
    config_.start_with_windows = IsWindowsAutostartEnabled();
    recent_captures_.SetEnabled(config_.recent_captures_enabled);

    const auto monitors = EnumerateDisplayMonitors();
    const PhysicalRect virtual_bounds = ComputeVirtualDesktopBounds(monitors.data(), monitors.size());
    LIVEPIN_LOG_INFO(
        "App",
        "LivePin v%s starting (monitors=%u, virtual_desktop=%dx%d @ %d,%d)",
        LIVEPIN_VERSION_STRING,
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
    selector_overlay_.SetCompletionCallback([this](SelectionOutcome outcome) {
        OnSelectionCompleted(std::move(outcome));
    });

    if (Status pip_st = pip_manager_.Initialize(hinstance_, host_hwnd_.Get()); !pip_st.ok()) {
        selector_overlay_.Shutdown();
        host_hwnd_.Reset();
        return pip_st;
    }
    pip_manager_.SetStateChangedCallback([this]() {
        tray_controller_.UpdatePipSessionCount(pip_manager_.ActiveSessionCount());
        if (pip_manager_.ActiveSessionCount() == 0 && sticky_manager_.ActiveSessionCount() == 0) {
            pinned_hidden_ = false;
            tray_controller_.UpdatePinnedHiddenState(false);
        }
    });
    pip_manager_.SetFrameActionCallback([this](uint32_t /*sid*/, PipFrameSnapshot snap, bool convert_to_sticky) {
        if (snap.bgra_pixels.empty() || snap.width <= 0 || snap.height <= 0) return;
        const uint32_t capture_id = RecordRecentCapture(
            convert_to_sticky ? TrUtf8("\xE7\x94\xBB\xE4\xB8\xAD\xE7\x94\xBB\xE8\xB4\xB4\xE7\xBA\xB8", "PiP Sticky")
                              : TrUtf8("\xE7\x94\xBB\xE4\xB8\xAD\xE7\x94\xBB\xE5\xA4\x8D\xE5\x88\xB6", "PiP Copy"),
            snap.screen_rect,
            snap.width,
            snap.height,
            snap.bgra_pixels);
        if (convert_to_sticky) {
            auto st = sticky_manager_.CreateFromBgra(
                snap.screen_rect, std::move(snap.bgra_pixels), snap.width, snap.height, config_, capture_id);
            if (!st.ok()) {
                tray_controller_.ShowBalloonNotification(Tr(L"\u8F6C\u8D34\u7EB8\u5931\u8D25", L"Convert to Sticky Failed"), Utf8ToWideLossy(st.status().message));
            }
        } else {
            const Status cb = WriteStickyImageToClipboard(
                host_hwnd_.Get(), snap.bgra_pixels.data(), snap.width, snap.height, snap.width * 4);
            if (cb.ok()) {
                tray_controller_.ShowBalloonNotification(
                    Tr(L"\u753B\u4E2D\u753B\u5DF2\u590D\u5236", L"PiP Frame Copied"),
                    Tr(L"\u5F53\u524D\u753B\u9762\u5DF2\u5199\u5165\u526A\u8D34\u677F\uFF0C\u53EF\u76F4\u63A5 Ctrl+V \u7C98\u8D34", L"Current frame copied to clipboard. Press Ctrl+V to paste."));
            } else {
                tray_controller_.ShowBalloonNotification(Tr(L"\u590D\u5236\u5931\u8D25", L"Copy Failed"), Utf8ToWideLossy(cb.message));
            }
        }
    });
    pip_manager_.SetWatchAlertCallback([this](uint32_t sid, RegionWatchEvent ev) {
        wchar_t title[64]{};
        std::swprintf(title, 64, Tr(L"LivePin \u753B\u4E2D\u753B #%u \u76D1\u63A7\u63D0\u9192", L"LivePin PiP #%u Watch Alert"), static_cast<unsigned>(sid));
        if (ev == RegionWatchEvent::kBecameIdle) {
            tray_controller_.ShowBalloonNotification(
                title,
                Tr(L"\u76D1\u63A7\u533A\u57DF\u5DF2\u505C\u6B62\u53D8\u52A8\uFF08\u7F16\u8BD1 / \u4E0B\u8F7D\u6216\u4EFB\u52A1\u53EF\u80FD\u5DF2\u5B8C\u6210\uFF09",
                   L"Watched region stopped changing (build / download may be finished)."));
        } else if (ev == RegionWatchEvent::kChanged) {
            tray_controller_.ShowBalloonNotification(
                title,
                Tr(L"\u68C0\u6D4B\u5230\u76D1\u63A7\u533A\u57DF\u753B\u9762\u53D1\u751F\u53D8\u5316",
                   L"Visual change detected in watched region."));
        }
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
        if (count == 0 && pip_manager_.ActiveSessionCount() == 0) {
            pinned_hidden_ = false;
            tray_controller_.UpdatePinnedHiddenState(false);
        }
    });
    sticky_manager_.SetPrivacySyncCallback(
        [this](uint32_t capture_id, int32_t width, int32_t height, std::vector<uint8_t> redacted_bgra) {
            if (recent_captures_.UpdatePixelsById(capture_id, width, height, std::move(redacted_bgra))) {
                recent_window_.Refresh();
            }
        });

    hotkey_manager_.AttachWindow(host_hwnd_.Get());
    hotkey_manager_.SetCallback([this](HotkeyAction action) { OnHotkeyTriggered(action); });
    hotkey_manager_.ApplyConfig(config_.hotkeys);

    tray_controller_.SetCommandCallback([this](TrayCommand cmd) { OnTrayCommand(cmd); });
    if (Status tray_st = tray_controller_.Initialize(
            host_hwnd_.Get(),
            hinstance_,
            Tr(L"LivePin - 动态屏幕效率工具", L"LivePin - Native Screen Utility"));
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

    // Start low-overhead UI hang watchdog (probes host_hwnd_ every 3s, dumps on >= 5s freeze).
    StartUiHangWatchdog(host_hwnd_.Get(), 3000, 5000);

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

    StopUiHangWatchdog();
    recent_window_.Close();
    recent_captures_.Clear();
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
    if (action == HotkeyAction::kToggleHideAll) {
        ToggleHideAllPinnedWindows();
        return;
    }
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
        case HotkeyAction::kToggleHideAll:
            return;
    }

    double wakeup_ms = 0.0;
    const Status st = selector_overlay_.Activate(intent, &wakeup_ms);
    if (!st.ok()) {
        LIVEPIN_LOG_ERROR("App", "Failed to activate region selector: %s", st.message.c_str());
    } else {
        LIVEPIN_LOG_INFO("App", "Region selector activated in %.2f ms", wakeup_ms);
    }
}

void Application::OnSelectionCompleted(SelectionOutcome outcome) {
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
        case SelectorAction::kConfirmCopyImage:
            action_name = "CopyImage";
            action_cn = L"直接复制截图";
            break;
        case SelectorAction::kConfirmSaveImage:
            action_name = "SaveImage";
            action_cn = L"保存截图为 PNG";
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
                Tr(L"画中画创建失败", L"Live PiP Failed"),
                Utf8ToWideLossy(pip_res.status().message));
        }
        return;
    }
    if (outcome.action == SelectorAction::kConfirmInstantGif) {
        const Status gif_st = gif_recorder_.StartRecording(outcome.selection_rect, config_.gif);
        if (!gif_st.ok()) {
            tray_controller_.ShowBalloonNotification(
                Tr(L"极速录 GIF 启动失败", L"GIF Recording Failed"),
                Utf8ToWideLossy(gif_st.message));
        }
        return;
    }
    if (outcome.action == SelectorAction::kConfirmLiveSticky ||
        outcome.action == SelectorAction::kConfirmCopyImage ||
        outcome.action == SelectorAction::kConfirmSaveImage) {
        const PhysicalRect& rect = outcome.selection_rect;
        std::vector<uint8_t> pixels;
        if (outcome.HasCapturedImage() &&
            outcome.captured_width == rect.width &&
            outcome.captured_height == rect.height) {
            pixels = std::move(outcome.captured_bgra);
        } else {
            auto capturer = CreateScreenCapturer(rect, true);
            if (!capturer) {
                tray_controller_.ShowBalloonNotification(Tr(L"截图失败", L"Capture Failed"), Tr(L"无法初始化屏幕采集器", L"Could not initialize screen capturer"));
                return;
            }
            pixels.assign(static_cast<size_t>(rect.width) * static_cast<size_t>(rect.height) * 4u, 0);
            const Status cap_st = capturer->CaptureInto(pixels.data(), rect.width * 4);
            if (!cap_st.ok()) {
                tray_controller_.ShowBalloonNotification(Tr(L"截图失败", L"Capture Failed"), Utf8ToWideLossy(cap_st.message));
                return;
            }
        }

        if (outcome.action == SelectorAction::kConfirmLiveSticky) {
            const uint32_t capture_id = RecordRecentCapture(TrUtf8("\xE8\xB4\xB4\xE7\xBA\xB8", "Sticky"), rect, rect.width, rect.height, pixels);
            auto sticky_res = sticky_manager_.CreateFromBgra(
                rect, std::move(pixels), rect.width, rect.height, config_, capture_id);
            if (!sticky_res.ok()) {
                tray_controller_.ShowBalloonNotification(
                    Tr(L"活贴纸创建失败", L"Sticky Creation Failed"),
                    Utf8ToWideLossy(sticky_res.status().message));
            }
            return;
        }

        if (outcome.action == SelectorAction::kConfirmCopyImage) {
            RecordRecentCapture(TrUtf8("\xE6\xA1\x86\xE9\x80\x89\xE5\xA4\x8D\xE5\x88\xB6", "Copy"), rect, rect.width, rect.height, pixels);
            const Status cb_st = WriteStickyImageToClipboard(
                host_hwnd_.Get(), pixels.data(), rect.width, rect.height, rect.width * 4);
            if (cb_st.ok()) {
                tray_controller_.ShowBalloonNotification(
                    Tr(L"截图已复制", L"Screenshot Copied"),
                    Tr(L"选区图片已写入剪贴板，可直接 Ctrl+V 粘贴", L"Copied to clipboard. Press Ctrl+V to paste."));
            } else {
                tray_controller_.ShowBalloonNotification(Tr(L"复制失败", L"Copy Failed"), Utf8ToWideLossy(cb_st.message));
            }
            return;
        }

        RecordRecentCapture(TrUtf8("\xE6\xA1\x86\xE9\x80\x89\xE4\xBF\x9D\xE5\xAD\x98", "Save"), rect, rect.width, rect.height, pixels);
        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        wchar_t file_buf[MAX_PATH]{};
        std::swprintf(
            file_buf,
            MAX_PATH,
            L"LivePin_%04u%02u%02u_%02u%02u%02u.png",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond));

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = host_hwnd_.Get();
        ofn.lpstrFilter = Tr(L"PNG \u56FE\u7247 (*.png)\0*.png\0\u6240\u6709\u6587\u4EF6 (*.*)\0*.*\0",
                             L"PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0");
        ofn.lpstrFile = file_buf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"png";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (::GetSaveFileNameW(&ofn)) {
            const Status save_st = SaveBgraImageToPngFile(
                file_buf, pixels.data(), rect.width, rect.height, rect.width * 4);
            if (save_st.ok()) {
                tray_controller_.ShowBalloonNotification(Tr(L"截图已保存", L"Screenshot Saved"), file_buf);
            } else {
                tray_controller_.ShowBalloonNotification(Tr(L"保存失败", L"Save Failed"), Utf8ToWideLossy(save_st.message));
            }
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
        case TrayCommand::kCloseAllPips:
            pip_manager_.CloseAllSessions();
            break;
        case TrayCommand::kStopGifRecording:
            gif_recorder_.StopRecording();
            break;
        case TrayCommand::kCloseAllStickies:
            sticky_manager_.CloseAllSessions();
            break;
        case TrayCommand::kToggleHideAllPinned:
            ToggleHideAllPinnedWindows();
            break;
        case TrayCommand::kRestoreLatestCapture:
            RestoreLatestCaptureAsSticky();
            break;
        case TrayCommand::kOpenRecentCaptures:
            OpenRecentCapturesWindow();
            break;
        case TrayCommand::kOpenSettings:
            OpenSettingsWindow();
            break;
        case TrayCommand::kToggleLanguage:
            ToggleUiLanguage();
            break;
        case TrayCommand::kReloadConfig:
            ReloadConfiguration();
            break;
        case TrayCommand::kOpenConfigFolder:
            OpenConfigurationFolder();
            break;
        case TrayCommand::kExportDiagnosticReport:
            ExportDiagnosticReport();
            break;
        case TrayCommand::kExitApp:
            if (host_hwnd_.IsValid()) {
                ::PostMessageW(host_hwnd_.Get(), WM_CLOSE, 0, 0);
            }
            break;
    }
}

uint32_t Application::RecordRecentCapture(
    const char* source_tag_utf8,
    const PhysicalRect& rect,
    int32_t width,
    int32_t height,
    const std::vector<uint8_t>& bgra_pixels) {
    if (!recent_captures_.IsEnabled() || width <= 0 || height <= 0 || bgra_pixels.empty()) {
        return 0;
    }
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    char ts_buf[16]{};
    std::snprintf(
        ts_buf,
        sizeof(ts_buf),
        "%02u:%02u:%02u",
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond));
    const uint32_t id = recent_captures_.Push(
        ts_buf,
        source_tag_utf8 != nullptr ? source_tag_utf8 : "",
        rect,
        width,
        height,
        bgra_pixels);
    tray_controller_.UpdateRecentCaptureCount(recent_captures_.Count());
    recent_window_.Refresh();
    return id;
}

void Application::RestoreLatestCaptureAsSticky() {
    const RecentCaptureItem* latest = recent_captures_.Latest();
    if (latest == nullptr) {
        return;
    }
    HandleRecentCaptureAction(latest->id, RecentCaptureAction::kPinSticky);
}

void Application::OpenRecentCapturesWindow() {
    const Status st = recent_window_.Show(
        hinstance_,
        nullptr,
        &recent_captures_,
        [this](uint32_t cid, RecentCaptureAction act) {
            HandleRecentCaptureAction(cid, act);
        });
    if (!st.ok()) {
        LIVEPIN_LOG_WARN("App", "Failed to open RecentCapturesWindow: %s", st.message.c_str());
    }
}

void Application::HandleRecentCaptureAction(uint32_t capture_id, RecentCaptureAction action) {
    if (action == RecentCaptureAction::kClearAll) {
        recent_captures_.Clear();
        tray_controller_.UpdateRecentCaptureCount(0);
        return;
    }
    const RecentCaptureItem* item = recent_captures_.FindById(capture_id);
    if (item == nullptr || item->bgra_pixels.empty() || item->width <= 0 || item->height <= 0) {
        return;
    }

    if (action == RecentCaptureAction::kCopy) {
        const Status cb = WriteStickyImageToClipboard(
            host_hwnd_.Get(), item->bgra_pixels.data(), item->width, item->height, item->width * 4);
        if (cb.ok()) {
            tray_controller_.ShowBalloonNotification(
                Tr(L"\u5DF2\u91CD\u65B0\u590D\u5236\u622A\u56FE", L"Capture Copied"),
                Tr(L"\u56FE\u7247\u5DF2\u5199\u5165\u526A\u8D34\u677F\uFF0C\u53EF\u76F4\u63A5 Ctrl+V \u7C98\u8D34", L"Image copied to clipboard. Press Ctrl+V to paste."));
        }
        return;
    }

    if (action == RecentCaptureAction::kPinSticky) {
        const PhysicalRect snap_rect = item->source_rect;
        const int32_t snap_w = item->width;
        const int32_t snap_h = item->height;
        std::vector<uint8_t> snap_pixels = item->bgra_pixels;
        auto st = sticky_manager_.CreateFromBgra(
            snap_rect, std::move(snap_pixels), snap_w, snap_h, config_, capture_id);
        if (!st.ok()) {
            tray_controller_.ShowBalloonNotification(Tr(L"\u6062\u590D\u8D34\u7EB8\u5931\u8D25", L"Restore Sticky Failed"), Utf8ToWideLossy(st.status().message));
        }
        return;
    }

    if (action == RecentCaptureAction::kSavePng) {
        // Snapshot owned image payload BEFORE modal GetSaveFileNameW() pumps messages,
        // preventing dangling pointer if recent_captures_ mutates while the dialog is open.
        const int32_t snap_w = item->width;
        const int32_t snap_h = item->height;
        const std::vector<uint8_t> snap_pixels = item->bgra_pixels;

        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        wchar_t file_buf[MAX_PATH]{};
        std::swprintf(
            file_buf,
            MAX_PATH,
            L"LivePin_%04u%02u%02u_%02u%02u%02u.png",
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond));
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = recent_window_.IsOpen() ? recent_window_.Hwnd() : host_hwnd_.Get();
        ofn.lpstrFilter = Tr(L"PNG \u56FE\u7247 (*.png)\0*.png\0\u6240\u6709\u6587\u4EF6 (*.*)\0*.*\0",
                             L"PNG Image (*.png)\0*.png\0All Files (*.*)\0*.*\0");
        ofn.lpstrFile = file_buf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"png";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (::GetSaveFileNameW(&ofn)) {
            const Status save_st = SaveBgraImageToPngFile(
                file_buf, snap_pixels.data(), snap_w, snap_h, snap_w * 4);
            if (save_st.ok()) {
                tray_controller_.ShowBalloonNotification(Tr(L"\u622A\u56FE\u5DF2\u4FDD\u5B58", L"Screenshot Saved"), file_buf);
            } else {
                tray_controller_.ShowBalloonNotification(Tr(L"\u4FDD\u5B58\u5931\u8D25", L"Save Failed"), Utf8ToWideLossy(save_st.message));
            }
        }
    }
}

void Application::ToggleHideAllPinnedWindows() {
    if (pip_manager_.ActiveSessionCount() == 0 && sticky_manager_.ActiveSessionCount() == 0) {
        pinned_hidden_ = false;
        tray_controller_.UpdatePinnedHiddenState(false);
        return;
    }
    pinned_hidden_ = !pinned_hidden_;
    pip_manager_.SetAllWindowsHidden(pinned_hidden_);
    sticky_manager_.SetAllWindowsHidden(pinned_hidden_);
    tray_controller_.UpdatePinnedHiddenState(pinned_hidden_);
    LIVEPIN_LOG_INFO("App", "Pinned windows visibility toggled: hidden=%s", pinned_hidden_ ? "true" : "false");
}

void Application::ToggleUiLanguage() {
    const UiLanguage next = IsEnglishUi() ? UiLanguage::kZhCn : UiLanguage::kEnUs;
    config_.ui_language = UiLanguageToCode(next);
    SetUiLanguage(next);
    (void)SaveAppConfigToFileAtomic(config_path_, config_);
    tray_controller_.UpdateTooltip(Tr(L"LivePin - 动态屏幕效率工具", L"LivePin - Native Screen Utility"));
    recent_window_.Refresh();
    if (settings_window_.IsOpen()) {
        settings_window_.Close();
        OpenSettingsWindow();
    }
    LIVEPIN_LOG_INFO("App", "Switched UI language to %s", config_.ui_language.c_str());
    tray_controller_.ShowBalloonNotification(
        Tr(L"语言已切换", L"Language Switched"),
        Tr(L"界面语言已切换为简体中文", L"Interface language switched to English."));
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
    // Test-register new hotkeys BEFORE persisting so conflicts are caught and rolled back cleanly.
    const bool hotkeys_ok = hotkey_manager_.ApplyConfig(next_config.hotkeys);
    if (!hotkeys_ok) {
        std::wstring conflicts;
        for (const auto& entry : hotkey_manager_.Entries()) {
            if (entry.binding.IsValid() && !entry.registered) {
                if (!conflicts.empty()) conflicts += L"\n";
                conflicts += L"  \u2022 ";
                switch (entry.action) {
                    case HotkeyAction::kRegionSelect: conflicts += Tr(L"\u667A\u80FD\u6846\u9009", L"Region Selector"); break;
                    case HotkeyAction::kLiveSticky: conflicts += Tr(L"\u622A\u56FE", L"Screenshot"); break;
                    case HotkeyAction::kLivePip: conflicts += Tr(L"\u5C40\u90E8\u753B\u4E2D\u753B", L"Live PiP"); break;
                    case HotkeyAction::kInstantGif: conflicts += Tr(L"\u6781\u901F\u5F55 GIF", L"Record GIF"); break;
                    case HotkeyAction::kToggleHideAll: conflicts += Tr(L"\u9690\u85CF\u7F6E\u9876\u7A97", L"Hide Pinned"); break;
                }
                conflicts += L" (" + Utf8ToWideLossy(FormatHotkeyChord(entry.binding)) + L")";
            }
        }
        // Keep hotkeys suspended while SettingsWindow remains open for re-recording;
        // on_close_ will automatically restore previous config_.hotkeys if user cancels.
        hotkey_manager_.UnregisterAll();

        const std::wstring msg =
            std::wstring(Tr(
                L"\u4EE5\u4E0B\u5FEB\u6377\u952E\u5DF2\u88AB\u7CFB\u7EDF\u6216\u5176\u4ED6\u8F6F\u4EF6\u5360\u7528\uFF0C\u672A\u4FDD\u5B58\u66F4\u6539\uFF1A\n\n",
                L"The following hotkeys are already in use by the system or another app. Changes were not saved:\n\n")) +
            conflicts +
            Tr(L"\n\n\u8BF7\u70B9\u51FB\u5BF9\u5E94\u8F93\u5165\u6846\u91CD\u65B0\u5F55\u5236\u5176\u4ED6\u7EC4\u5408\u952E\u3002",
               L"\n\nClick the corresponding box to record a different shortcut.");
        ::MessageBoxW(
            settings_window_.Hwnd(),
            msg.c_str(),
            Tr(L"LivePin \u5FEB\u6377\u952E\u51B2\u7A81", L"LivePin Hotkey Conflict"),
            MB_ICONWARNING | MB_OK);
        return false;
    }

    const Status save_st = SaveAppConfigToFileAtomic(config_path_, next_config);
    if (!save_st.ok()) {
        hotkey_manager_.UnregisterAll();
        LIVEPIN_LOG_WARN("App", "Failed to save config: %s", save_st.message.c_str());
        ::MessageBoxW(
            settings_window_.Hwnd(),
            Utf8ToWideLossy(save_st.message).c_str(),
            Tr(L"LivePin \u4FDD\u5B58\u914D\u7F6E\u5931\u8D25", L"LivePin Save Config Failed"),
            MB_ICONERROR | MB_OK);
        return false;
    }

    config_ = next_config;
    SetUiLanguage(ParseUiLanguage(config_.ui_language));
    Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
    recent_captures_.SetEnabled(config_.recent_captures_enabled);
    tray_controller_.UpdateRecentCaptureCount(recent_captures_.Count());
    tray_controller_.UpdateTooltip(Tr(L"LivePin - 动态屏幕效率工具", L"LivePin - Native Screen Utility"));
    recent_window_.Refresh();
    tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());

    const Status auto_st = SetWindowsAutostartEnabled(config_.start_with_windows);
    if (!auto_st.ok()) {
        LIVEPIN_LOG_WARN("App", "Autostart registry sync failed: %s", auto_st.message.c_str());
    }

    LIVEPIN_LOG_INFO("App", "Settings saved and applied live");
    tray_controller_.ShowBalloonNotification(
        Tr(L"LivePin \u8BBE\u7F6E\u5DF2\u751F\u6548", L"LivePin Settings Applied"),
        Tr(L"\u65B0\u7684\u5FEB\u6377\u952E\u4E0E\u53C2\u6570\u5DF2\u4FDD\u5B58\u5E76\u5B9E\u65F6\u5E94\u7528", L"Settings saved and applied live."));
    return true;
}

void Application::ReloadConfiguration() {
    auto loaded = LoadAppConfigFromFile(config_path_);
    if (!loaded.ok()) {
        LIVEPIN_LOG_WARN("App", "Failed to reload config: %s", loaded.status().message.c_str());
        tray_controller_.ShowBalloonNotification(Tr(L"LivePin 配置重载失败", L"Config Reload Failed"), Utf8ToWideLossy(loaded.status().message));
        return;
    }
    config_ = loaded.TakeValue();
    SetUiLanguage(ParseUiLanguage(config_.ui_language));
    Logger::Instance().SetMinLevel(ParseLogLevel(config_.log_level));
    recent_captures_.SetEnabled(config_.recent_captures_enabled);
    tray_controller_.UpdateRecentCaptureCount(recent_captures_.Count());
    tray_controller_.UpdateTooltip(Tr(L"LivePin - 动态屏幕效率工具", L"LivePin - Native Screen Utility"));
    recent_window_.Refresh();
    hotkey_manager_.ApplyConfig(config_.hotkeys);
    tray_controller_.UpdateHotkeyStatus(hotkey_manager_.Entries());
    LIVEPIN_LOG_INFO("App", "Configuration reloaded successfully");
    tray_controller_.ShowBalloonNotification(L"LivePin", Tr(L"配置文件与全局快捷键已重新加载", L"Configuration and hotkeys reloaded."));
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

void Application::ExportDiagnosticReport() noexcept {
    const auto res = ExportDiagnosticReportBundle(app_data_dir_ + "\\crashes", log_path_);
    if (!res.ok()) {
        LIVEPIN_LOG_WARN("App", "ExportDiagnosticReport failed: %s", res.status().message.c_str());
        tray_controller_.ShowBalloonNotification(
            Tr(L"\u5BFC\u51FA\u9519\u8BEF\u62A5\u544A\u5931\u8D25", L"Diagnostic Report Failed"),
            Utf8ToWideLossy(res.status().message));
        return;
    }

    const std::wstring report_wpath = Utf8ToWideLossy(res.value());
    LIVEPIN_LOG_INFO("App", "Exported user diagnostic report: %s", res.value().c_str());
    const std::wstring explorer_arg = L"/select,\"" + report_wpath + L"\"";
    (void)::ShellExecuteW(nullptr, L"open", L"explorer.exe", explorer_arg.c_str(), nullptr, SW_SHOWNORMAL);

    tray_controller_.ShowBalloonNotification(
        Tr(L"\u9519\u8BEF\u62A5\u544A\u5DF2\u751F\u6210", L"Diagnostic Report Exported"),
        Tr(L"\u5DF2\u5728\u8D44\u6E90\u7BA1\u7406\u5668\u4E2D\u5B9A\u4F4D\u62A5\u544A\u6587\u4EF6\uFF0C\u53EF\u76F4\u63A5\u9644\u5728 GitHub Issue \u53CD\u9988\u7ED9\u4F5C\u8005",
           L"Opened report in Explorer. Attach it to a GitHub Issue to help diagnose problems."));
}

}  // namespace livepin
