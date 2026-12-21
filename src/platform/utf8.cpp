#include "livepin/core/utf8.h"

#include <cstddef>
#include <cstdint>

namespace livepin {
namespace {

constexpr uint32_t kReplacementChar = 0xFFFDu;
constexpr uint32_t kMaxUnicodeCodePoint = 0x10FFFFu;
constexpr uint32_t kSurrogateHighStart = 0xD800u;
constexpr uint32_t kSurrogateHighEnd = 0xDBFFu;
constexpr uint32_t kSurrogateLowStart = 0xDC00u;
constexpr uint32_t kSurrogateLowEnd = 0xDFFFu;

bool IsContinuationByte(uint8_t b) noexcept {
    return (b & 0xC0u) == 0x80u;
}

// Decodes one RFC 3629 UTF-8 code point starting at index `pos`.
// Advances `pos` on success; on failure advances `pos` by 1 and returns false.
bool DecodeNextUtf8CodePoint(
    std::string_view input,
    size_t& pos,
    uint32_t& out_cp) noexcept {
    const size_t len = input.size();
    const uint8_t b0 = static_cast<uint8_t>(input[pos]);

    if (b0 < 0x80u) {
        out_cp = b0;
        pos += 1;
        return true;
    }

    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (pos + 1 >= len) {
            pos += 1;
            return false;
        }
        const uint8_t b1 = static_cast<uint8_t>(input[pos + 1]);
        if (!IsContinuationByte(b1)) {
            pos += 1;
            return false;
        }
        out_cp = ((static_cast<uint32_t>(b0 & 0x1Fu) << 6) |
                  static_cast<uint32_t>(b1 & 0x3Fu));
        pos += 2;
        return true;
    }

    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        if (pos + 2 >= len) {
            pos += 1;
            return false;
        }
        const uint8_t b1 = static_cast<uint8_t>(input[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(input[pos + 2]);
        if (!IsContinuationByte(b1) || !IsContinuationByte(b2)) {
            pos += 1;
            return false;
        }
        // Reject overlong 3-byte sequences (< U+0800) and UTF-16 surrogates (U+D800..U+DFFF).
        if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
            pos += 1;
            return false;
        }
        out_cp = ((static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
                  (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
                  static_cast<uint32_t>(b2 & 0x3Fu));
        pos += 3;
        return true;
    }

    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        if (pos + 3 >= len) {
            pos += 1;
            return false;
        }
        const uint8_t b1 = static_cast<uint8_t>(input[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(input[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(input[pos + 3]);
        if (!IsContinuationByte(b1) || !IsContinuationByte(b2) || !IsContinuationByte(b3)) {
            pos += 1;
            return false;
        }
        // Reject overlong 4-byte (< U+10000) and out-of-range (> U+10FFFF).
        if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 > 0x8Fu)) {
            pos += 1;
            return false;
        }
        out_cp = ((static_cast<uint32_t>(b0 & 0x07u) << 18) |
                  (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                  (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
                  static_cast<uint32_t>(b3 & 0x3Fu));
        pos += 4;
        return true;
    }

    pos += 1;
    return false;
}

void AppendCodePointAsWide(uint32_t cp, std::wstring& out) {
    if (cp <= 0xFFFFu) {
        out.push_back(static_cast<wchar_t>(cp));
    } else {
        const uint32_t adjusted = cp - 0x10000u;
        const wchar_t high = static_cast<wchar_t>(kSurrogateHighStart + (adjusted >> 10));
        const wchar_t low = static_cast<wchar_t>(kSurrogateLowStart + (adjusted & 0x3FFu));
        out.push_back(high);
        out.push_back(low);
    }
}

void AppendCodePointAsUtf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= kMaxUnicodeCodePoint) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

}  // namespace

bool IsValidUtf8(std::string_view input) noexcept {
    size_t pos = 0;
    uint32_t cp = 0;
    while (pos < input.size()) {
        if (!DecodeNextUtf8CodePoint(input, pos, cp)) {
            return false;
        }
    }
    return true;
}

Result<std::wstring> Utf8ToWideStrict(std::string_view utf8) {
    std::wstring result;
    result.reserve(utf8.size());
    size_t pos = 0;
    uint32_t cp = 0;
    while (pos < utf8.size()) {
        const size_t err_offset = pos;
        if (!DecodeNextUtf8CodePoint(utf8, pos, cp)) {
            return Result<std::wstring>::Err(
                ErrorCode::kEncodingError,
                "Invalid UTF-8 byte sequence at offset " + std::to_string(err_offset));
        }
        AppendCodePointAsWide(cp, result);
    }
    return Result<std::wstring>::Ok(std::move(result));
}

Result<std::string> WideToUtf8Strict(std::wstring_view wide) {
    std::string result;
    result.reserve(wide.size() * 2);
    size_t pos = 0;
    while (pos < wide.size()) {
        const uint32_t u0 = static_cast<uint16_t>(wide[pos]);
        if (u0 >= kSurrogateHighStart && u0 <= kSurrogateHighEnd) {
            if (pos + 1 >= wide.size()) {
                return Result<std::string>::Err(
                    ErrorCode::kEncodingError,
                    "Trailing unpaired UTF-16 high surrogate at index " + std::to_string(pos));
            }
            const uint32_t u1 = static_cast<uint16_t>(wide[pos + 1]);
            if (u1 < kSurrogateLowStart || u1 > kSurrogateLowEnd) {
                return Result<std::string>::Err(
                    ErrorCode::kEncodingError,
                    "Unpaired UTF-16 high surrogate at index " + std::to_string(pos));
            }
            const uint32_t cp = 0x10000u + (((u0 - kSurrogateHighStart) << 10) |
                                            (u1 - kSurrogateLowStart));
            AppendCodePointAsUtf8(cp, result);
            pos += 2;
        } else if (u0 >= kSurrogateLowStart && u0 <= kSurrogateLowEnd) {
            return Result<std::string>::Err(
                ErrorCode::kEncodingError,
                "Unpaired UTF-16 low surrogate at index " + std::to_string(pos));
        } else {
            AppendCodePointAsUtf8(u0, result);
            pos += 1;
        }
    }
    return Result<std::string>::Ok(std::move(result));
}

std::wstring Utf8ToWideLossy(std::string_view utf8) {
    std::wstring result;
    result.reserve(utf8.size());
    size_t pos = 0;
    uint32_t cp = 0;
    while (pos < utf8.size()) {
        if (!DecodeNextUtf8CodePoint(utf8, pos, cp)) {
            AppendCodePointAsWide(kReplacementChar, result);
        } else {
            AppendCodePointAsWide(cp, result);
        }
    }
    return result;
}

std::string WideToUtf8Lossy(std::wstring_view wide) {
    std::string result;
    result.reserve(wide.size() * 2);
    size_t pos = 0;
    while (pos < wide.size()) {
        const uint32_t u0 = static_cast<uint16_t>(wide[pos]);
        if (u0 >= kSurrogateHighStart && u0 <= kSurrogateHighEnd) {
            if (pos + 1 < wide.size()) {
                const uint32_t u1 = static_cast<uint16_t>(wide[pos + 1]);
                if (u1 >= kSurrogateLowStart && u1 <= kSurrogateLowEnd) {
                    const uint32_t cp = 0x10000u + (((u0 - kSurrogateHighStart) << 10) |
                                                    (u1 - kSurrogateLowStart));
                    AppendCodePointAsUtf8(cp, result);
                    pos += 2;
                    continue;
                }
            }
            AppendCodePointAsUtf8(kReplacementChar, result);
            pos += 1;
        } else if (u0 >= kSurrogateLowStart && u0 <= kSurrogateLowEnd) {
            AppendCodePointAsUtf8(kReplacementChar, result);
            pos += 1;
        } else {
            AppendCodePointAsUtf8(u0, result);
            pos += 1;
        }
    }
    return result;
}

}  // namespace livepin
