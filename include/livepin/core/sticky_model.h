#ifndef LIVEPIN_CORE_STICKY_MODEL_H_
#define LIVEPIN_CORE_STICKY_MODEL_H_

#include <cstdint>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"

namespace livepin {

struct StickyRgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct OcrWord {
    std::string text;      // UTF-8 word / character token
    PhysicalRect bounds;   // Image-space pixels relative to sticky bitmap origin (0,0)
};

struct OcrLine {
    std::string text;            // Full UTF-8 line text
    PhysicalRect bounds;         // Bounding box enclosing all words in this line
    std::vector<OcrWord> words;  // Ordered left-to-right; may be synthesized if engine gives line-only
    float confidence = 1.0f;
};

struct OcrDocument {
    int32_t image_width = 0;
    int32_t image_height = 0;
    std::string engine_name;     // "PP-OCRv4 (ONNX)" or "Windows Offline OCR"
    double elapsed_ms = 0.0;
    std::vector<OcrLine> lines;  // Sorted in natural reading order (top-to-bottom, left-to-right)

    bool Empty() const noexcept { return lines.empty(); }
};

struct TextCaret {
    int32_t line_index = -1;
    int32_t char_index = 0;  // UTF-8 codepoint offset within line.text [0..codepoint_count]

    bool IsValid() const noexcept { return line_index >= 0; }
    bool operator==(const TextCaret& o) const noexcept {
        return line_index == o.line_index && char_index == o.char_index;
    }
    bool operator!=(const TextCaret& o) const noexcept { return !(*this == o); }
};

struct TextSelection {
    TextCaret anchor;
    TextCaret focus;

    bool IsEmpty() const noexcept { return !anchor.IsValid() || !focus.IsValid() || anchor == focus; }
    void Clear() noexcept {
        anchor = TextCaret{};
        focus = TextCaret{};
    }
};

struct TranslationParagraph {
    PhysicalRect bounds;
    std::string source_text;
    std::string translated_text;
    StickyRgb bg_color{248, 250, 252};
    StickyRgb fg_color{15, 23, 42};
};

struct StickyChromePlacement {
    PhysicalRect window_bounds;
    int32_t image_offset_x = 0;  // Client X offset where the screenshot image begins
    int32_t image_offset_y = 0;  // Client Y offset where the screenshot image begins
    bool toolbar_above = false;  // True when toolbar flips above image near bottom screen edge
};

// Computes anchored sticky window screen bounds so expanding/collapsing the hover toolbar
// keeps the pinned screenshot image stationary on screen without jumping.
StickyChromePlacement ComputeAnchoredStickyPlacement(
    const PhysicalRect& image_screen_rect,
    const PhysicalRect& work_area,
    int32_t frame_pad_px,
    int32_t min_window_width_px,
    int32_t toolbar_height_px,
    int32_t style_bar_height_px,
    bool toolbar_visible) noexcept;

// Sorts OCR lines into reading order and ensures every line has word-level spans.
void NormalizeOcrDocument(OcrDocument& doc);

// Hit-tests an image-space point against OCR lines; returns invalid caret if outside all lines.
TextCaret HitTestOcrCaret(const OcrDocument& doc, float img_x, float img_y, bool snap_nearest = false) noexcept;

// Returns true if image-space point hovers over any OCR text box (for I-Beam cursor).
bool IsPointOverOcrText(const OcrDocument& doc, float img_x, float img_y) noexcept;

// Computes image-space highlight rectangles for the active text selection.
std::vector<PhysicalRect> ComputeSelectionHighlightRects(
    const OcrDocument& doc,
    const TextSelection& selection);

// Extracts selected UTF-8 text (intelligently joining lines with space/empty/newline).
std::string ExtractSelectedText(const OcrDocument& doc, const TextSelection& selection);

// Smartly merges OCR lines into readable paragraphs (eliminates hard line-breaks inside sentences).
std::vector<TranslationParagraph> MergeOcrLinesToParagraphs(const OcrDocument& doc);

// Formats full OCR document text with smart paragraph merging.
std::string FormatSmartFullText(const OcrDocument& doc);

// Samples median border-ring background color from top-down BGRA image and picks a high-contrast text color.
void SampleBoxBackgroundAndForeground(
    const uint8_t* bgra,
    int32_t img_w,
    int32_t img_h,
    int32_t stride_bytes,
    const PhysicalRect& box,
    StickyRgb* out_bg,
    StickyRgb* out_fg) noexcept;

}  // namespace livepin

#endif  // LIVEPIN_CORE_STICKY_MODEL_H_
