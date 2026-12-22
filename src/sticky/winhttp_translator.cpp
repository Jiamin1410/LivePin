#include "livepin/sticky/translator.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <string>

#include "livepin/core/translation_protocol.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/logger.h"
#include "livepin/platform/raii_handles.h"

namespace livepin {
namespace {

struct WinHttpHandleTraits {
    static HINTERNET Invalid() noexcept { return nullptr; }
    static bool IsValid(HINTERNET h) noexcept { return h != nullptr; }
    static void Close(HINTERNET h) noexcept { ::WinHttpCloseHandle(h); }
};

using UniqueHttpHandle = UniqueWinHandle<HINTERNET, WinHttpHandleTraits>;

}  // namespace

Result<std::vector<std::string>> TranslateSegmentsViaWinHttp(
    const TranslationConfig& config,
    const std::vector<std::string>& segments) {
    if (segments.empty()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kInvalidArgument, "No text to translate");
    }

    auto url_res = ParseHttpUrl(config.endpoint_url);
    if (!url_res.ok()) {
        return Result<std::vector<std::string>>::FromStatus(url_res.status());
    }
    const ParsedHttpUrl& url = url_res.value();

    if (config.api_key.empty() && !url.IsLocalhost()) {
        return Result<std::vector<std::string>>::Err(
            ErrorCode::kInvalidArgument,
            "请在 config.json 配置 translation.api_key 或使用本地 Ollama");
    }

    const std::string req_body = BuildTranslationRequestJson(
        config.model_name.empty() ? "gpt-4o-mini" : config.model_name,
        config.target_language.empty() ? "zh-CN" : config.target_language,
        segments);

    UniqueHttpHandle session(::WinHttpOpen(
        L"LivePin/0.1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!session.IsValid()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kSystemApiFailure, "WinHttpOpen failed", ::GetLastError());
    }

    const int timeout_ms = std::clamp(config.timeout_ms, 2000, 120000);
    ::WinHttpSetTimeouts(session.Get(), timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    const std::wstring w_host = Utf8ToWideLossy(url.host);
    UniqueHttpHandle conn(::WinHttpConnect(session.Get(), w_host.c_str(), url.port, 0));
    if (!conn.IsValid()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kSystemApiFailure, "WinHttpConnect failed", ::GetLastError());
    }

    const std::wstring w_path = Utf8ToWideLossy(url.path_and_query);
    const DWORD req_flags = url.is_https ? WINHTTP_FLAG_SECURE : 0u;
    UniqueHttpHandle req(::WinHttpOpenRequest(
        conn.Get(),
        L"POST",
        w_path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        req_flags));
    if (!req.IsValid()) {
        return Result<std::vector<std::string>>::Err(ErrorCode::kSystemApiFailure, "WinHttpOpenRequest failed", ::GetLastError());
    }

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!config.api_key.empty()) {
        headers += L"Authorization: Bearer ";
        headers += Utf8ToWideLossy(config.api_key);
        headers += L"\r\n";
    }

    if (!::WinHttpSendRequest(
            req.Get(),
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            const_cast<char*>(req_body.data()),
            static_cast<DWORD>(req_body.size()),
            static_cast<DWORD>(req_body.size()),
            0)) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Translate", "WinHttpSendRequest", err);
        return Result<std::vector<std::string>>::Err(
            ErrorCode::kIoError,
            url.IsLocalhost() ? "无法连接本地翻译服务 (Ollama)" : "翻译接口连接失败，请检查网络或配置",
            err);
    }

    if (!::WinHttpReceiveResponse(req.Get(), nullptr)) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("Translate", "WinHttpReceiveResponse", err);
        return Result<std::vector<std::string>>::Err(ErrorCode::kIoError, "翻译接口响应超时或中断", err);
    }

    DWORD status_code = 0;
    DWORD status_sz = sizeof(status_code);
    ::WinHttpQueryHeaders(
        req.Get(),
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_sz,
        WINHTTP_NO_HEADER_INDEX);

    std::string response;
    while (true) {
        DWORD avail = 0;
        if (!::WinHttpQueryDataAvailable(req.Get(), &avail) || avail == 0) {
            break;
        }
        const size_t offset = response.size();
        if (offset + avail > 4u * 1024u * 1024u) {
            break;
        }
        response.resize(offset + avail);
        DWORD read_now = 0;
        if (!::WinHttpReadData(req.Get(), &response[offset], avail, &read_now)) {
            break;
        }
        response.resize(offset + read_now);
        if (read_now == 0) break;
    }

    if (status_code < 200 || status_code >= 300) {
        LIVEPIN_LOG_WARN("Translate", "HTTP %lu from %s", static_cast<unsigned long>(status_code), url.host.c_str());
        auto err_parsed = ParseTranslationResponseJson(response, segments.size());
        if (!err_parsed.ok() && !err_parsed.status().message.empty()) {
            return Result<std::vector<std::string>>::Err(
                ErrorCode::kSystemApiFailure,
                "HTTP " + std::to_string(status_code) + ": " + err_parsed.status().message,
                status_code);
        }
        return Result<std::vector<std::string>>::Err(
            ErrorCode::kSystemApiFailure,
            "翻译接口返回 HTTP " + std::to_string(status_code),
            status_code);
    }

    return ParseTranslationResponseJson(response, segments.size());
}

}  // namespace livepin
