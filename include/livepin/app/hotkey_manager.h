#ifndef LIVEPIN_APP_HOTKEY_MANAGER_H_
#define LIVEPIN_APP_HOTKEY_MANAGER_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "livepin/core/json_config.h"

namespace livepin {

enum class HotkeyAction : int32_t {
    kRegionSelect = 1001,
    kLiveSticky = 1002,
    kLivePip = 1003,
    kInstantGif = 1004,
    kToggleHideAll = 1005
};

struct HotkeyRegistrationEntry {
    HotkeyAction action = HotkeyAction::kRegionSelect;
    HotkeyBinding binding;
    bool registered = false;
    uint32_t last_win32_error = 0;
};

class HotkeyManager {
public:
    using ActionCallback = std::function<void(HotkeyAction)>;

    HotkeyManager() = default;
    ~HotkeyManager() noexcept;

    HotkeyManager(const HotkeyManager&) = delete;
    HotkeyManager& operator=(const HotkeyManager&) = delete;

    void AttachWindow(HWND target_hwnd) noexcept;
    void SetCallback(ActionCallback callback);

    // Registers all configured global hotkeys (with MOD_NOREPEAT), replacing any prior bindings.
    // Returns true if every valid hotkey succeeded; partial conflicts are recorded in Entries().
    bool ApplyConfig(const HotkeyConfig& config) noexcept;

    void UnregisterAll() noexcept;

    // Dispatches WM_HOTKEY message wParam; returns true if handled.
    bool HandleHotkeyMessage(WPARAM wparam) const;

    const std::vector<HotkeyRegistrationEntry>& Entries() const noexcept {
        return entries_;
    }

private:
    bool RegisterSingle(HotkeyAction action, const HotkeyBinding& binding) noexcept;

    HWND target_hwnd_ = nullptr;
    ActionCallback callback_;
    std::vector<HotkeyRegistrationEntry> entries_;
};

const char* HotkeyActionToDisplayName(HotkeyAction action) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_APP_HOTKEY_MANAGER_H_
