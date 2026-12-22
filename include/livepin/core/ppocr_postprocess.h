#ifndef LIVEPIN_CORE_PPOCR_POSTPROCESS_H_
#define LIVEPIN_CORE_PPOCR_POSTPROCESS_H_

#include <cstdint>
#include <string>
#include <vector>

#include "livepin/core/dpi_geometry.h"
#include "livepin/core/sticky_model.h"

namespace livepin {

struct PpOcrDetInput {
    std::vector<float> tensor_chw;  // [1, 3, tensor_h, tensor_w] normalized BGR CHW
    int32_t tensor_w = 0;           // Multiple of 32
    int32_t tensor_h = 0;           // Multiple of 32
    int32_t scaled_w = 0;           // Valid image width inside tensor (before right 32-pad)
    int32_t scaled_h = 0;           // Valid image height inside tensor (before bottom 32-pad)
    double scale = 1.0;             // Resize factor from padded original -> scaled
    int32_t border_pad = 0;         // Uniform border padding added around original image (orig px)
};

struct PpOcrRecInput {
    std::vector<float> tensor_chw;  // [1, 3, 48, tensor_w] normalized [-1, +1] BGR CHW
    int32_t tensor_w = 0;
    int32_t tensor_h = 48;
    PhysicalRect crop_bounds;       // Exact original-image rect corresponding to this crop
};

struct PpOcrDecodeResult {
    std::string text;
    std::vector<OcrWord> words;
    float confidence = 0.0f;
};

// Loads ppocr_keys_v1.txt in binary-safe UTF-8 mode (avoids Win32 text-mode 0x1A truncation).
// Returns dict with index 0 = "" (CTC blank), 1..N = file lines, N+1 = " " (space).
std::vector<std::string> ParsePpOcrDictionaryBytes(const std::string& raw_bytes);

// Builds DBNet detection tensor [1, 3, H, W] (multiples of 32) from top-down BGRA screenshot.
PpOcrDetInput PreparePpOcrDetInput(
    const uint8_t* bgra,
    int32_t orig_w,
    int32_t orig_h,
    int32_t stride_bytes,
    int32_t max_side_len = 1280);

// Extracts reading-order text line boxes in original image coordinates from DBNet probability map.
std::vector<PhysicalRect> ExtractPpOcrDetBoxes(
    const float* prob_map,
    const PpOcrDetInput& meta,
    int32_t orig_w,
    int32_t orig_h,
    float pixel_thresh = 0.30f,
    float box_thresh = 0.50f,
    float unclip_ratio = 1.60f);

// Crops a detected text line from original BGRA image and builds SVTR_LCNet tensor [1, 3, 48, W].
PpOcrRecInput PreparePpOcrRecInput(
    const uint8_t* bgra,
    int32_t orig_w,
    int32_t orig_h,
    int32_t stride_bytes,
    const PhysicalRect& box,
    int32_t max_rec_width = 1600);

// Greedy CTC decoder with timestep-proportional character/word bounding boxes.
PpOcrDecodeResult DecodePpOcrCtcGreedy(
    const float* logits,
    int32_t timesteps,
    int32_t num_classes,
    const std::vector<std::string>& dict,
    const PhysicalRect& line_box);

}  // namespace livepin

#endif  // LIVEPIN_CORE_PPOCR_POSTPROCESS_H_
