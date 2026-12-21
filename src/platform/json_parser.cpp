#include "livepin/core/json_config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "livepin/core/utf8.h"

namespace livepin {

JsonValue JsonValue::Null() noexcept { return JsonValue{}; }

JsonValue JsonValue::Bool(bool value) noexcept {
    JsonValue v;
    v.type_ = JsonType::kBool;
    v.bool_val_ = value;
    return v;
}

JsonValue JsonValue::Number(double value) noexcept {
    JsonValue v;
    v.type_ = JsonType::kNumber;
    v.num_val_ = value;
    return v;
}

JsonValue JsonValue::Int(int64_t value) noexcept {
    return Number(static_cast<double>(value));
}

JsonValue JsonValue::String(std::string value) {
    JsonValue v;
    v.type_ = JsonType::kString;
    v.str_val_ = std::move(value);
    return v;
}

JsonValue JsonValue::MakeArray(Array values) {
    JsonValue v;
    v.type_ = JsonType::kArray;
    v.arr_val_ = std::move(values);
    return v;
}

JsonValue JsonValue::MakeObject(Object values) {
    JsonValue v;
    v.type_ = JsonType::kObject;
    v.obj_val_ = std::move(values);
    return v;
}

bool JsonValue::AsBool(bool default_val) const noexcept {
    return IsBool() ? bool_val_ : default_val;
}

double JsonValue::AsNumber(double default_val) const noexcept {
    return IsNumber() ? num_val_ : default_val;
}

int64_t JsonValue::AsInt64(int64_t default_val) const noexcept {
    return IsNumber() ? static_cast<int64_t>(std::llround(num_val_)) : default_val;
}

const std::string& JsonValue::AsString() const noexcept {
    static const std::string kEmpty;
    return IsString() ? str_val_ : kEmpty;
}

std::string JsonValue::AsStringOr(std::string_view default_val) const {
    return IsString() ? str_val_ : std::string(default_val);
}

const JsonValue::Array& JsonValue::AsArray() const noexcept {
    static const Array kEmpty;
    return IsArray() ? arr_val_ : kEmpty;
}

const JsonValue::Object& JsonValue::AsObject() const noexcept {
    static const Object kEmpty;
    return IsObject() ? obj_val_ : kEmpty;
}

JsonValue::Object* JsonValue::MutableObject() noexcept {
    return IsObject() ? &obj_val_ : nullptr;
}

const JsonValue* JsonValue::Find(std::string_view key) const noexcept {
    if (!IsObject()) {
        return nullptr;
    }
    const auto it = obj_val_.find(std::string(key));
    return (it != obj_val_.end()) ? &it->second : nullptr;
}

void JsonValue::Set(std::string key, JsonValue value) {
    if (type_ != JsonType::kObject) {
        type_ = JsonType::kObject;
        obj_val_.clear();
    }
    obj_val_[std::move(key)] = std::move(value);
}

namespace {

constexpr int kMaxJsonDepth = 64;

class JsonParser {
public:
    explicit JsonParser(std::string_view src) noexcept : src_(src) {
        if (src_.size() >= 3 &&
            static_cast<uint8_t>(src_[0]) == 0xEFu &&
            static_cast<uint8_t>(src_[1]) == 0xBBu &&
            static_cast<uint8_t>(src_[2]) == 0xBFu) {
            pos_ = 3;
            col_ = 4;
        }
    }

    Result<JsonValue> ParseRoot() {
        SkipWhitespace();
        if (AtEnd()) {
            return Fail("Empty JSON document");
        }
        auto res = ParseValue(0);
        if (!res.ok()) {
            return res;
        }
        SkipWhitespace();
        if (!AtEnd()) {
            return Fail("Unexpected trailing characters after JSON value");
        }
        return res;
    }

private:
    bool AtEnd() const noexcept { return pos_ >= src_.size(); }
    char Peek() const noexcept { return AtEnd() ? '\0' : src_[pos_]; }

    char Advance() noexcept {
        const char ch = src_[pos_++];
        if (ch == '\n') {
            line_ += 1;
            col_ = 1;
        } else {
            col_ += 1;
        }
        return ch;
    }

    void SkipWhitespace() noexcept {
        while (!AtEnd()) {
            const char c = Peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                Advance();
            } else {
                break;
            }
        }
    }

    Result<JsonValue> Fail(const std::string& reason) const {
        return Result<JsonValue>::Err(
            ErrorCode::kParseError,
            "JSON parse error at line " + std::to_string(line_) +
                ", col " + std::to_string(col_) + ": " + reason);
    }

    Result<JsonValue> ParseValue(int depth) {
        if (depth > kMaxJsonDepth) {
            return Fail("Exceeded maximum JSON nesting depth");
        }
        SkipWhitespace();
        if (AtEnd()) {
            return Fail("Unexpected end of input");
        }
        const char c = Peek();
        if (c == '{') return ParseObject(depth + 1);
        if (c == '[') return ParseArray(depth + 1);
        if (c == '"') {
            auto s = ParseStringRaw();
            if (!s.ok()) return Result<JsonValue>::FromStatus(s.status());
            return Result<JsonValue>::Ok(JsonValue::String(s.TakeValue()));
        }
        if (c == 't') return ParseLiteral("true", JsonValue::Bool(true));
        if (c == 'f') return ParseLiteral("false", JsonValue::Bool(false));
        if (c == 'n') return ParseLiteral("null", JsonValue::Null());
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
        return Fail(std::string("Unexpected character '") + c + "'");
    }

    Result<JsonValue> ParseLiteral(std::string_view lit, JsonValue val) {
        for (char expected : lit) {
            if (AtEnd() || Advance() != expected) {
                return Fail("Invalid literal");
            }
        }
        return Result<JsonValue>::Ok(std::move(val));
    }

    bool ParseHex4(uint32_t& out) noexcept {
        out = 0;
        for (int i = 0; i < 4; ++i) {
            if (AtEnd()) return false;
            const char c = Advance();
            uint32_t digit = 0;
            if (c >= '0' && c <= '9') digit = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') digit = static_cast<uint32_t>(10 + (c - 'A'));
            else return false;
            out = (out << 4) | digit;
        }
        return true;
    }

    static void AppendUtf8Cp(uint32_t cp, std::string& out) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    Result<std::string> ParseStringRaw() {
        Advance();  // '"'
        std::string out;
        while (!AtEnd()) {
            const char c = Advance();
            if (c == '"') {
                if (!IsValidUtf8(out)) {
                    return Result<std::string>::Err(ErrorCode::kEncodingError, "Invalid UTF-8 inside JSON string");
                }
                return Result<std::string>::Ok(std::move(out));
            }
            if (static_cast<uint8_t>(c) < 0x20u) {
                return Result<std::string>::Err(ErrorCode::kParseError, "Unescaped control char in JSON string");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (AtEnd()) {
                return Result<std::string>::Err(ErrorCode::kParseError, "Unterminated escape in JSON string");
            }
            const char esc = Advance();
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t u0 = 0;
                    if (!ParseHex4(u0)) {
                        return Result<std::string>::Err(ErrorCode::kParseError, "Invalid \\uXXXX escape");
                    }
                    if (u0 >= 0xD800u && u0 <= 0xDBFFu) {
                        if (pos_ + 2 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
                            return Result<std::string>::Err(ErrorCode::kParseError, "Missing low surrogate in \\u escape");
                        }
                        Advance();
                        Advance();
                        uint32_t u1 = 0;
                        if (!ParseHex4(u1) || u1 < 0xDC00u || u1 > 0xDFFFu) {
                            return Result<std::string>::Err(ErrorCode::kParseError, "Invalid low surrogate in \\u escape");
                        }
                        const uint32_t cp = 0x10000u + (((u0 - 0xD800u) << 10) | (u1 - 0xDC00u));
                        AppendUtf8Cp(cp, out);
                    } else if (u0 >= 0xDC00u && u0 <= 0xDFFFu) {
                        return Result<std::string>::Err(ErrorCode::kParseError, "Unpaired low surrogate in \\u escape");
                    } else {
                        AppendUtf8Cp(u0, out);
                    }
                    break;
                }
                default:
                    return Result<std::string>::Err(ErrorCode::kParseError, "Invalid escape sequence in JSON string");
            }
        }
        return Result<std::string>::Err(ErrorCode::kParseError, "Unterminated JSON string");
    }

    Result<JsonValue> ParseNumber() {
        const size_t start = pos_;
        if (Peek() == '-') Advance();
        if (AtEnd()) return Fail("Incomplete number");
        if (Peek() == '0') {
            Advance();
            if (!AtEnd() && std::isdigit(static_cast<unsigned char>(Peek()))) {
                return Fail("Leading zeros not allowed in JSON numbers");
            }
        } else if (std::isdigit(static_cast<unsigned char>(Peek()))) {
            while (!AtEnd() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
        } else {
            return Fail("Invalid number");
        }
        if (!AtEnd() && Peek() == '.') {
            Advance();
            if (AtEnd() || !std::isdigit(static_cast<unsigned char>(Peek()))) {
                return Fail("Invalid fractional number");
            }
            while (!AtEnd() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
        }
        if (!AtEnd() && (Peek() == 'e' || Peek() == 'E')) {
            Advance();
            if (!AtEnd() && (Peek() == '+' || Peek() == '-')) Advance();
            if (AtEnd() || !std::isdigit(static_cast<unsigned char>(Peek()))) {
                return Fail("Invalid exponent in number");
            }
            while (!AtEnd() && std::isdigit(static_cast<unsigned char>(Peek()))) Advance();
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* end_ptr = nullptr;
        const double val = std::strtod(token.c_str(), &end_ptr);
        if (end_ptr != token.c_str() + token.size() || !std::isfinite(val)) {
            return Fail("Numeric overflow in JSON number");
        }
        return Result<JsonValue>::Ok(JsonValue::Number(val));
    }

    Result<JsonValue> ParseArray(int depth) {
        Advance();
        JsonValue::Array arr;
        SkipWhitespace();
        if (!AtEnd() && Peek() == ']') {
            Advance();
            return Result<JsonValue>::Ok(JsonValue::MakeArray(std::move(arr)));
        }
        while (true) {
            auto elem = ParseValue(depth);
            if (!elem.ok()) return elem;
            arr.push_back(elem.TakeValue());
            SkipWhitespace();
            if (AtEnd()) return Fail("Unterminated array");
            const char c = Advance();
            if (c == ']') break;
            if (c != ',') return Fail("Expected ',' or ']' in array");
        }
        return Result<JsonValue>::Ok(JsonValue::MakeArray(std::move(arr)));
    }

    Result<JsonValue> ParseObject(int depth) {
        Advance();
        JsonValue::Object obj;
        SkipWhitespace();
        if (!AtEnd() && Peek() == '}') {
            Advance();
            return Result<JsonValue>::Ok(JsonValue::MakeObject(std::move(obj)));
        }
        while (true) {
            SkipWhitespace();
            if (AtEnd() || Peek() != '"') return Fail("Expected quoted key in object");
            auto key = ParseStringRaw();
            if (!key.ok()) return Result<JsonValue>::FromStatus(key.status());
            SkipWhitespace();
            if (AtEnd() || Advance() != ':') return Fail("Expected ':' after object key");
            auto val = ParseValue(depth);
            if (!val.ok()) return val;
            obj[key.TakeValue()] = val.TakeValue();
            SkipWhitespace();
            if (AtEnd()) return Fail("Unterminated object");
            const char c = Advance();
            if (c == '}') break;
            if (c != ',') return Fail("Expected ',' or '}' in object");
        }
        return Result<JsonValue>::Ok(JsonValue::MakeObject(std::move(obj)));
    }

    std::string_view src_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;
};

void EscapeJsonString(std::string_view s, std::string& out) {
    out.push_back('"');
    for (char ch : s) {
        const uint8_t b = static_cast<uint8_t>(ch);
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (b < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04X", static_cast<unsigned>(b));
                    out += buf;
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
}

void SerializeValueImpl(const JsonValue& v, int indent_step, int current_indent, std::string& out) {
    switch (v.type()) {
        case JsonType::kNull:
            out += "null";
            break;
        case JsonType::kBool:
            out += v.AsBool() ? "true" : "false";
            break;
        case JsonType::kNumber: {
            const double d = v.AsNumber();
            const double rounded = std::round(d);
            if (std::isfinite(d) && std::fabs(d - rounded) < 1e-9 &&
                rounded >= -9007199254740992.0 && rounded <= 9007199254740992.0) {
                out += std::to_string(static_cast<int64_t>(rounded));
            } else {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.15g", d);
                out += buf;
            }
            break;
        }
        case JsonType::kString:
            EscapeJsonString(v.AsString(), out);
            break;
        case JsonType::kArray: {
            const auto& arr = v.AsArray();
            if (arr.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (size_t i = 0; i < arr.size(); ++i) {
                if (indent_step > 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(current_indent + indent_step), ' ');
                }
                SerializeValueImpl(arr[i], indent_step, current_indent + indent_step, out);
                if (i + 1 < arr.size()) out.push_back(',');
            }
            if (indent_step > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(current_indent), ' ');
            }
            out.push_back(']');
            break;
        }
        case JsonType::kObject: {
            const auto& obj = v.AsObject();
            if (obj.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            size_t idx = 0;
            for (const auto& kv : obj) {
                if (indent_step > 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(current_indent + indent_step), ' ');
                }
                EscapeJsonString(kv.first, out);
                out += (indent_step > 0) ? ": " : ":";
                SerializeValueImpl(kv.second, indent_step, current_indent + indent_step, out);
                if (++idx < obj.size()) out.push_back(',');
            }
            if (indent_step > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(current_indent), ' ');
            }
            out.push_back('}');
            break;
        }
    }
}

}  // namespace

Result<JsonValue> ParseJson(std::string_view json_text) {
    JsonParser parser(json_text);
    return parser.ParseRoot();
}

std::string SerializeJson(const JsonValue& root, int indent_spaces) {
    std::string out;
    SerializeValueImpl(root, std::max(0, indent_spaces), 0, out);
    if (indent_spaces > 0) {
        out.push_back('\n');
    }
    return out;
}

}  // namespace livepin
