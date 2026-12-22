#include "livepin/core/i18n.h"

#include <atomic>
#include <cctype>

namespace livepin {
namespace {

std::atomic<uint8_t> g_ui_language{static_cast<uint8_t>(UiLanguage::kZhCn)};

bool StartsWithAsciiInsensitive(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
        const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(prefix[i])));
        if (a != b) {
            return false;
        }
    }
    return true;
}

}  // namespace

UiLanguage ParseUiLanguage(std::string_view code) noexcept {
    while (!code.empty() && std::isspace(static_cast<unsigned char>(code.front()))) {
        code.remove_prefix(1);
    }
    while (!code.empty() && std::isspace(static_cast<unsigned char>(code.back()))) {
        code.remove_suffix(1);
    }
    if (StartsWithAsciiInsensitive(code, "en")) {
        return UiLanguage::kEnUs;
    }
    return UiLanguage::kZhCn;
}

const char* UiLanguageToCode(UiLanguage lang) noexcept {
    return (lang == UiLanguage::kEnUs) ? "en-US" : "zh-CN";
}

void SetUiLanguage(UiLanguage lang) noexcept {
    g_ui_language.store(static_cast<uint8_t>(lang), std::memory_order_release);
}

UiLanguage GetUiLanguage() noexcept {
    const uint8_t raw = g_ui_language.load(std::memory_order_acquire);
    return (raw == static_cast<uint8_t>(UiLanguage::kEnUs)) ? UiLanguage::kEnUs : UiLanguage::kZhCn;
}

}  // namespace livepin
