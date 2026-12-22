#include "livepin/core/translation_protocol.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "livepin/core/json_config.h"

namespace livepin {
namespace {

std::string TrimWhitespace(std::string_view sv) {
    size_t b = 0;
    size_t e = sv.size();
    while (b < e && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string StripMarkdownCodeFence(std::string_view sv) {
    std::string s = TrimWhitespace(sv);
    if (s.size() >= 6 && s.substr(0, 3) == "```") {
        const size_t first_nl = s.find('\n');
        if (first_nl != std::string::npos) {
            s = s.substr(first_nl + 1);
        }
        const size_t end_fence = s.rfind("```");
        if (end_fence != std::string::npos) {
            s = s.substr(0, end_fence);
        }
        s = TrimWhitespace(s);
    }
    return s;
}

}  // namespace

Result<ParsedHttpUrl> ParseHttpUrl(std::string_view url) {
    const std::string trimmed = TrimWhitespace(url);
    ParsedHttpUrl out{};
    size_t pos = 0;
    if (trimmed.rfind("https://", 0) == 0) {
        out.is_https = true;
        out.port = 443;
        pos = 8;
    } else if (trimmed.rfind("http://", 0) == 0) {
        out.is_https = false;
        out.port = 80;
        pos = 7;
    } else {
        return Result<ParsedHttpUrl>::Err(ErrorCode::kParseError, "Translation URL must start with http:// or https://");
    }

    const size_t slash = trimmed.find('/', pos);
    const std::string host_port = (slash == std::string::npos)
        ? trimmed.substr(pos)
        : trimmed.substr(pos, slash - pos);
    out.path_and_query = (slash == std::string::npos) ? "/" : trimmed.substr(slash);

    if (host_port.empty()) {
        return Result<ParsedHttpUrl>::Err(ErrorCode::kParseError, "Missing host in translation URL");
    }

    const size_t colon = host_port.rfind(':');
    if (colon != std::string::npos && host_port.find(']') == std::string::npos) {
        out.host = host_port.substr(0, colon);
        const std::string port_str = host_port.substr(colon + 1);
        char* endp = nullptr;
        const long port_val = std::strtol(port_str.c_str(), &endp, 10);
        if (port_str.empty() || endp != port_str.c_str() + port_str.size() || port_val <= 0 || port_val > 65535) {
            return Result<ParsedHttpUrl>::Err(ErrorCode::kParseError, "Invalid port in translation URL");
        }
        out.port = static_cast<uint16_t>(port_val);
    } else {
        out.host = host_port;
    }

    if (out.host.empty()) {
        return Result<ParsedHttpUrl>::Err(ErrorCode::kParseError, "Empty host in translation URL");
    }
    return Result<ParsedHttpUrl>::Ok(std::move(out));
}

std::string BuildTranslationRequestJson(
    const std::string& model_name,
    const std::string& target_language,
    const std::vector<std::string>& segments) {
    JsonValue input_arr = JsonValue::MakeArray();
    // Serialize segments as a strict JSON array string inside the user message so LLMs return
    // exact 1-to-1 translated JSON array of strings.
    JsonValue::Array arr;
    arr.reserve(segments.size());
    for (const auto& s : segments) {
        arr.push_back(JsonValue::String(s));
    }
    input_arr = JsonValue::MakeArray(std::move(arr));
    const std::string serialized_input = SerializeJson(input_arr, 0);

    std::string sys_prompt =
        "You are a concise, accurate UI/document translator. Translate every string in the input JSON array into " +
        target_language +
        ". Return ONLY a valid JSON array of translated strings with the EXACT same length and order. "
        "Do not add explanations or markdown fences.";

    JsonValue sys_msg = JsonValue::MakeObject();
    sys_msg.Set("role", JsonValue::String("system"));
    sys_msg.Set("content", JsonValue::String(sys_prompt));

    JsonValue usr_msg = JsonValue::MakeObject();
    usr_msg.Set("role", JsonValue::String("user"));
    usr_msg.Set("content", JsonValue::String(serialized_input));

    JsonValue::Array messages;
    messages.push_back(std::move(sys_msg));
    messages.push_back(std::move(usr_msg));

    JsonValue root = JsonValue::MakeObject();
    root.Set("model", JsonValue::String(model_name));
    root.Set("temperature", JsonValue::Number(0.1));
    root.Set("stream", JsonValue::Bool(false));
    root.Set("messages", JsonValue::MakeArray(std::move(messages)));
    return SerializeJson(root, 0);
}

Result<std::vector<std::string>> ParseTranslationResponseJson(
    std::string_view response_body,
    size_t expected_count) {
    auto parsed = ParseJson(response_body);
    if (!parsed.ok()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kParseError, "Invalid JSON from translation API");
    }
    const JsonValue& root = parsed.value();

    // Check API error object first
    if (const auto* err = root.Find("error"); err != nullptr) {
        std::string msg = "Translation API error";
        if (err->IsObject()) {
            if (const auto* em = err->Find("message"); em != nullptr && em->IsString()) {
                msg = em->AsString();
            }
        } else if (err->IsString()) {
            msg = err->AsString();
        }
        return Result<std::vector<std::string>>::Err(ErrorCode::kSystemApiFailure, msg);
    }

    // Extract assistant content: OpenAI choices[0].message.content OR Ollama message.content
    std::string content;
    if (const auto* choices = root.Find("choices"); choices != nullptr && choices->IsArray() && !choices->AsArray().empty()) {
        const auto& c0 = choices->AsArray()[0];
        if (const auto* msg = c0.Find("message"); msg != nullptr) {
            if (const auto* ct = msg->Find("content"); ct != nullptr && ct->IsString()) {
                content = ct->AsString();
            }
        }
    } else if (const auto* msg = root.Find("message"); msg != nullptr && msg->IsObject()) {
        if (const auto* ct = msg->Find("content"); ct != nullptr && ct->IsString()) {
            content = ct->AsString();
        }
    }

    if (content.empty()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kParseError, "Empty translation content in response");
    }

    const std::string clean = StripMarkdownCodeFence(content);
    auto arr_res = ParseJson(clean);
    if (arr_res.ok() && arr_res.value().IsArray()) {
        const auto& items = arr_res.value().AsArray();
        std::vector<std::string> out;
        out.reserve(items.size());
        for (const auto& it : items) {
            out.push_back(it.IsString() ? it.AsString() : std::string());
        }
        if (expected_count == 0 || out.size() == expected_count) {
            return Result<std::vector<std::string>>::Ok(std::move(out));
        }
        // Pad or truncate gracefully if LLM merged/split slightly
        out.resize(expected_count);
        return Result<std::vector<std::string>>::Ok(std::move(out));
    }

    // Fallback: if single segment expected and model returned plain text directly
    if (expected_count == 1) {
        return Result<std::vector<std::string>>::Ok({clean});
    }

    // Line-split fallback for non-JSON model replies
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= clean.size()) {
        const size_t nl = clean.find('\n', start);
        const std::string line = TrimWhitespace(
            (nl == std::string::npos) ? std::string_view(clean).substr(start)
                                      : std::string_view(clean).substr(start, nl - start));
        if (!line.empty()) {
            lines.push_back(line);
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (lines.empty()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kParseError, "Could not parse translated segments");
    }
    if (expected_count > 0) {
        lines.resize(expected_count);
    }
    return Result<std::vector<std::string>>::Ok(std::move(lines));
}

}  // namespace livepin
