#include "livepin/core/clip_payload.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "livepin/core/utf8.h"

namespace livepin {
namespace {

bool IsUnreservedUrlChar(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':';
}

bool IsLivePinClipName(std::wstring_view name) noexcept {
    constexpr std::wstring_view kPrefix = L"LivePin_";
    constexpr std::wstring_view kSuffix = L".gif";
    if (name.size() <= kPrefix.size() + kSuffix.size()) {
        return false;
    }
    if (name.substr(0, kPrefix.size()) != kPrefix) {
        return false;
    }
    const std::wstring_view tail = name.substr(name.size() - kSuffix.size());
    return (tail == L".gif" || tail == L".GIF");
}

}  // namespace

std::vector<uint8_t> BuildDropFilesPayload(const std::vector<std::wstring>& file_paths) {
    // Win32 DROPFILES binary layout (20 bytes on both x86 and x64):
    //   uint32_t pFiles = 20
    //   int32_t  pt.x = 0, pt.y = 0
    //   int32_t  fNC = 0
    //   int32_t  fWide = 1
    // Followed by UTF-16LE NUL-terminated strings + trailing NUL.
    constexpr uint32_t kHeaderSize = 20u;
    size_t wchar_count = 1u;  // final double-NUL terminator
    for (const auto& p : file_paths) {
        if (!p.empty()) {
            wchar_count += p.size() + 1u;
        }
    }

    std::vector<uint8_t> buf(kHeaderSize + wchar_count * sizeof(uint16_t), 0);
    const uint32_t header[5] = {kHeaderSize, 0u, 0u, 0u, 1u};
    std::memcpy(buf.data(), header, sizeof(header));

    size_t byte_pos = kHeaderSize;
    for (const auto& p : file_paths) {
        if (p.empty()) {
            continue;
        }
        for (wchar_t ch : p) {
            const uint16_t u = static_cast<uint16_t>(ch);
            buf[byte_pos++] = static_cast<uint8_t>(u & 0xFFu);
            buf[byte_pos++] = static_cast<uint8_t>((u >> 8) & 0xFFu);
        }
        buf[byte_pos++] = 0u;
        buf[byte_pos++] = 0u;
    }
    return buf;
}

std::string FilePathToFileUrl(std::wstring_view windows_path) {
    const std::string utf8 = WideToUtf8Lossy(windows_path);
    std::string out = "file:///";
    out.reserve(utf8.size() + 16u);
    static const char kHex[] = "0123456789ABCDEF";
    for (unsigned char c : utf8) {
        if (c == '\\') {
            out.push_back('/');
        } else if (IsUnreservedUrlChar(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        }
    }
    return out;
}

std::string BuildCfHtmlPayload(std::string_view fragment_html, std::string_view source_url) {
    // CF_HTML requires 10-digit zero-padded byte offsets.
    constexpr const char* kPrefix = "<html>\r\n<body>\r\n<!--StartFragment-->";
    constexpr const char* kSuffix = "<!--EndFragment-->\r\n</body>\r\n</html>";

    std::string header_tmpl =
        "Version:0.9\r\n"
        "StartHTML:0000000000\r\n"
        "EndHTML:0000000000\r\n"
        "StartFragment:0000000000\r\n"
        "EndFragment:0000000000\r\n";
    if (!source_url.empty()) {
        header_tmpl += "SourceURL:";
        header_tmpl.append(source_url.data(), source_url.size());
        header_tmpl += "\r\n";
    }

    const size_t start_html = header_tmpl.size();
    const size_t start_frag = start_html + std::strlen(kPrefix);
    const size_t end_frag = start_frag + fragment_html.size();
    const size_t end_html = end_frag + std::strlen(kSuffix);

    char hdr[192]{};
    std::snprintf(
        hdr, sizeof(hdr),
        "Version:0.9\r\n"
        "StartHTML:%010zu\r\n"
        "EndHTML:%010zu\r\n"
        "StartFragment:%010zu\r\n"
        "EndFragment:%010zu\r\n",
        start_html, end_html, start_frag, end_frag);

    std::string out(hdr);
    if (!source_url.empty()) {
        out += "SourceURL:";
        out.append(source_url.data(), source_url.size());
        out += "\r\n";
    }
    out += kPrefix;
    out.append(fragment_html.data(), fragment_html.size());
    out += kSuffix;
    return out;
}

std::string BuildGifImgFragment(std::wstring_view gif_path, int32_t width, int32_t height) {
    const std::string url = FilePathToFileUrl(gif_path);
    char dims[64]{};
    if (width > 0 && height > 0) {
        std::snprintf(dims, sizeof(dims), " width=\"%d\" height=\"%d\"", static_cast<int>(width), static_cast<int>(height));
    }
    std::string html = "<img src=\"";
    html += url;
    html += "\"";
    html += dims;
    html += " />";
    return html;
}

std::wstring FormatClipFileName(int year, int month, int day, int hour, int minute, int second) {
    wchar_t buf[64]{};
    std::swprintf(
        buf, sizeof(buf) / sizeof(buf[0]),
        L"LivePin_%04d%02d%02d_%02d%02d%02d.gif",
        year, month, day, hour, minute, second);
    return std::wstring(buf);
}

std::vector<std::wstring> SelectClipsToEvict(std::vector<std::wstring> file_names, size_t keep_count) {
    std::vector<std::wstring> managed;
    managed.reserve(file_names.size());
    for (auto& name : file_names) {
        if (IsLivePinClipName(name)) {
            managed.push_back(std::move(name));
        }
    }
    if (managed.size() <= keep_count) {
        return {};
    }
    std::sort(managed.begin(), managed.end());
    const size_t evict_count = managed.size() - keep_count;
    managed.resize(evict_count);
    return managed;
}

std::wstring FormatByteSizeShort(uint64_t bytes) {
    wchar_t buf[32]{};
    if (bytes < 1024u) {
        std::swprintf(buf, 32, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024u * 1024u) {
        std::swprintf(buf, 32, L"%llu KB", static_cast<unsigned long long>((bytes + 512u) / 1024u));
    } else {
        std::swprintf(buf, 32, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    return std::wstring(buf);
}

}  // namespace livepin
