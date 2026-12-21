#ifndef LIVEPIN_CORE_UTF8_H_
#define LIVEPIN_CORE_UTF8_H_

#include <string>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

// Strictly validates RFC 3629 UTF-8 byte sequence (rejecting overlong encodings,
// unpaired UTF-16 surrogates U+D800..U+DFFF, and code points > U+10FFFF).
bool IsValidUtf8(std::string_view input) noexcept;

// Strict lossless conversion between UTF-8 (internal business strings) and
// UTF-16LE wide strings (Win32 *W APIs). Returns ErrorCode::kEncodingError on
// malformed sequences.
Result<std::wstring> Utf8ToWideStrict(std::string_view utf8);
Result<std::string> WideToUtf8Strict(std::wstring_view wide);

// Lossy/fallback convenience wrappers that replace malformed sequences with
// U+FFFD replacement character so logging/diagnostics never fail.
std::wstring Utf8ToWideLossy(std::string_view utf8);
std::string WideToUtf8Lossy(std::wstring_view wide);

}  // namespace livepin

#endif  // LIVEPIN_CORE_UTF8_H_
