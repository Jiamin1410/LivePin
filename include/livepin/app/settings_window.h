#ifndef LIVEPIN_APP_SETTINGS_WINDOW_H_
#define LIVEPIN_APP_SETTINGS_WINDOW_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>

#include "livepin/core/json_config.h"
#include "livepin/core/status.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {

// Lightweight native Win32 PerMonitorV2 Settings Center.
// Created strictly on demand and destroyed on close (0 KB idle memory).
class SettingsWindow {
public:
    using ApplyCallback = std::function<bool(const AppConfig&)>;

    SettingsWindow() = default;
    ~SettingsWindow() noexcept;

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    Status Show(
        HINSTANCE hinstance,
        HWND owner_hwnd,
        const AppConfig& initial_config,
        ApplyCallback on_apply);

    void Close() noexcept;
    bool IsOpen() const noexcept { return hwnd_.IsValid() && ::IsWindow(hwnd_.Get()) != FALSE; }
    HWND Hwnd() const noexcept { return hwnd_.Get(); }

private:
    static Status EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept;
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept;

    int S(int dip) const noexcept;
    HWND CreateCtrl(
        DWORD ex_style,
        const wchar_t* cls,
        const wchar_t* text,
        DWORD style,
        int x,
        int y,
        int w,
        int h,
        int id) noexcept;
    void BuildControls() noexcept;
    void PopulateFromConfig(const AppConfig& cfg) noexcept;
    bool CollectAndValidate(AppConfig* out_cfg, std::wstring* err_msg) const;
    void PaintChrome(HDC hdc) noexcept;
    void DrawOwnerButton(const DRAWITEMSTRUCT* dis) noexcept;
    void ReleaseThemeResources() noexcept;

    HINSTANCE hinstance_ = nullptr;
    UniqueHwnd hwnd_;
    UniqueFont ui_font_;
    UniqueFont bold_font_;
    UniqueFont title_font_;
    UniqueBrush canvas_brush_;
    UniqueBrush card_brush_;
    uint32_t dpi_ = 96;
    AppConfig initial_config_ = AppConfig::WithDefaults();
    ApplyCallback on_apply_;
};

}  // namespace livepin

#endif  // LIVEPIN_APP_SETTINGS_WINDOW_H_
