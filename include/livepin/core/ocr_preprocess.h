#ifndef LIVEPIN_CORE_OCR_PREPROCESS_H_
#define LIVEPIN_CORE_OCR_PREPROCESS_H_

#include <cstdint>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/sticky_model.h"

namespace livepin {

struct OcrPreprocessResult {
    std::vector<uint8_t> bgra;  // Top-down BGRA ready for OCR engine (alpha = 255)
    int32_t width = 0;
    int32_t height = 0;
    double scale = 1.0;         // Upscale factor applied to original image
    int32_t pad_x = 0;          // Left/right border padding in upscaled pixels
    int32_t pad_y = 0;          // Top/bottom border padding in upscaled pixels
    bool inverted = false;      // True if dark-mode luminance inversion was applied
};

// Preprocesses a desktop screenshot (top-down BGRA) to maximize offline OCR accuracy:
// 1. ClearType-neutral luminance extraction with automatic dark-mode inversion
// 2. Gentle percentile contrast stretching for low-contrast / colored UI backgrounds
// 3. Adaptive Catmull-Rom bicubic upscaling (up to 3x for small UI text)
// 4. Mild 3x3 unsharp masking for stroke crispness
// 5. Uniform bright border padding so edge-touching text is never dropped
OcrPreprocessResult PreprocessImageForOcr(
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes);

// Maps a bounding rectangle from preprocessed OCR coordinates back to original image pixels.
PhysicalRect MapPreprocessedRectToOriginal(
    float proc_x,
    float proc_y,
    float proc_w,
    float proc_h,
    const OcrPreprocessResult& meta,
    int32_t orig_w,
    int32_t orig_h) noexcept;

// Returns true if a primary CJK OCR document contains ASCII/code/numeric segments that benefit
// from consulting a secondary English (en-US) OCR pass on the same bitmap.
bool ShouldConsultEnglishOcr(const OcrDocument& primary_doc) noexcept;

// Fuses primary (e.g. zh-Hans-CN) and secondary (en-US) OCR results line-by-line:
// preserves all genuine Chinese lines while upgrading English/code/numeric lines to clean ASCII.
void FuseDualLanguageOcrDocuments(OcrDocument& primary_doc, const OcrDocument& en_doc);

}  // namespace livepin

#endif  // LIVEPIN_CORE_OCR_PREPROCESS_H_
