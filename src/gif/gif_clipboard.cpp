#include "livepin/gif/gif_recorder_controller.h"

#include <ole2.h>

#include <cstring>
#include <string>
#include <vector>

#include "livepin/core/clip_payload.h"
#include "livepin/platform/logger.h"

namespace livepin {
namespace {

bool SetClipboardGlobalBytes(UINT format, const void* data, size_t size) noexcept {
    if (format == 0 || data == nullptr || size == 0) {
        return false;
    }
    HGLOBAL hmem = ::GlobalAlloc(GMEM_MOVEABLE, size);
    if (hmem == nullptr) {
        return false;
    }
    void* dst = ::GlobalLock(hmem);
    if (dst == nullptr) {
        ::GlobalFree(hmem);
        return false;
    }
    std::memcpy(dst, data, size);
    ::GlobalUnlock(hmem);
    if (::SetClipboardData(format, hmem) == nullptr) {
        ::GlobalFree(hmem);
        return false;
    }
    return true;
}

bool EnsureDirExists(const std::wstring& path) noexcept {
    if (path.empty()) {
        return false;
    }
    if (::CreateDirectoryW(path.c_str(), nullptr)) {
        return true;
    }
    return ::GetLastError() == ERROR_ALREADY_EXISTS;
}

}  // namespace

Status WriteGifToClipboard(
    HWND owner_hwnd,
    const std::wstring& gif_path,
    const std::vector<uint8_t>& gif_bytes,
    int32_t width,
    int32_t height) noexcept {
    if (gif_path.empty() || gif_bytes.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "Empty GIF path or bytes for clipboard");
    }

    const std::vector<uint8_t> drop_payload = BuildDropFilesPayload({gif_path});
    const std::string html_payload = BuildCfHtmlPayload(BuildGifImgFragment(gif_path, width, height));
    const DWORD drop_effect = DROPEFFECT_COPY;

    const UINT cf_drop_effect = ::RegisterClipboardFormatW(L"Preferred DropEffect");
    const UINT cf_html = ::RegisterClipboardFormatW(L"HTML Format");
    const UINT cf_image_gif = ::RegisterClipboardFormatW(L"image/gif");
    const UINT cf_gif = ::RegisterClipboardFormatW(L"GIF");

    bool opened = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (::OpenClipboard(owner_hwnd)) {
            opened = true;
            break;
        }
        ::Sleep(10);
    }
    if (!opened) {
        const DWORD err = ::GetLastError();
        LIVEPIN_LOG_WIN32("GIF", "OpenClipboard", err);
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to open system clipboard", err);
    }

    ::EmptyClipboard();
    const bool hdrop_ok = SetClipboardGlobalBytes(CF_HDROP, drop_payload.data(), drop_payload.size());
    (void)SetClipboardGlobalBytes(cf_drop_effect, &drop_effect, sizeof(drop_effect));
    (void)SetClipboardGlobalBytes(cf_html, html_payload.c_str(), html_payload.size() + 1u);
    (void)SetClipboardGlobalBytes(cf_image_gif, gif_bytes.data(), gif_bytes.size());
    (void)SetClipboardGlobalBytes(cf_gif, gif_bytes.data(), gif_bytes.size());
    ::CloseClipboard();

    if (!hdrop_ok) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to write CF_HDROP to clipboard");
    }
    return Status::Ok();
}

Result<std::wstring> EnsureClipCacheDirectory() noexcept {
    wchar_t temp_buf[MAX_PATH * 2]{};
    const DWORD len = ::GetTempPathW(static_cast<DWORD>(sizeof(temp_buf) / sizeof(temp_buf[0])), temp_buf);
    if (len == 0 || len >= sizeof(temp_buf) / sizeof(temp_buf[0])) {
        return Result<std::wstring>::Err(ErrorCode::kSystemApiFailure, "GetTempPathW failed", ::GetLastError());
    }
    std::wstring base(temp_buf, len);
    while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) {
        base.pop_back();
    }
    const std::wstring root = base + L"\\LivePin";
    const std::wstring clips = root + L"\\Clips";
    if (!EnsureDirExists(root) || !EnsureDirExists(clips)) {
        return Result<std::wstring>::Err(ErrorCode::kIoError, "Failed to create GIF cache directory", ::GetLastError());
    }
    return Result<std::wstring>::Ok(clips);
}

size_t RotateClipCache(const std::wstring& directory, size_t keep_count) noexcept {
    if (directory.empty()) {
        return 0;
    }
    const std::wstring pattern = directory + L"\\LivePin_*.gif";
    WIN32_FIND_DATAW fd{};
    HANDLE find = ::FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) {
        return 0;
    }

    std::vector<std::wstring> names;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            names.emplace_back(fd.cFileName);
        }
    } while (::FindNextFileW(find, &fd));
    ::FindClose(find);

    const std::vector<std::wstring> to_evict = SelectClipsToEvict(std::move(names), keep_count);
    size_t deleted = 0;
    for (const auto& name : to_evict) {
        const std::wstring full = directory + L"\\" + name;
        if (::DeleteFileW(full.c_str())) {
            deleted++;
        }
    }
    return deleted;
}

}  // namespace livepin
