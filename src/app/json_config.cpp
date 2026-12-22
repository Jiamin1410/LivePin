#include "livepin/core/json_config.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

std::string TrimAsciiUpper(std::string_view sv) {
    size_t b = 0;
    size_t e = sv.size();
    while (b < e && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    std::string res;
    res.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        res.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(sv[i]))));
    }
    return res;
}

struct NamedVk {
    const char* name;
    uint32_t vk;
};

constexpr NamedVk kNamedKeys[] = {
    {"SPACE", VK_SPACE}, {"TAB", VK_TAB}, {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN},
    {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE}, {"PRINTSCREEN", VK_SNAPSHOT},
    {"PRTSC", VK_SNAPSHOT}, {"PAUSE", VK_PAUSE}, {"INSERT", VK_INSERT},
    {"DELETE", VK_DELETE}, {"DEL", VK_DELETE}, {"HOME", VK_HOME}, {"END", VK_END},
    {"PAGEUP", VK_PRIOR}, {"PAGEDOWN", VK_NEXT}, {"LEFT", VK_LEFT}, {"UP", VK_UP},
    {"RIGHT", VK_RIGHT}, {"DOWN", VK_DOWN}, {"TILDE", VK_OEM_3}, {"`", VK_OEM_3},
    {"MINUS", VK_OEM_MINUS}, {"-", VK_OEM_MINUS}, {"PLUS", VK_OEM_PLUS}, {"=", VK_OEM_PLUS}
};

}  // namespace

Result<HotkeyBinding> ParseHotkeyChord(std::string_view chord) {
    HotkeyBinding binding{};
    size_t start = 0;
    bool has_token = false;
    while (start <= chord.size()) {
        const size_t plus = chord.find('+', start);
        const std::string_view raw = (plus == std::string_view::npos)
            ? chord.substr(start)
            : chord.substr(start, plus - start);
        const std::string token = TrimAsciiUpper(raw);
        if (token.empty()) {
            return Result<HotkeyBinding>::Err(ErrorCode::kParseError, "Empty token in hotkey chord");
        }
        has_token = true;
        if (token == "CTRL" || token == "CONTROL") {
            binding.modifiers |= kHotkeyModCtrl;
        } else if (token == "ALT") {
            binding.modifiers |= kHotkeyModAlt;
        } else if (token == "SHIFT") {
            binding.modifiers |= kHotkeyModShift;
        } else if (token == "WIN" || token == "SUPER") {
            binding.modifiers |= kHotkeyModWin;
        } else {
            if (binding.virtual_key != 0) {
                return Result<HotkeyBinding>::Err(ErrorCode::kParseError, "Multiple primary keys in hotkey chord");
            }
            if (token.size() == 1 && ((token[0] >= 'A' && token[0] <= 'Z') || (token[0] >= '0' && token[0] <= '9'))) {
                binding.virtual_key = static_cast<uint32_t>(token[0]);
            } else if (token.size() >= 2 && token[0] == 'F') {
                char* end_p = nullptr;
                const long fn = std::strtol(token.c_str() + 1, &end_p, 10);
                if (end_p == token.c_str() + token.size() && fn >= 1 && fn <= 24) {
                    binding.virtual_key = static_cast<uint32_t>(VK_F1 + (fn - 1));
                }
            }
            if (binding.virtual_key == 0) {
                for (const auto& item : kNamedKeys) {
                    if (token == item.name) {
                        binding.virtual_key = item.vk;
                        break;
                    }
                }
            }
            if (binding.virtual_key == 0) {
                return Result<HotkeyBinding>::Err(ErrorCode::kParseError, "Unrecognized hotkey token: " + token);
            }
        }
        if (plus == std::string_view::npos) break;
        start = plus + 1;
    }
    if (!has_token || !binding.IsValid()) {
        return Result<HotkeyBinding>::Err(ErrorCode::kParseError, "Hotkey chord missing primary key");
    }
    return Result<HotkeyBinding>::Ok(binding);
}

std::string FormatHotkeyChord(const HotkeyBinding& binding) {
    if (!binding.IsValid()) return {};
    std::string out;
    auto append_part = [&out](std::string_view part) {
        if (!out.empty()) out.push_back('+');
        out.append(part.data(), part.size());
    };
    if (binding.modifiers & kHotkeyModCtrl) append_part("Ctrl");
    if (binding.modifiers & kHotkeyModAlt) append_part("Alt");
    if (binding.modifiers & kHotkeyModShift) append_part("Shift");
    if (binding.modifiers & kHotkeyModWin) append_part("Win");

    const uint32_t vk = binding.virtual_key;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        const char ch = static_cast<char>(vk);
        append_part(std::string_view(&ch, 1));
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        append_part("F" + std::to_string(vk - VK_F1 + 1));
    } else {
        bool matched = false;
        for (const auto& item : kNamedKeys) {
            if (item.vk == vk) {
                append_part(item.name);
                matched = true;
                break;
            }
        }
        if (!matched) {
            append_part("VK_" + std::to_string(vk));
        }
    }
    return out;
}

AppConfig AppConfig::WithDefaults() {
    AppConfig cfg;
    cfg.hotkeys.region_select = HotkeyBinding{kHotkeyModCtrl | kHotkeyModShift, 'A'};
    cfg.hotkeys.live_sticky = HotkeyBinding{kHotkeyModAlt, '1'};
    cfg.hotkeys.live_pip = HotkeyBinding{kHotkeyModAlt, '2'};
    cfg.hotkeys.instant_gif = HotkeyBinding{kHotkeyModAlt, '3'};
    cfg.hotkeys.toggle_hide_all = HotkeyBinding{kHotkeyModAlt, '4'};
    return cfg;
}

Result<AppConfig> ParseAppConfigJson(std::string_view json_text) {
    auto parsed = ParseJson(json_text);
    if (!parsed.ok()) {
        return Result<AppConfig>::FromStatus(parsed.status());
    }
    const JsonValue& root = parsed.value();
    if (!root.IsObject()) {
        return Result<AppConfig>::Err(ErrorCode::kParseError, "Root config JSON must be an object");
    }

    AppConfig cfg = AppConfig::WithDefaults();
    if (const auto* v = root.Find("schema_version")) cfg.schema_version = static_cast<int32_t>(v->AsInt64(cfg.schema_version));
    if (const auto* v = root.Find("start_with_windows")) cfg.start_with_windows = v->AsBool(cfg.start_with_windows);
    if (const auto* v = root.Find("recent_captures_enabled")) cfg.recent_captures_enabled = v->AsBool(cfg.recent_captures_enabled);
    if (const auto* v = root.Find("ui_language")) cfg.ui_language = UiLanguageToCode(ParseUiLanguage(v->AsStringOr(cfg.ui_language)));
    if (const auto* v = root.Find("log_level")) cfg.log_level = v->AsStringOr(cfg.log_level);

    if (const auto* hk = root.Find("hotkeys"); hk != nullptr && hk->IsObject()) {
        auto parse_hk_field = [&](std::string_view name, HotkeyBinding& target) -> Status {
            if (const auto* field = hk->Find(name); field != nullptr && field->IsString()) {
                auto r = ParseHotkeyChord(field->AsString());
                if (!r.ok()) return r.status();
                target = r.value();
            }
            return Status::Ok();
        };
        if (Status s = parse_hk_field("region_select", cfg.hotkeys.region_select); !s.ok()) return Result<AppConfig>::FromStatus(s);
        if (Status s = parse_hk_field("live_sticky", cfg.hotkeys.live_sticky); !s.ok()) return Result<AppConfig>::FromStatus(s);
        if (Status s = parse_hk_field("live_pip", cfg.hotkeys.live_pip); !s.ok()) return Result<AppConfig>::FromStatus(s);
        if (Status s = parse_hk_field("instant_gif", cfg.hotkeys.instant_gif); !s.ok()) return Result<AppConfig>::FromStatus(s);
        if (Status s = parse_hk_field("toggle_hide_all", cfg.hotkeys.toggle_hide_all); !s.ok()) return Result<AppConfig>::FromStatus(s);
    }

    if (const auto* pip = root.Find("pip"); pip != nullptr && pip->IsObject()) {
        if (const auto* v = pip->Find("snap_threshold_px")) {
            cfg.pip.snap_threshold_px = std::clamp(static_cast<int32_t>(v->AsInt64(12)), 0, 64);
        }
        if (const auto* v = pip->Find("default_opacity_percent")) {
            cfg.pip.default_opacity_percent = std::clamp(static_cast<int32_t>(v->AsInt64(100)), 15, 100);
        }
    }

    if (const auto* gif = root.Find("gif"); gif != nullptr && gif->IsObject()) {
        if (const auto* v = gif->Find("target_fps")) {
            cfg.gif.target_fps = std::clamp(static_cast<int32_t>(v->AsInt64(15)), 5, 60);
        }
        if (const auto* v = gif->Find("draw_cursor")) cfg.gif.draw_cursor = v->AsBool(true);
        if (const auto* v = gif->Find("draw_click_ripple")) cfg.gif.draw_click_ripple = v->AsBool(true);
        if (const auto* v = gif->Find("max_cached_clips")) {
            cfg.gif.max_cached_clips = std::clamp(static_cast<int32_t>(v->AsInt64(20)), 1, 200);
        }
        if (const auto* v = gif->Find("max_file_size_mb")) {
            cfg.gif.max_file_size_mb = std::clamp(static_cast<int32_t>(v->AsInt64(25)), 1, 200);
        }
    }

    if (const auto* tr = root.Find("translation"); tr != nullptr && tr->IsObject()) {
        if (const auto* v = tr->Find("endpoint_url")) cfg.translation.endpoint_url = v->AsStringOr(cfg.translation.endpoint_url);
        if (const auto* v = tr->Find("model_name")) cfg.translation.model_name = v->AsStringOr(cfg.translation.model_name);
        if (const auto* v = tr->Find("api_key")) cfg.translation.api_key = v->AsStringOr(cfg.translation.api_key);
        if (const auto* v = tr->Find("target_language")) cfg.translation.target_language = v->AsStringOr(cfg.translation.target_language);
        if (const auto* v = tr->Find("timeout_ms")) {
            cfg.translation.timeout_ms = std::clamp(static_cast<int32_t>(v->AsInt64(15000)), 1000, 120000);
        }
    }

    return Result<AppConfig>::Ok(std::move(cfg));
}

std::string SerializeAppConfigJson(const AppConfig& config) {
    JsonValue root = JsonValue::MakeObject();
    root.Set("schema_version", JsonValue::Int(config.schema_version));
    root.Set("start_with_windows", JsonValue::Bool(config.start_with_windows));
    root.Set("recent_captures_enabled", JsonValue::Bool(config.recent_captures_enabled));
    root.Set("ui_language", JsonValue::String(UiLanguageToCode(ParseUiLanguage(config.ui_language))));
    root.Set("log_level", JsonValue::String(config.log_level));

    JsonValue hk = JsonValue::MakeObject();
    hk.Set("region_select", JsonValue::String(FormatHotkeyChord(config.hotkeys.region_select)));
    hk.Set("live_sticky", JsonValue::String(FormatHotkeyChord(config.hotkeys.live_sticky)));
    hk.Set("live_pip", JsonValue::String(FormatHotkeyChord(config.hotkeys.live_pip)));
    hk.Set("instant_gif", JsonValue::String(FormatHotkeyChord(config.hotkeys.instant_gif)));
    hk.Set("toggle_hide_all", JsonValue::String(FormatHotkeyChord(config.hotkeys.toggle_hide_all)));
    root.Set("hotkeys", std::move(hk));

    JsonValue pip = JsonValue::MakeObject();
    pip.Set("snap_threshold_px", JsonValue::Int(config.pip.snap_threshold_px));
    pip.Set("default_opacity_percent", JsonValue::Int(config.pip.default_opacity_percent));
    root.Set("pip", std::move(pip));

    JsonValue gif = JsonValue::MakeObject();
    gif.Set("target_fps", JsonValue::Int(config.gif.target_fps));
    gif.Set("draw_cursor", JsonValue::Bool(config.gif.draw_cursor));
    gif.Set("draw_click_ripple", JsonValue::Bool(config.gif.draw_click_ripple));
    gif.Set("max_cached_clips", JsonValue::Int(config.gif.max_cached_clips));
    gif.Set("max_file_size_mb", JsonValue::Int(config.gif.max_file_size_mb));
    root.Set("gif", std::move(gif));

    JsonValue tr = JsonValue::MakeObject();
    tr.Set("endpoint_url", JsonValue::String(config.translation.endpoint_url));
    tr.Set("model_name", JsonValue::String(config.translation.model_name));
    tr.Set("api_key", JsonValue::String(config.translation.api_key));
    tr.Set("target_language", JsonValue::String(config.translation.target_language));
    tr.Set("timeout_ms", JsonValue::Int(config.translation.timeout_ms));
    root.Set("translation", std::move(tr));

    return SerializeJson(root, 2);
}

Result<AppConfig> LoadAppConfigFromFile(std::string_view utf8_path) {
    auto wide_path = Utf8ToWideStrict(utf8_path);
    if (!wide_path.ok()) {
        return Result<AppConfig>::FromStatus(wide_path.status());
    }
    UniqueKernelHandle file(::CreateFileW(
        wide_path.value().c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr));
    if (!file.IsValid()) {
        const DWORD err = ::GetLastError();
        const ErrorCode code = (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            ? ErrorCode::kNotFound
            : ErrorCode::kIoError;
        return Result<AppConfig>::Err(code, "Failed to open config file", err);
    }

    LARGE_INTEGER file_size{};
    if (!::GetFileSizeEx(file.Get(), &file_size) || file_size.QuadPart < 0 || file_size.QuadPart > 4 * 1024 * 1024) {
        return Result<AppConfig>::Err(ErrorCode::kIoError, "Invalid config file size", ::GetLastError());
    }

    std::string content(static_cast<size_t>(file_size.QuadPart), '\0');
    DWORD bytes_read = 0;
    if (!content.empty() &&
        !::ReadFile(file.Get(), &content[0], static_cast<DWORD>(content.size()), &bytes_read, nullptr)) {
        return Result<AppConfig>::Err(ErrorCode::kIoError, "Failed to read config file", ::GetLastError());
    }
    content.resize(bytes_read);
    return ParseAppConfigJson(content);
}

Status SaveAppConfigToFileAtomic(std::string_view utf8_path, const AppConfig& config) {
    auto wide_path = Utf8ToWideStrict(utf8_path);
    if (!wide_path.ok()) {
        return wide_path.status();
    }
    const std::wstring tmp_path = wide_path.value() + L".tmp";
    const std::string payload = SerializeAppConfigJson(config);

    {
        UniqueKernelHandle tmp_file(::CreateFileW(
            tmp_path.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr));
        if (!tmp_file.IsValid()) {
            return Status::Error(ErrorCode::kIoError, "Failed to create temporary config file", ::GetLastError());
        }
        DWORD written = 0;
        if (!payload.empty() &&
            (!::WriteFile(tmp_file.Get(), payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) ||
             written != static_cast<DWORD>(payload.size()))) {
            const DWORD err = ::GetLastError();
            tmp_file.Reset();
            ::DeleteFileW(tmp_path.c_str());
            return Status::Error(ErrorCode::kIoError, "Failed to write temporary config file", err);
        }
        ::FlushFileBuffers(tmp_file.Get());
    }

    if (!::MoveFileExW(tmp_path.c_str(), wide_path.value().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = ::GetLastError();
        ::DeleteFileW(tmp_path.c_str());
        return Status::Error(ErrorCode::kIoError, "Failed to atomically replace config file", err);
    }
    return Status::Ok();
}

}  // namespace livepin
