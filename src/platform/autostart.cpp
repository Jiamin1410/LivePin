#include "livepin/platform/autostart.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "livepin/core/utf8.h"

namespace livepin {
namespace {

struct UniqueRegKey {
    HKEY key = nullptr;
    ~UniqueRegKey() noexcept {
        if (key != nullptr) ::RegCloseKey(key);
    }
    UniqueRegKey() = default;
    UniqueRegKey(const UniqueRegKey&) = delete;
    UniqueRegKey& operator=(const UniqueRegKey&) = delete;
};

}  // namespace

std::string QueryCurrentExecutablePathUtf8() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return WideToUtf8Lossy(std::wstring_view(buf, len));
}

Status SetWindowsAutostartEnabled(
    bool enabled,
    std::string_view exe_path_utf8,
    const wchar_t* subkey_override,
    const wchar_t* value_name_override) noexcept {
    const wchar_t* subkey = (subkey_override != nullptr && subkey_override[0] != L'\0')
                                ? subkey_override
                                : kDefaultWindowsRunSubkey;
    const wchar_t* val_name = (value_name_override != nullptr && value_name_override[0] != L'\0')
                                  ? value_name_override
                                  : kDefaultAutostartValueName;

    UniqueRegKey reg;
    const LONG open_rc = ::RegCreateKeyExW(
        HKEY_CURRENT_USER,
        subkey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_QUERY_VALUE,
        nullptr,
        &reg.key,
        nullptr);
    if (open_rc != ERROR_SUCCESS) {
        return Status::Error(
            ErrorCode::kSystemApiFailure,
            "Failed to open HKCU Run registry key",
            static_cast<uint32_t>(open_rc));
    }

    if (!enabled) {
        const LONG del_rc = ::RegDeleteValueW(reg.key, val_name);
        if (del_rc != ERROR_SUCCESS && del_rc != ERROR_FILE_NOT_FOUND) {
            return Status::Error(
                ErrorCode::kSystemApiFailure,
                "Failed to remove autostart registry value",
                static_cast<uint32_t>(del_rc));
        }
        return Status::Ok();
    }

    const std::string resolved = exe_path_utf8.empty() ? QueryCurrentExecutablePathUtf8() : std::string(exe_path_utf8);
    if (resolved.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Executable path is empty");
    }
    const std::wstring quoted = L"\"" + Utf8ToWideLossy(resolved) + L"\"";
    const DWORD byte_len = static_cast<DWORD>((quoted.size() + 1u) * sizeof(wchar_t));
    const LONG set_rc = ::RegSetValueExW(
        reg.key,
        val_name,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(quoted.c_str()),
        byte_len);
    if (set_rc != ERROR_SUCCESS) {
        return Status::Error(
            ErrorCode::kSystemApiFailure,
            "Failed to write autostart registry value",
            static_cast<uint32_t>(set_rc));
    }
    return Status::Ok();
}

bool IsWindowsAutostartEnabled(
    const wchar_t* subkey_override,
    const wchar_t* value_name_override) noexcept {
    const wchar_t* subkey = (subkey_override != nullptr && subkey_override[0] != L'\0')
                                ? subkey_override
                                : kDefaultWindowsRunSubkey;
    const wchar_t* val_name = (value_name_override != nullptr && value_name_override[0] != L'\0')
                                  ? value_name_override
                                  : kDefaultAutostartValueName;

    UniqueRegKey reg;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &reg.key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = 0;
    const LONG rc = ::RegQueryValueExW(reg.key, val_name, nullptr, &type, nullptr, &cb);
    return rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cb > sizeof(wchar_t);
}

}  // namespace livepin
