#ifndef LIVEPIN_CORE_TRANSLATION_PROTOCOL_H_
#define LIVEPIN_CORE_TRANSLATION_PROTOCOL_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "livepin/core/status.h"

namespace livepin {

struct ParsedHttpUrl {
    bool is_https = true;
    std::string host;
    uint16_t port = 443;
    std::string path_and_query;

    bool IsLocalhost() const noexcept {
        return host == "localhost" || host == "127.0.0.1" || host == "::1";
    }
};

// Splits http(s)://host[:port][/path?query] for WinHTTP without pulling <winhttp.h>.
Result<ParsedHttpUrl> ParseHttpUrl(std::string_view url);

// Builds an OpenAI-compatible / Ollama /api/chat JSON body asking to translate `segments`
// into `target_language` while preserving exact 1-to-1 numbered correspondence.
std::string BuildTranslationRequestJson(
    const std::string& model_name,
    const std::string& target_language,
    const std::vector<std::string>& segments);

// Extracts translated segments from OpenAI (`choices[0].message.content`) or Ollama (`message.content`) JSON.
Result<std::vector<std::string>> ParseTranslationResponseJson(
    std::string_view response_body,
    size_t expected_count);

}  // namespace livepin

#endif  // LIVEPIN_CORE_TRANSLATION_PROTOCOL_H_
