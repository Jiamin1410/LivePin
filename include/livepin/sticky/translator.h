#ifndef LIVEPIN_STICKY_TRANSLATOR_H_
#define LIVEPIN_STICKY_TRANSLATOR_H_

#include <string>
#include <vector>

#include "livepin/core/json_config.h"
#include "livepin/core/status.h"

namespace livepin {

// Synchronous WinHTTP translation call (invoked on background worker thread; zero UI blocking).
// Supports OpenAI-compatible APIs (OpenAI / DeepSeek / Gemini) and local Ollama (no API key needed).
Result<std::vector<std::string>> TranslateSegmentsViaWinHttp(
    const TranslationConfig& config,
    const std::vector<std::string>& segments);

}  // namespace livepin

#endif  // LIVEPIN_STICKY_TRANSLATOR_H_
