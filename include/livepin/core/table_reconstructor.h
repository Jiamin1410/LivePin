#ifndef LIVEPIN_CORE_TABLE_RECONSTRUCTOR_H_
#define LIVEPIN_CORE_TABLE_RECONSTRUCTOR_H_

#include <cstdint>
#include <string>
#include <vector>

#include "livepin/core/sticky_model.h"

namespace livepin {

struct TableCell {
    std::string text;
    int32_t col_span = 1;
    bool covered_by_span = false;
};

struct TableGrid {
    int32_t row_count = 0;
    int32_t col_count = 0;
    bool detected_grid_lines = false;
    std::vector<std::vector<TableCell>> rows;  // [row_count][col_count]

    bool Empty() const noexcept { return row_count <= 0 || col_count <= 0 || rows.empty(); }
};

// Reconstructs a 2D table from OCR lines/words, optionally leveraging visible grid lines
// in the source top-down BGRA image (pass nullptr for pure borderless OCR reconstruction).
TableGrid ReconstructTableFromOcr(
    const OcrDocument& doc,
    const uint8_t* bgra = nullptr,
    int32_t img_w = 0,
    int32_t img_h = 0,
    int32_t stride_bytes = 0);

// Tab-separated plain text (CF_UNICODETEXT) for Excel / WPS / Feishu Sheets.
std::string FormatTableAsTsv(const TableGrid& grid);

// HTML <table> fragment (wrapped via BuildCfHtmlPayload for CF_HTML Excel/Feishu paste).
std::string FormatTableAsHtml(const TableGrid& grid);

// Standard GitHub-Flavored Markdown table (| Col1 | Col2 |).
std::string FormatTableAsMarkdown(const TableGrid& grid);

}  // namespace livepin

#endif  // LIVEPIN_CORE_TABLE_RECONSTRUCTOR_H_
