#ifndef LIVEPIN_STICKY_STICKY_CLIPBOARD_H_
#define LIVEPIN_STICKY_STICKY_CLIPBOARD_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string_view>

#include "livepin/core/status.h"

namespace livepin {

// Writes UTF-8 text to clipboard as CF_UNICODETEXT.
Status WriteStickyTextToClipboard(HWND owner_hwnd, std::string_view utf8_text) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_STICKY_STICKY_CLIPBOARD_H_
