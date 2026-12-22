#include "livepin/sticky/sticky_clipboard.h"

#include <cstring>
#include <string>

#include "livepin/core/utf8.h"

namespace livepin {
namespace {

bool OpenClipboardWithRetry(HWND owner) noexcept {
    for (int i = 0; i < 10; ++i) {
        if (::OpenClipboard(owner)) {
            return true;
        }
        ::Sleep(10);
    }
    return false;
}

bool PutClipboardBytes(UINT format, const void* data, size_t size) noexcept {
    if (format == 0 || data == nullptr || size == 0) return false;
    HGLOBAL hmem = ::GlobalAlloc(GMEM_MOVEABLE, size);
    if (hmem == nullptr) return false;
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

}  // namespace

Status WriteStickyTextToClipboard(HWND owner_hwnd, std::string_view utf8_text) noexcept {
    const std::wstring wide = Utf8ToWideLossy(utf8_text);
    if (!OpenClipboardWithRetry(owner_hwnd)) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to open clipboard", ::GetLastError());
    }
    ::EmptyClipboard();
    const bool ok = PutClipboardBytes(CF_UNICODETEXT, wide.c_str(), (wide.size() + 1u) * sizeof(wchar_t));
    ::CloseClipboard();
    return ok ? Status::Ok() : Status::Error(ErrorCode::kSystemApiFailure, "Failed to write CF_UNICODETEXT");
}

}  // namespace livepin
