#ifndef LIVEPIN_CORE_CLIP_PAYLOAD_H_
#define LIVEPIN_CORE_CLIP_PAYLOAD_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace livepin {

// Pure (HWND-free) builders for multi-format clipboard payloads and clip cache policy.

// Win32 DROPFILES { DWORD pFiles; POINT pt; BOOL fNC; BOOL fWide; } + UTF-16 double-NUL list.
std::vector<uint8_t> BuildDropFilesPayload(const std::vector<std::wstring>& file_paths);

// "C:\Dir\a b.gif" -> "file:///C:/Dir/a%20b.gif" (UTF-8 percent-encoded).
std::string FilePathToFileUrl(std::wstring_view windows_path);

// Standard CF_HTML ("HTML Format") envelope with exact byte offsets; NUL-terminated by caller.
std::string BuildCfHtmlPayload(std::string_view fragment_html, std::string_view source_url = {});

// <img> fragment referencing a local GIF file.
std::string BuildGifImgFragment(std::wstring_view gif_path, int32_t width, int32_t height);

// "LivePin_20261222_001530.gif"
std::wstring FormatClipFileName(int year, int month, int day, int hour, int minute, int second);

// Given cache file names, returns the ones to delete so that only the newest `keep_count`
// LivePin_*.gif files remain (names sort chronologically). Foreign files are never evicted.
std::vector<std::wstring> SelectClipsToEvict(std::vector<std::wstring> file_names, size_t keep_count);

// "642 KB", "1.4 MB"
std::wstring FormatByteSizeShort(uint64_t bytes);

}  // namespace livepin

#endif  // LIVEPIN_CORE_CLIP_PAYLOAD_H_
