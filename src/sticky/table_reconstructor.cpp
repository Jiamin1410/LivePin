#include "livepin/core/table_reconstructor.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace livepin {
namespace {

struct TextItem {
    std::string text;
    PhysicalRect bounds;
};

struct Interval1D {
    int32_t start = 0;
    int32_t end = 0;
    int32_t center() const noexcept { return (start + end) / 2; }
};

int PixelLuma(const uint8_t* p) noexcept {
    return (static_cast<int>(p[2]) * 77 + static_cast<int>(p[1]) * 150 + static_cast<int>(p[0]) * 29) >> 8;
}

// Detects prominent horizontal and vertical grid lines from a bordered table image.
void DetectGridLines(
    const uint8_t* bgra,
    int32_t w,
    int32_t h,
    int32_t stride,
    std::vector<int32_t>& out_hlines,
    std::vector<int32_t>& out_vlines) {
    out_hlines.clear();
    out_vlines.clear();
    if (bgra == nullptr || w < 24 || h < 24 || stride < w * 4) {
        return;
    }

    // Horizontal lines: rows with a long continuous run of uniform-luma edge pixels differing from neighbors.
    const int32_t min_h_run = std::max(24, w * 45 / 100);
    std::vector<int32_t> raw_h;
    for (int32_t y = 1; y < h - 1; ++y) {
        const uint8_t* cur = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
        const uint8_t* up = bgra + static_cast<size_t>(y - 1) * static_cast<size_t>(stride);
        const uint8_t* dn = bgra + static_cast<size_t>(y + 1) * static_cast<size_t>(stride);
        int32_t match_cnt = 0;
        for (int32_t x = 0; x < w; ++x) {
            const int lc = PixelLuma(cur + x * 4);
            const int diff = std::max(std::abs(lc - PixelLuma(up + x * 4)), std::abs(lc - PixelLuma(dn + x * 4)));
            if (diff >= 18) {
                match_cnt++;
            }
        }
        if (match_cnt >= min_h_run) {
            raw_h.push_back(y);
        }
    }

    // Vertical lines: columns with enough edge pixels differing from left/right neighbors (crossing-tolerant).
    const int32_t min_v_run = std::max(24, h * 45 / 100);
    std::vector<int32_t> raw_v;
    for (int32_t x = 1; x < w - 1; ++x) {
        int32_t match_cnt = 0;
        for (int32_t y = 0; y < h; ++y) {
            const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
            const int lc = PixelLuma(row + x * 4);
            const int diff = std::max(
                std::abs(lc - PixelLuma(row + (x - 1) * 4)),
                std::abs(lc - PixelLuma(row + (x + 1) * 4)));
            if (diff >= 18) {
                match_cnt++;
            }
        }
        if (match_cnt >= min_v_run) {
            raw_v.push_back(x);
        }
    }

    auto collapse_adjacent = [](const std::vector<int32_t>& raw, std::vector<int32_t>& dst) {
        for (size_t i = 0; i < raw.size();) {
            size_t j = i + 1;
            int64_t sum = raw[i];
            while (j < raw.size() && raw[j] - raw[j - 1] <= 4) {
                sum += raw[j];
                j++;
            }
            dst.push_back(static_cast<int32_t>(sum / static_cast<int64_t>(j - i)));
            i = j;
        }
    };
    collapse_adjacent(raw_h, out_hlines);
    collapse_adjacent(raw_v, out_vlines);
}

// Splits wide OCR lines into cell-level text chunks whenever a horizontal gap > 1.4 * line_height appears.
std::vector<TextItem> ExtractCellItems(const OcrDocument& doc) {
    std::vector<TextItem> items;
    for (const auto& line : doc.lines) {
        if (line.text.empty()) continue;
        if (line.words.size() <= 1) {
            items.push_back(TextItem{line.text, line.bounds});
            continue;
        }

        const int32_t gap_thresh = std::max<int32_t>(12, static_cast<int32_t>(line.bounds.height * 1.2f));
        TextItem cur{line.words[0].text, line.words[0].bounds};
        for (size_t i = 1; i < line.words.size(); ++i) {
            const auto& w = line.words[i];
            const int32_t gap = w.bounds.x - cur.bounds.Right();
            if (gap > gap_thresh) {
                items.push_back(std::move(cur));
                cur = TextItem{w.text, w.bounds};
            } else {
                if (!cur.text.empty() && !w.text.empty()) {
                    const unsigned char last = static_cast<unsigned char>(cur.text.back());
                    const unsigned char first = static_cast<unsigned char>(w.text.front());
                    if (last < 0x80u && first < 0x80u) {
                        cur.text.push_back(' ');
                    }
                }
                cur.text += w.text;
                cur.bounds = UnionRects(cur.bounds, w.bounds);
            }
        }
        items.push_back(std::move(cur));
    }
    return items;
}

std::vector<Interval1D> ClusterRowBands(const std::vector<TextItem>& items) {
    std::vector<Interval1D> spans;
    spans.reserve(items.size());
    for (const auto& it : items) {
        spans.push_back(Interval1D{it.bounds.y, it.bounds.Bottom()});
    }
    std::sort(spans.begin(), spans.end(), [](const Interval1D& a, const Interval1D& b) {
        return a.start < b.start;
    });

    std::vector<Interval1D> rows;
    for (const auto& s : spans) {
        if (rows.empty()) {
            rows.push_back(s);
            continue;
        }
        auto& last = rows.back();
        const int32_t overlap = std::min(last.end, s.end) - std::max(last.start, s.start);
        const int32_t min_h = std::max(1, std::min(last.end - last.start, s.end - s.start));
        if (overlap >= min_h * 4 / 10) {
            last.start = std::min(last.start, s.start);
            last.end = std::max(last.end, s.end);
        } else {
            rows.push_back(s);
        }
    }
    return rows;
}

std::vector<Interval1D> ClusterColBands(const std::vector<TextItem>& items, int32_t median_h) {
    // Cluster X-intervals of single-column items (skip abnormally wide banner items initially).
    std::vector<int32_t> widths;
    widths.reserve(items.size());
    for (const auto& it : items) widths.push_back(it.bounds.width);
    std::nth_element(widths.begin(), widths.begin() + static_cast<std::ptrdiff_t>(widths.size() / 2u), widths.end());
    const int32_t med_w = std::max(16, widths[widths.size() / 2u]);

    std::vector<Interval1D> spans;
    spans.reserve(items.size());
    for (const auto& it : items) {
        if (it.bounds.width <= med_w * 3) {
            spans.push_back(Interval1D{it.bounds.x, it.bounds.Right()});
        }
    }
    if (spans.empty()) {
        for (const auto& it : items) {
            spans.push_back(Interval1D{it.bounds.x, it.bounds.Right()});
        }
    }
    std::sort(spans.begin(), spans.end(), [](const Interval1D& a, const Interval1D& b) {
        return a.start < b.start;
    });

    const int32_t merge_tol = std::max(4, median_h / 4);
    std::vector<Interval1D> cols;
    for (const auto& s : spans) {
        if (cols.empty()) {
            cols.push_back(s);
            continue;
        }
        auto& last = cols.back();
        if (s.start <= last.end + merge_tol) {
            last.end = std::max(last.end, s.end);
        } else {
            cols.push_back(s);
        }
    }
    return cols;
}

int32_t FindNearestBand(const std::vector<Interval1D>& bands, int32_t pos_start, int32_t pos_end) noexcept {
    const int32_t center = (pos_start + pos_end) / 2;
    int32_t best = 0;
    int32_t best_score = -1000000000;
    for (size_t i = 0; i < bands.size(); ++i) {
        const int32_t overlap = std::min(bands[i].end, pos_end) - std::max(bands[i].start, pos_start);
        const int32_t dist = std::abs(bands[i].center() - center);
        const int32_t score = (overlap > 0) ? (100000 + overlap) : (-dist);
        if (score > best_score) {
            best_score = score;
            best = static_cast<int32_t>(i);
        }
    }
    return best;
}

std::string EscapeHtml(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\n': out += "<br/>"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string EscapeMarkdownCell(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '|') {
            out += "\\|";
        } else if (c == '\n' || c == '\r') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace

TableGrid ReconstructTableFromOcr(
    const OcrDocument& doc,
    const uint8_t* bgra,
    int32_t img_w,
    int32_t img_h,
    int32_t stride_bytes) {
    TableGrid grid{};
    const auto items = ExtractCellItems(doc);
    if (items.empty()) {
        return grid;
    }

    std::vector<int32_t> hlines, vlines;
    DetectGridLines(bgra, img_w, img_h, stride_bytes, hlines, vlines);

    std::vector<Interval1D> row_bands;
    std::vector<Interval1D> col_bands;

    if (hlines.size() >= 3 && vlines.size() >= 3) {
        grid.detected_grid_lines = true;
        for (size_t r = 0; r + 1 < hlines.size(); ++r) {
            if (hlines[r + 1] - hlines[r] >= 8) {
                row_bands.push_back(Interval1D{hlines[r], hlines[r + 1]});
            }
        }
        for (size_t c = 0; c + 1 < vlines.size(); ++c) {
            if (vlines[c + 1] - vlines[c] >= 8) {
                col_bands.push_back(Interval1D{vlines[c], vlines[c + 1]});
            }
        }
    }

    if (row_bands.empty() || col_bands.empty()) {
        grid.detected_grid_lines = false;
        std::vector<int32_t> heights;
        heights.reserve(items.size());
        for (const auto& it : items) heights.push_back(it.bounds.height);
        std::nth_element(heights.begin(), heights.begin() + static_cast<std::ptrdiff_t>(heights.size() / 2u), heights.end());
        const int32_t med_h = std::max(8, heights[heights.size() / 2u]);

        row_bands = ClusterRowBands(items);
        col_bands = ClusterColBands(items, med_h);
    }

    grid.row_count = static_cast<int32_t>(row_bands.size());
    grid.col_count = static_cast<int32_t>(col_bands.size());
    grid.rows.assign(
        static_cast<size_t>(grid.row_count),
        std::vector<TableCell>(static_cast<size_t>(grid.col_count)));

    // Sort items top-to-bottom, left-to-right so multi-chunk cells concatenate cleanly.
    std::vector<TextItem> ordered = items;
    std::sort(ordered.begin(), ordered.end(), [](const TextItem& a, const TextItem& b) {
        if (std::abs(a.bounds.y - b.bounds.y) <= 4) return a.bounds.x < b.bounds.x;
        return a.bounds.y < b.bounds.y;
    });

    for (const auto& it : ordered) {
        const int32_t r = FindNearestBand(row_bands, it.bounds.y, it.bounds.Bottom());
        const int32_t c_start = FindNearestBand(col_bands, it.bounds.x, it.bounds.x + std::min(it.bounds.width, 8));
        const int32_t c_end = FindNearestBand(col_bands, it.bounds.Right() - std::min(it.bounds.width, 8), it.bounds.Right());

        int32_t target_c = FindNearestBand(col_bands, it.bounds.x, it.bounds.Right());
        int32_t span = 1;
        if (c_end > c_start) {
            // Item genuinely spans multiple columns if it covers > 50% of both boundary columns.
            const int32_t cov_end = std::min(it.bounds.Right(), col_bands[static_cast<size_t>(c_end)].end) -
                                    std::max(it.bounds.x, col_bands[static_cast<size_t>(c_end)].start);
            const int32_t end_w = std::max(1, col_bands[static_cast<size_t>(c_end)].end -
                                              col_bands[static_cast<size_t>(c_end)].start);
            if (cov_end * 2 >= end_w) {
                target_c = c_start;
                span = c_end - c_start + 1;
            }
        }

        auto& cell = grid.rows[static_cast<size_t>(r)][static_cast<size_t>(target_c)];
        if (!cell.text.empty()) cell.text.push_back(' ');
        cell.text += it.text;
        if (span > cell.col_span) {
            cell.col_span = span;
            for (int32_t k = 1; k < span && target_c + k < grid.col_count; ++k) {
                grid.rows[static_cast<size_t>(r)][static_cast<size_t>(target_c + k)].covered_by_span = true;
            }
        }
    }

    return grid;
}

std::string FormatTableAsTsv(const TableGrid& grid) {
    if (grid.Empty()) return {};
    std::string out;
    for (int32_t r = 0; r < grid.row_count; ++r) {
        if (r > 0) out += "\r\n";
        for (int32_t c = 0; c < grid.col_count; ++c) {
            if (c > 0) out.push_back('\t');
            const auto& cell = grid.rows[static_cast<size_t>(r)][static_cast<size_t>(c)];
            if (cell.covered_by_span) continue;
            for (char ch : cell.text) {
                out.push_back((ch == '\t' || ch == '\r' || ch == '\n') ? ' ' : ch);
            }
        }
    }
    return out;
}

std::string FormatTableAsHtml(const TableGrid& grid) {
    if (grid.Empty()) return {};
    std::string out = "<table>";
    for (int32_t r = 0; r < grid.row_count; ++r) {
        out += "<tr>";
        for (int32_t c = 0; c < grid.col_count; ++c) {
            const auto& cell = grid.rows[static_cast<size_t>(r)][static_cast<size_t>(c)];
            if (cell.covered_by_span) continue;
            out += "<td";
            if (cell.col_span > 1) {
                out += " colspan=\"";
                out += std::to_string(cell.col_span);
                out += "\"";
            }
            out += ">";
            out += EscapeHtml(cell.text);
            out += "</td>";
        }
        out += "</tr>";
    }
    out += "</table>";
    return out;
}

std::string FormatTableAsMarkdown(const TableGrid& grid) {
    if (grid.Empty()) return {};
    std::string out;
    for (int32_t r = 0; r < grid.row_count; ++r) {
        out += "|";
        for (int32_t c = 0; c < grid.col_count; ++c) {
            out += " ";
            const auto& cell = grid.rows[static_cast<size_t>(r)][static_cast<size_t>(c)];
            if (!cell.covered_by_span) {
                out += EscapeMarkdownCell(cell.text);
            }
            out += " |";
        }
        out.push_back('\n');
        if (r == 0) {
            out += "|";
            for (int32_t c = 0; c < grid.col_count; ++c) {
                out += " --- |";
            }
            out.push_back('\n');
        }
    }
    return out;
}

}  // namespace livepin
