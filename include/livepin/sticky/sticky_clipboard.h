#ifndef LIVEPIN_STICKY_STICKY_CLIPBOARD_H_
#define LIVEPIN_STICKY_STICKY_CLIPBOARD_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

// Writes top-down 32-bit BGRA image to clipboard as CF_DIB (universal paste to WeChat/Feishu/Docs).
Status WriteStickyImageToClipboard(
    HWND owner_hwnd,
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) noexcept;

// Writes top-down 32-bit BGRA image to a lossless PNG file via Windows Imaging Component (WIC).
Status SaveBgraImageToPngFile(
    const std::wstring& file_path,
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) noexcept;

// Writes UTF-8 text to clipboard as CF_UNICODETEXT.
Status WriteStickyTextToClipboard(HWND owner_hwnd, std::string_view utf8_text) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_STICKY_STICKY_CLIPBOARD_H_
