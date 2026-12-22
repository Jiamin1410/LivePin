#include "livepin/app/hotkey_manager.h"

#include "livepin/platform/logger.h"

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

namespace livepin {
namespace {

UINT TranslateModifiersToWin32(uint32_t mods) noexcept {
    UINT win_mods = MOD_NOREPEAT;
    if (mods & kHotkeyModAlt) win_mods |= MOD_ALT;
    if (mods & kHotkeyModCtrl) win_mods |= MOD_CONTROL;
    if (mods & kHotkeyModShift) win_mods |= MOD_SHIFT;
    if (mods & kHotkeyModWin) win_mods |= MOD_WIN;
    return win_mods;
}

}  // namespace

const char* HotkeyActionToDisplayName(HotkeyAction action) noexcept {
    switch (action) {
        case HotkeyAction::kRegionSelect:
            return "RegionSelect";
        case HotkeyAction::kLiveSticky:
            return "LiveSticky";
        case HotkeyAction::kLivePip:
            return "LivePiP";
        case HotkeyAction::kInstantGif:
            return "InstantGIF";
        case HotkeyAction::kToggleHideAll:
            return "ToggleHideAll";
    }
    return "UnknownAction";
}

HotkeyManager::~HotkeyManager() noexcept {
    UnregisterAll();
}

void HotkeyManager::AttachWindow(HWND target_hwnd) noexcept {
    if (target_hwnd_ != target_hwnd) {
        UnregisterAll();
        target_hwnd_ = target_hwnd;
    }
}

void HotkeyManager::SetCallback(ActionCallback callback) {
    callback_ = std::move(callback);
}

bool HotkeyManager::RegisterSingle(HotkeyAction action, const HotkeyBinding& binding) noexcept {
    HotkeyRegistrationEntry entry{};
    entry.action = action;
    entry.binding = binding;

    if (!binding.IsValid()) {
        entry.registered = false;
        entries_.push_back(entry);
        return true;
    }

    if (target_hwnd_ == nullptr) {
        entry.registered = false;
        entry.last_win32_error = ERROR_INVALID_WINDOW_HANDLE;
        entries_.push_back(entry);
        return false;
    }

    const UINT fs_modifiers = TranslateModifiersToWin32(binding.modifiers);
    const std::string chord_str = FormatHotkeyChord(binding);

    if (!::RegisterHotKey(
            target_hwnd_,
            static_cast<int>(action),
            fs_modifiers,
            static_cast<UINT>(binding.virtual_key))) {
        const DWORD err = ::GetLastError();
        entry.registered = false;
        entry.last_win32_error = err;
        entries_.push_back(entry);
        LIVEPIN_LOG_WARN(
            "Hotkey",
            "Failed to register global hotkey [%s] for %s (win32=%lu / 0x%08lX)",
            chord_str.c_str(),
            HotkeyActionToDisplayName(action),
            static_cast<unsigned long>(err),
            static_cast<unsigned long>(err));
        return false;
    }

    entry.registered = true;
    entry.last_win32_error = 0;
    entries_.push_back(entry);
    LIVEPIN_LOG_INFO(
        "Hotkey",
        "Registered global hotkey [%s] -> %s",
        chord_str.c_str(),
        HotkeyActionToDisplayName(action));
    return true;
}

bool HotkeyManager::ApplyConfig(const HotkeyConfig& config) noexcept {
    UnregisterAll();
    entries_.reserve(5);

    bool all_ok = true;
    if (!RegisterSingle(HotkeyAction::kRegionSelect, config.region_select)) all_ok = false;
    if (!RegisterSingle(HotkeyAction::kLiveSticky, config.live_sticky)) all_ok = false;
    if (!RegisterSingle(HotkeyAction::kLivePip, config.live_pip)) all_ok = false;
    if (!RegisterSingle(HotkeyAction::kInstantGif, config.instant_gif)) all_ok = false;
    if (!RegisterSingle(HotkeyAction::kToggleHideAll, config.toggle_hide_all)) all_ok = false;
    return all_ok;
}

void HotkeyManager::UnregisterAll() noexcept {
    if (target_hwnd_ != nullptr && ::IsWindow(target_hwnd_)) {
        for (const auto& entry : entries_) {
            if (entry.registered) {
                if (!::UnregisterHotKey(target_hwnd_, static_cast<int>(entry.action))) {
                    LIVEPIN_LOG_WIN32("Hotkey", "UnregisterHotKey", ::GetLastError());
                }
            }
        }
    }
    entries_.clear();
}

bool HotkeyManager::HandleHotkeyMessage(WPARAM wparam) const {
    const int id = static_cast<int>(wparam);
    for (const auto& entry : entries_) {
        if (entry.registered && static_cast<int>(entry.action) == id) {
            if (callback_) {
                callback_(entry.action);
            }
            return true;
        }
    }
    return false;
}

}  // namespace livepin
