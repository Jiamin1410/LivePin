#ifndef LIVEPIN_CORE_I18N_H_
#define LIVEPIN_CORE_I18N_H_

#include <cstdint>
#include <string_view>

namespace livepin {

enum class UiLanguage : uint8_t {
    kZhCn = 0,
    kEnUs = 1
};

// Parses "zh-CN", "zh", "en-US", "en" (case-insensitive). Unknown values fall back to kZhCn.
UiLanguage ParseUiLanguage(std::string_view code) noexcept;
const char* UiLanguageToCode(UiLanguage lang) noexcept;

// Lock-free atomic process-wide UI language state (instant live switching).
void SetUiLanguage(UiLanguage lang) noexcept;
UiLanguage GetUiLanguage() noexcept;

inline bool IsEnglishUi() noexcept {
    return GetUiLanguage() == UiLanguage::kEnUs;
}

inline const wchar_t* Tr(const wchar_t* zh, const wchar_t* en) noexcept {
    return IsEnglishUi() ? en : zh;
}

inline const char* TrUtf8(const char* zh, const char* en) noexcept {
    return IsEnglishUi() ? en : zh;
}

}  // namespace livepin

#endif  // LIVEPIN_CORE_I18N_H_
