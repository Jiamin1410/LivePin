#include "livepin/core/sticky_model.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace livepin {
namespace {

struct CodepointSpan {
    size_t byte_start = 0;
    size_t byte_end = 0;
    uint32_t cp = 0;
};

std::vector<CodepointSpan> DecodeUtf8Spans(const std::string& text) {
    std::vector<CodepointSpan> spans;
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t len = 1;
        uint32_t cp = c;
        if ((c & 0x80u) == 0u) {
            len = 1;
            cp = c;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < n) {
            len = 2;
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < n) {
            len = 3;
            cp = ((c & 0x0Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < n) {
            len = 4;
            cp = ((c & 0x07u) << 18) |
                 ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
        }
        spans.push_back(CodepointSpan{i, i + len, cp});
        i += len;
    }
    return spans;
}

bool IsCjkCodepoint(uint32_t cp) noexcept {
    return (cp >= 0x4E00u && cp <= 0x9FFFu) ||
           (cp >= 0x3400u && cp <= 0x4DBFu) ||
           (cp >= 0x3000u && cp <= 0x303Fu) ||
           (cp >= 0xFF00u && cp <= 0xFFEFu);
}

bool IsSentenceEndCodepoint(uint32_t cp) noexcept {
    return cp == '.' || cp == '!' || cp == '?' || cp == ':' || cp == ';' ||
           cp == 0x3002u /* 。 */ || cp == 0xFF01u /* ！ */ || cp == 0xFF1Fu /* ？ */ ||
           cp == 0xFF1Au /* ： */ || cp == 0xFF1Bu /* ； */;
}

// Computes approximate x-edge array of length (codepoint_count + 1) in image coordinates.
std::vector<float> ComputeCharXEdges(const OcrLine& line, const std::vector<CodepointSpan>& spans) {
    const size_t n = spans.size();
    std::vector<float> edges(n + 1, static_cast<float>(line.bounds.x));
    if (n == 0 || line.bounds.width <= 0) {
        return edges;
    }

    // If word boxes are available and match line text structure, interpolate inside each word box
    // for accurate kerning/gap handling; otherwise use character-weight interpolation across line.
    if (!line.words.empty()) {
        size_t cp_pos = 0;
        for (size_t wi = 0; wi < line.words.size() && cp_pos < n; ++wi) {
            const auto& w = line.words[wi];
            // Advance past any whitespace separator between words
            while (cp_pos < n && spans[cp_pos].cp == ' ') {
                const float prev_x = (cp_pos > 0) ? edges[cp_pos] : static_cast<float>(line.bounds.x);
                edges[cp_pos] = prev_x;
                edges[cp_pos + 1] = static_cast<float>(w.bounds.x);
                cp_pos++;
            }
            const auto w_spans = DecodeUtf8Spans(w.text);
            const size_t take = std::min(w_spans.size(), n - cp_pos);
            if (take == 0) {
                continue;
            }
            const float x0 = static_cast<float>(w.bounds.x);
            const float dx = static_cast<float>(w.bounds.width) / static_cast<float>(take);
            for (size_t k = 0; k < take; ++k) {
                edges[cp_pos + k] = x0 + dx * static_cast<float>(k);
                edges[cp_pos + k + 1] = x0 + dx * static_cast<float>(k + 1);
            }
            cp_pos += take;
        }
        while (cp_pos < n) {
            edges[cp_pos + 1] = static_cast<float>(line.bounds.Right());
            cp_pos++;
        }
        return edges;
    }

    float total_w = 0.0f;
    std::vector<float> weights(n, 1.0f);
    for (size_t i = 0; i < n; ++i) {
        weights[i] = IsCjkCodepoint(spans[i].cp) ? 1.8f : (spans[i].cp == ' ' ? 0.5f : 1.0f);
        total_w += weights[i];
    }
    if (total_w <= 0.0f) total_w = 1.0f;
    float acc = 0.0f;
    edges[0] = static_cast<float>(line.bounds.x);
    for (size_t i = 0; i < n; ++i) {
        acc += weights[i];
        edges[i + 1] = static_cast<float>(line.bounds.x) +
                       static_cast<float>(line.bounds.width) * (acc / total_w);
    }
    return edges;
}

void OrderSelection(const TextSelection& sel, TextCaret& start, TextCaret& end) noexcept {
    if (sel.anchor.line_index < sel.focus.line_index ||
        (sel.anchor.line_index == sel.focus.line_index && sel.anchor.char_index <= sel.focus.char_index)) {
        start = sel.anchor;
        end = sel.focus;
    } else {
        start = sel.focus;
        end = sel.anchor;
    }
}

uint8_t MedianChannel(std::vector<uint8_t>& values) noexcept {
    if (values.empty()) return 245;
    const size_t mid = values.size() / 2u;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
    return values[mid];
}

double RelativeLuminance(StickyRgb c) noexcept {
    auto lin = [](uint8_t ch) -> double {
        const double s = static_cast<double>(ch) / 255.0;
        return (s <= 0.03928) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

bool IsFullwidthPunctuation(uint32_t cp) noexcept {
    return (cp >= 0x3001u && cp <= 0x301Fu) ||
           (cp >= 0xFF01u && cp <= 0xFF0Fu) ||
           (cp >= 0xFF1Au && cp <= 0xFF20u) ||
           (cp >= 0xFF3Bu && cp <= 0xFF40u) ||
           (cp >= 0xFF5Bu && cp <= 0xFF65u);
}

bool IsAsciiDigit(uint32_t cp) noexcept {
    return cp >= '0' && cp <= '9';
}

std::string StripSpuriousCjkSpaces(const std::string& text) {
    const auto spans = DecodeUtf8Spans(text);
    if (spans.size() < 2) return text;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < spans.size(); ++i) {
        const uint32_t cur = spans[i].cp;
        const uint32_t prev = (i > 0) ? spans[i - 1].cp : 0u;
        const uint32_t next = (i + 1 < spans.size()) ? spans[i + 1].cp : 0u;

        // Convert full-width dot/comma/colon/percent between ASCII digits into clean ASCII
        if (cur == 0xFF0Eu /* ． */ && (IsAsciiDigit(prev) || IsAsciiDigit(next) || prev == ' ' || next == ' ')) {
            out.push_back('.');
            continue;
        }
        if (cur == 0xFF05u /* ％ */ && (IsAsciiDigit(prev) || prev == ' ')) {
            out.push_back('%');
            continue;
        }

        if (cur == ' ' && i > 0 && i + 1 < spans.size()) {
            // 1. Space between two CJK characters
            if (IsCjkCodepoint(prev) && IsCjkCodepoint(next)) continue;
            // 2. Space adjacent to full-width CJK punctuation
            if (IsFullwidthPunctuation(prev) || IsFullwidthPunctuation(next)) continue;
            // 3. Space around '.', ',', ':' between digits (e.g. "10 : 30", "1 . 93", "128 , 500")
            if ((prev == '.' || prev == ',' || prev == ':' || prev == 0xFF0Eu || prev == 0xFF0Cu || prev == 0xFF1Au) &&
                IsAsciiDigit(next)) {
                continue;
            }
            if (IsAsciiDigit(prev) &&
                (next == '.' || next == ',' || next == ':' || next == '%' || next == 0xFF0Eu || next == 0xFF0Cu ||
                 next == 0xFF1Au || next == 0xFF05u)) {
                continue;
            }
            // 4. Space immediately after '(' or before ')'
            if (prev == '(' || next == ')') continue;
            // 5. Space between leading +/- sign and digit (e.g. "+ 4.00%")
            if ((prev == '+' || prev == '-') && IsAsciiDigit(next) &&
                (i < 2 || spans[i - 2].cp == ' ')) {
                continue;
            }
        }
        out.append(text, spans[i].byte_start, spans[i].byte_end - spans[i].byte_start);
    }
    return out;
}

}  // namespace

void NormalizeOcrDocument(OcrDocument& doc) {
    // Drop empty lines, clean spurious inter-CJK spaces (WinRT zh-Hans quirk), & ensure bounds.
    std::vector<OcrLine> cleaned;
    cleaned.reserve(doc.lines.size());
    for (auto& line : doc.lines) {
        if (line.text.empty()) continue;
        line.text = StripSpuriousCjkSpaces(line.text);
        if (line.bounds.IsEmpty() && !line.words.empty()) {
            PhysicalRect u = line.words[0].bounds;
            for (size_t i = 1; i < line.words.size(); ++i) {
                u = UnionRects(u, line.words[i].bounds);
            }
            line.bounds = u;
        }
        if (line.bounds.IsEmpty()) continue;
        cleaned.push_back(std::move(line));
    }

    // Natural reading order: group lines with strong vertical overlap as same row, then sort left-to-right.
    std::sort(cleaned.begin(), cleaned.end(), [](const OcrLine& a, const OcrLine& b) {
        const int32_t ov_top = std::max(a.bounds.y, b.bounds.y);
        const int32_t ov_bot = std::min(a.bounds.Bottom(), b.bounds.Bottom());
        const int32_t min_h = std::max(1, std::min(a.bounds.height, b.bounds.height));
        if (ov_bot - ov_top >= min_h / 2) {
            return a.bounds.x < b.bounds.x;
        }
        return a.bounds.y < b.bounds.y;
    });
    doc.lines = std::move(cleaned);
}

bool IsPointOverOcrText(const OcrDocument& doc, float img_x, float img_y) noexcept {
    constexpr float kPad = 4.0f;
    for (const auto& line : doc.lines) {
        if (img_x >= static_cast<float>(line.bounds.x) - kPad &&
            img_x <= static_cast<float>(line.bounds.Right()) + kPad &&
            img_y >= static_cast<float>(line.bounds.y) - kPad &&
            img_y <= static_cast<float>(line.bounds.Bottom()) + kPad) {
            return true;
        }
    }
    return false;
}

TextCaret HitTestOcrCaret(const OcrDocument& doc, float img_x, float img_y, bool snap_nearest) noexcept {
    if (doc.lines.empty()) {
        return TextCaret{};
    }

    int32_t chosen_line = -1;
    float best_dist = 1e30f;
    constexpr float kHitPad = 4.0f;

    for (size_t i = 0; i < doc.lines.size(); ++i) {
        const auto& rc = doc.lines[i].bounds;
        const float dx = (img_x < rc.x) ? (rc.x - img_x) : ((img_x > rc.Right()) ? (img_x - rc.Right()) : 0.0f);
        const float dy = (img_y < rc.y) ? (rc.y - img_y) : ((img_y > rc.Bottom()) ? (img_y - rc.Bottom()) : 0.0f);
        if (!snap_nearest) {
            if (dx <= kHitPad && dy <= kHitPad) {
                chosen_line = static_cast<int32_t>(i);
                break;
            }
        } else {
            // Bias vertical distance slightly so dragging horizontally stays on the active line.
            const float d2 = dx * dx + (dy * 2.5f) * (dy * 2.5f);
            if (d2 < best_dist) {
                best_dist = d2;
                chosen_line = static_cast<int32_t>(i);
            }
        }
    }

    if (chosen_line < 0) {
        return TextCaret{};
    }

    const OcrLine& line = doc.lines[static_cast<size_t>(chosen_line)];
    const auto spans = DecodeUtf8Spans(line.text);
    const auto edges = ComputeCharXEdges(line, spans);
    int32_t best_char = 0;
    float best_x_err = 1e30f;
    for (size_t k = 0; k < edges.size(); ++k) {
        const float err = std::fabs(img_x - edges[k]);
        if (err < best_x_err) {
            best_x_err = err;
            best_char = static_cast<int32_t>(k);
        }
    }
    return TextCaret{chosen_line, best_char};
}

std::vector<PhysicalRect> ComputeSelectionHighlightRects(
    const OcrDocument& doc,
    const TextSelection& selection) {
    std::vector<PhysicalRect> rects;
    if (selection.IsEmpty() || doc.lines.empty()) {
        return rects;
    }

    TextCaret start{}, end{};
    OrderSelection(selection, start, end);
    const int32_t max_line = static_cast<int32_t>(doc.lines.size()) - 1;
    start.line_index = std::clamp(start.line_index, 0, max_line);
    end.line_index = std::clamp(end.line_index, 0, max_line);

    for (int32_t li = start.line_index; li <= end.line_index; ++li) {
        const OcrLine& line = doc.lines[static_cast<size_t>(li)];
        const auto spans = DecodeUtf8Spans(line.text);
        const int32_t n = static_cast<int32_t>(spans.size());
        const int32_t c0 = (li == start.line_index) ? std::clamp(start.char_index, 0, n) : 0;
        const int32_t c1 = (li == end.line_index) ? std::clamp(end.char_index, 0, n) : n;
        if (c1 <= c0) continue;

        const auto edges = ComputeCharXEdges(line, spans);
        const int32_t x0 = static_cast<int32_t>(std::floor(edges[static_cast<size_t>(c0)]));
        const int32_t x1 = static_cast<int32_t>(std::ceil(edges[static_cast<size_t>(c1)]));
        if (x1 > x0) {
            rects.push_back(PhysicalRect{x0, line.bounds.y, x1 - x0, line.bounds.height});
        }
    }
    return rects;
}

std::string ExtractSelectedText(const OcrDocument& doc, const TextSelection& selection) {
    if (selection.IsEmpty() || doc.lines.empty()) {
        return {};
    }
    TextCaret start{}, end{};
    OrderSelection(selection, start, end);
    const int32_t max_line = static_cast<int32_t>(doc.lines.size()) - 1;
    start.line_index = std::clamp(start.line_index, 0, max_line);
    end.line_index = std::clamp(end.line_index, 0, max_line);

    std::string out;
    for (int32_t li = start.line_index; li <= end.line_index; ++li) {
        const OcrLine& line = doc.lines[static_cast<size_t>(li)];
        const auto spans = DecodeUtf8Spans(line.text);
        const int32_t n = static_cast<int32_t>(spans.size());
        const int32_t c0 = (li == start.line_index) ? std::clamp(start.char_index, 0, n) : 0;
        const int32_t c1 = (li == end.line_index) ? std::clamp(end.char_index, 0, n) : n;
        if (c1 <= c0) continue;

        if (!out.empty()) {
            out.push_back('\n');
        }
        const size_t b0 = spans[static_cast<size_t>(c0)].byte_start;
        const size_t b1 = spans[static_cast<size_t>(c1 - 1)].byte_end;
        out.append(line.text, b0, b1 - b0);
    }
    return out;
}

std::vector<TranslationParagraph> MergeOcrLinesToParagraphs(const OcrDocument& doc) {
    std::vector<TranslationParagraph> blocks;
    if (doc.lines.empty()) {
        return blocks;
    }

    for (const auto& line : doc.lines) {
        if (line.text.empty()) continue;

        bool merged = false;
        if (!blocks.empty()) {
            auto& prev = blocks.back();
            const int32_t line_h = std::max(8, line.bounds.height);
            const int32_t v_gap = line.bounds.y - prev.bounds.Bottom();
            const int32_t left_diff = std::abs(line.bounds.x - prev.bounds.x);
            const bool horiz_overlap =
                std::min(line.bounds.Right(), prev.bounds.Right()) > std::max(line.bounds.x, prev.bounds.x);

            const auto prev_spans = DecodeUtf8Spans(prev.source_text);
            const auto cur_spans = DecodeUtf8Spans(line.text);
            const uint32_t last_cp = prev_spans.empty() ? 0u : prev_spans.back().cp;
            const uint32_t first_cp = cur_spans.empty() ? 0u : cur_spans.front().cp;

            // Merge consecutive wrapped lines within the same visual paragraph (eliminates PDF hard breaks).
            if (v_gap >= -line_h / 3 &&
                v_gap <= static_cast<int32_t>(line_h * 0.85f) &&
                horiz_overlap &&
                left_diff <= line_h * 3 &&
                !IsSentenceEndCodepoint(last_cp)) {
                if (!prev.source_text.empty() && prev.source_text.back() == '-' && !IsCjkCodepoint(first_cp)) {
                    prev.source_text.pop_back();
                } else if (!IsCjkCodepoint(last_cp) && !IsCjkCodepoint(first_cp)) {
                    prev.source_text.push_back(' ');
                }
                prev.source_text += line.text;
                prev.bounds = UnionRects(prev.bounds, line.bounds);
                merged = true;
            }
        }

        if (!merged) {
            TranslationParagraph blk{};
            blk.bounds = line.bounds;
            blk.source_text = line.text;
            blocks.push_back(std::move(blk));
        }
    }
    return blocks;
}

std::string FormatSmartFullText(const OcrDocument& doc) {
    const auto blocks = MergeOcrLinesToParagraphs(doc);
    std::string out;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i > 0) out.push_back('\n');
        out += blocks[i].source_text;
    }
    return out;
}

void SampleBoxBackgroundAndForeground(
    const uint8_t* bgra,
    int32_t img_w,
    int32_t img_h,
    int32_t stride_bytes,
    const PhysicalRect& box,
    StickyRgb* out_bg,
    StickyRgb* out_fg) noexcept {
    StickyRgb bg{248, 250, 252};
    if (bgra != nullptr && img_w > 0 && img_h > 0 && stride_bytes >= img_w * 4 && !box.IsEmpty()) {
        std::vector<uint8_t> rs, gs, bs;
        rs.reserve(128);
        gs.reserve(128);
        bs.reserve(128);

        auto sample_pt = [&](int32_t x, int32_t y) {
            if (x < 0 || y < 0 || x >= img_w || y >= img_h) return;
            const uint8_t* p = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes) +
                               static_cast<size_t>(x) * 4u;
            bs.push_back(p[0]);
            gs.push_back(p[1]);
            rs.push_back(p[2]);
        };

        // Sample 2px perimeter ring just outside the text bounding box to avoid ink pixels.
        const int32_t x0 = std::clamp(box.x - 2, 0, img_w - 1);
        const int32_t x1 = std::clamp(box.Right() + 1, 0, img_w - 1);
        const int32_t y0 = std::clamp(box.y - 2, 0, img_h - 1);
        const int32_t y1 = std::clamp(box.Bottom() + 1, 0, img_h - 1);
        const int32_t step_x = std::max(1, (x1 - x0) / 24);
        const int32_t step_y = std::max(1, (y1 - y0) / 12);

        for (int32_t x = x0; x <= x1; x += step_x) {
            sample_pt(x, y0);
            sample_pt(x, y1);
        }
        for (int32_t y = y0; y <= y1; y += step_y) {
            sample_pt(x0, y);
            sample_pt(x1, y);
        }

        if (!rs.empty()) {
            bg.r = MedianChannel(rs);
            bg.g = MedianChannel(gs);
            bg.b = MedianChannel(bs);
        }
    }

    const double lum = RelativeLuminance(bg);
    const StickyRgb fg = (lum > 0.35) ? StickyRgb{15, 23, 42} : StickyRgb{248, 250, 252};
    if (out_bg != nullptr) *out_bg = bg;
    if (out_fg != nullptr) *out_fg = fg;
}

StickyChromePlacement ComputeAnchoredStickyPlacement(
    const PhysicalRect& image_screen_rect,
    const PhysicalRect& work_area,
    int32_t frame_pad_px,
    int32_t min_window_width_px,
    int32_t toolbar_height_px,
    int32_t style_bar_height_px,
    bool toolbar_visible) noexcept {
    StickyChromePlacement out{};
    const int32_t pad = std::max<int32_t>(0, frame_pad_px);
    const int32_t img_w = std::max<int32_t>(1, image_screen_rect.width);
    const int32_t img_h = std::max<int32_t>(1, image_screen_rect.height);
    const int32_t tb_h = toolbar_visible ? std::max<int32_t>(0, toolbar_height_px) : 0;
    const int32_t st_h = toolbar_visible ? std::max<int32_t>(0, style_bar_height_px) : 0;
    const int32_t chrome_h = tb_h + st_h;

    const int32_t min_w = toolbar_visible ? std::max<int32_t>(16, min_window_width_px) : 16;
    const int32_t win_w = std::max(min_w, img_w + pad * 2);
    const int32_t win_h = std::max<int32_t>(16, img_h + pad * 2 + chrome_h);

    bool above = false;
    if (toolbar_visible && chrome_h > 0 && !work_area.IsEmpty()) {
        const int32_t space_below = work_area.Bottom() - (image_screen_rect.Bottom() + pad);
        const int32_t space_above = (image_screen_rect.y - pad) - work_area.y;
        if (space_below < chrome_h && space_above > space_below) {
            above = true;
        }
    }

    const int32_t avail_w = std::max<int32_t>(1, win_w - pad * 2);
    const int32_t img_off_x = pad + (avail_w - img_w) / 2;
    const int32_t img_off_y = above ? (pad + chrome_h) : pad;

    PhysicalRect bounds{
        image_screen_rect.x - img_off_x,
        image_screen_rect.y - img_off_y,
        win_w,
        win_h};

    if (!work_area.IsEmpty()) {
        if (bounds.width <= work_area.width) {
            if (bounds.x < work_area.x) {
                bounds.x = work_area.x;
            } else if (bounds.Right() > work_area.Right()) {
                bounds.x = work_area.Right() - bounds.width;
            }
        }
        if (bounds.height <= work_area.height) {
            if (bounds.y < work_area.y) {
                bounds.y = work_area.y;
            } else if (bounds.Bottom() > work_area.Bottom()) {
                bounds.y = work_area.Bottom() - bounds.height;
            }
        }
    }

    out.window_bounds = bounds;
    out.image_offset_x = img_off_x;
    out.image_offset_y = img_off_y;
    out.toolbar_above = above;
    return out;
}

}  // namespace livepin
