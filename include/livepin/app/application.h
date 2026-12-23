#ifndef LIVEPIN_APP_APPLICATION_H_
#define LIVEPIN_APP_APPLICATION_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>

#include "livepin/app/hotkey_manager.h"
#include "livepin/app/recent_captures_window.h"
#include "livepin/app/settings_window.h"
#include "livepin/app/tray_controller.h"
#include "livepin/core/json_config.h"
#include "livepin/core/recent_captures.h"
#include "livepin/core/status.h"
#include "livepin/gif/gif_recorder_controller.h"
#include "livepin/overlay/region_selector_overlay.h"
#include "livepin/pip/pip_session_manager.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/sticky/sticky_session_manager.h"

namespace livepin {

struct AppLaunchOptions {
    // Optional automated verification timer: if > 0, exits cleanly after N ms.
    // Normal production run has smoke_test_exit_ms == 0 (zero timers, 0.0% idle CPU).
    uint32_t smoke_test_exit_ms = 0;
    // Automated M1 quality gate: runs N open -> D2D render -> cancel cycles and prints telemetry.
    uint32_t benchmark_selector_cycles = 0;
    bool allow_multi_instance = false;
    std::string custom_config_path;
};

class Application {
public:
    Application() = default;
    ~Application() noexcept;

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    Status Initialize(HINSTANCE hinstance, const AppLaunchOptions& options);
    int RunMessageLoop() noexcept;
    void Shutdown() noexcept;

    const AppConfig& Config() const noexcept { return config_; }
    const std::string& ConfigFilePath() const noexcept { return config_path_; }

private:
    static LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    Status EnsureSingleInstance() noexcept;
    Status ResolvePathsAndLoadConfig(const std::string& custom_config_path);
    Status CreateHostWindow() noexcept;

    void OnHotkeyTriggered(HotkeyAction action);
    void OnTrayCommand(TrayCommand cmd);
    void OnSelectionCompleted(const SelectionOutcome& outcome);
    void OpenSettingsWindow();
    void OpenRecentCapturesWindow();
    void RestoreLatestCaptureAsSticky();
    uint32_t RecordRecentCapture(
        const char* source_tag_utf8,
        const PhysicalRect& rect,
        int32_t width,
        int32_t height,
        const std::vector<uint8_t>& bgra_pixels);
    void HandleRecentCaptureAction(uint32_t capture_id, RecentCaptureAction action);
    void ToggleHideAllPinnedWindows();
    void ToggleUiLanguage();
    bool ApplyAndSaveConfiguration(const AppConfig& next_config);
    void ReloadConfiguration();
    void OpenConfigurationFolder() const noexcept;
    void ExportDiagnosticReport() noexcept;

    HINSTANCE hinstance_ = nullptr;
    AppLaunchOptions options_;
    UniqueKernelHandle instance_mutex_;
    ATOM window_class_atom_ = 0;
    UniqueHwnd host_hwnd_;

    std::string app_data_dir_;
    std::string config_path_;
    std::string log_path_;
    AppConfig config_ = AppConfig::WithDefaults();

    HotkeyManager hotkey_manager_;
    TrayController tray_controller_;
    RegionSelectorOverlay selector_overlay_;
    PipSessionManager pip_manager_;
    GifRecorderController gif_recorder_;
    StickySessionManager sticky_manager_;
    SettingsWindow settings_window_;
    RecentCaptureStore recent_captures_;
    RecentCapturesWindow recent_window_;
    bool pinned_hidden_ = false;
    bool initialized_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_APP_APPLICATION_H_
