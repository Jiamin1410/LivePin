#ifndef LIVEPIN_APP_TRAY_CONTROLLER_H_
#define LIVEPIN_APP_TRAY_CONTROLLER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "livepin/app/hotkey_manager.h"
#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

enum class TrayCommand : uint32_t {
    kRegionSelect = 2001,
    kLiveSticky = 2002,
    kLivePip = 2003,
    kInstantGif = 2004,
    kCloseAllPips = 2006,
    kStopGifRecording = 2007,
    kCloseAllStickies = 2008,
    kToggleHideAllPinned = 2012,
    kRestoreLatestCapture = 2013,
    kOpenRecentCaptures = 2014,
    kOpenSettings = 2009,
    kToggleLanguage = 2015,
    kReloadConfig = 2010,
    kOpenConfigFolder = 2011,
    kExportDiagnosticReport = 2016,
    kExitApp = 2099
};

class TrayController {
public:
    static constexpr UINT kTrayCallbackMessage = WM_APP + 1;

    using CommandCallback = std::function<void(TrayCommand)>;

    TrayController() = default;
    ~TrayController() noexcept;

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;

    Status Initialize(HWND owner_hwnd, HINSTANCE hinstance, std::wstring_view tooltip);
    void Shutdown() noexcept;

    void SetCommandCallback(CommandCallback callback);
    void UpdateHotkeyStatus(const std::vector<HotkeyRegistrationEntry>& entries) noexcept;
    void UpdatePipSessionCount(size_t active_pips) noexcept;
    void UpdateGifRecordingState(bool recording) noexcept;
    void UpdateStickySessionCount(size_t active_stickies) noexcept;
    void UpdatePinnedHiddenState(bool hidden) noexcept;
    void UpdateRecentCaptureCount(size_t recent_count) noexcept;
    void UpdateTooltip(std::wstring_view tooltip) noexcept;
    Status ShowBalloonNotification(std::wstring_view title, std::wstring_view info) noexcept;

    // Handles custom tray callback messages and Explorer "TaskbarCreated" recovery.
    bool HandleWindowMessage(UINT msg, WPARAM wparam, LPARAM lparam);

private:
    bool AddOrRestoreTrayIcon() noexcept;
    void ShowContextMenu() noexcept;
    static UniqueIcon CreateFallbackVectorTrayIcon(int size_px) noexcept;

    HWND owner_hwnd_ = nullptr;
    HINSTANCE hinstance_ = nullptr;
    UINT taskbar_created_msg_ = 0;
    bool icon_added_ = false;
    UniqueIcon owned_icon_;
    HICON active_icon_ = nullptr;
    std::wstring tooltip_;
    std::vector<HotkeyRegistrationEntry> hotkey_entries_;
    size_t active_pip_count_ = 0;
    bool gif_recording_ = false;
    size_t active_sticky_count_ = 0;
    bool pinned_hidden_ = false;
    size_t recent_capture_count_ = 0;
    CommandCallback callback_;
};

}  // namespace livepin

#endif  // LIVEPIN_APP_TRAY_CONTROLLER_H_
