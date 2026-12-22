#ifndef LIVEPIN_CORE_JSON_CONFIG_H_
#define LIVEPIN_CORE_JSON_CONFIG_H_

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "livepin/core/status.h"

namespace livepin {

enum class JsonType : uint8_t {
    kNull = 0,
    kBool = 1,
    kNumber = 2,
    kString = 3,
    kArray = 4,
    kObject = 5
};

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    JsonValue() noexcept = default;
    static JsonValue Null() noexcept;
    static JsonValue Bool(bool value) noexcept;
    static JsonValue Number(double value) noexcept;
    static JsonValue Int(int64_t value) noexcept;
    static JsonValue String(std::string value);
    static JsonValue MakeArray(Array values = {});
    static JsonValue MakeObject(Object values = {});

    JsonType type() const noexcept { return type_; }
    bool IsNull() const noexcept { return type_ == JsonType::kNull; }
    bool IsBool() const noexcept { return type_ == JsonType::kBool; }
    bool IsNumber() const noexcept { return type_ == JsonType::kNumber; }
    bool IsString() const noexcept { return type_ == JsonType::kString; }
    bool IsArray() const noexcept { return type_ == JsonType::kArray; }
    bool IsObject() const noexcept { return type_ == JsonType::kObject; }

    bool AsBool(bool default_val = false) const noexcept;
    double AsNumber(double default_val = 0.0) const noexcept;
    int64_t AsInt64(int64_t default_val = 0) const noexcept;
    const std::string& AsString() const noexcept;
    std::string AsStringOr(std::string_view default_val) const;
    const Array& AsArray() const noexcept;
    const Object& AsObject() const noexcept;
    Object* MutableObject() noexcept;

    const JsonValue* Find(std::string_view key) const noexcept;
    void Set(std::string key, JsonValue value);

private:
    JsonType type_ = JsonType::kNull;
    bool bool_val_ = false;
    double num_val_ = 0.0;
    std::string str_val_;
    Array arr_val_;
    Object obj_val_;
};

// Strict RFC 8259 JSON parser and deterministic indented UTF-8 serializer.
Result<JsonValue> ParseJson(std::string_view json_text);
std::string SerializeJson(const JsonValue& root, int indent_spaces = 2);

// Modifier flags matching Win32 RegisterHotKey bitmask without pulling <windows.h>.
enum HotkeyModifiers : uint32_t {
    kHotkeyModNone = 0x0000,
    kHotkeyModAlt = 0x0001,
    kHotkeyModCtrl = 0x0002,
    kHotkeyModShift = 0x0004,
    kHotkeyModWin = 0x0008
};

struct HotkeyBinding {
    uint32_t modifiers = kHotkeyModNone;
    uint32_t virtual_key = 0;

    bool IsValid() const noexcept {
        return virtual_key != 0;
    }

    bool operator==(const HotkeyBinding& other) const noexcept {
        return modifiers == other.modifiers && virtual_key == other.virtual_key;
    }
    bool operator!=(const HotkeyBinding& other) const noexcept {
        return !(*this == other);
    }
};

// Parses human-readable chords like "Ctrl+Shift+A", "Alt+1", "F1" into HotkeyBinding.
Result<HotkeyBinding> ParseHotkeyChord(std::string_view chord);
std::string FormatHotkeyChord(const HotkeyBinding& binding);

struct HotkeyConfig {
    HotkeyBinding region_select;    // Default: Ctrl+Shift+A
    HotkeyBinding live_sticky;      // Default: Alt+1
    HotkeyBinding live_pip;         // Default: Alt+2
    HotkeyBinding instant_gif;      // Default: Alt+3
    HotkeyBinding toggle_hide_all;  // Default: Alt+4
};

struct PipConfig {
    int32_t snap_threshold_px = 12;
    int32_t default_opacity_percent = 100;
};

struct GifConfig {
    int32_t target_fps = 15;
    bool draw_cursor = true;
    bool draw_click_ripple = true;
    int32_t max_cached_clips = 20;
    int32_t max_file_size_mb = 25;
};

struct TranslationConfig {
    std::string endpoint_url = "https://api.openai.com/v1/chat/completions";
    std::string model_name = "gpt-4o-mini";
    std::string api_key;
    std::string target_language = "zh-CN";
    int32_t timeout_ms = 15000;
};

struct AppConfig {
    int32_t schema_version = 1;
    bool start_with_windows = false;
    bool recent_captures_enabled = true;
    std::string ui_language = "zh-CN";
    std::string log_level = "info";
    HotkeyConfig hotkeys;
    PipConfig pip;
    GifConfig gif;
    TranslationConfig translation;

    static AppConfig WithDefaults();
};

Result<AppConfig> ParseAppConfigJson(std::string_view json_text);
std::string SerializeAppConfigJson(const AppConfig& config);

Result<AppConfig> LoadAppConfigFromFile(std::string_view utf8_path);
Status SaveAppConfigToFileAtomic(std::string_view utf8_path, const AppConfig& config);

}  // namespace livepin

#endif  // LIVEPIN_CORE_JSON_CONFIG_H_
