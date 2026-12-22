#ifndef LIVEPIN_PLATFORM_AUTOSTART_H_
#define LIVEPIN_PLATFORM_AUTOSTART_H_

#include <string>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

inline constexpr wchar_t kDefaultWindowsRunSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kDefaultAutostartValueName[] = L"LivePin";

// Returns the absolute path of the current executable (UTF-8).
std::string QueryCurrentExecutablePathUtf8();

// Enables or disables HKCU Run autostart for LivePin.
// Custom `subkey_override` allows isolated CTest verification without touching the real Run key.
Status SetWindowsAutostartEnabled(
    bool enabled,
    std::string_view exe_path_utf8 = {},
    const wchar_t* subkey_override = nullptr,
    const wchar_t* value_name_override = nullptr) noexcept;

// Queries whether HKCU Run autostart entry currently exists.
bool IsWindowsAutostartEnabled(
    const wchar_t* subkey_override = nullptr,
    const wchar_t* value_name_override = nullptr) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_PLATFORM_AUTOSTART_H_
