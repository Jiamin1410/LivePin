#include "livepin/core/ppocr_postprocess.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <queue>

namespace livepin {
namespace {

inline int32_t RoundUp32(int32_t v) noexcept {
    return std::max<int32_t>(32, ((v + 31) / 32) * 32);
}

void SampleBorderMedianBgr(
    const uint8_t* bgra,
    int32_t w,
    int32_t h,
    int32_t stride,
    uint8_t out_bgr[3]) noexcept {
    std::vector<uint8_t> ch[3];
    const size_t approx = static_cast<size_t>(w) * 2u + static_cast<size_t>(h) * 2u;
    for (int c = 0; c < 3; ++c) ch[c].reserve(approx);
    auto push_px = [&](int32_t x, int32_t y) {
        const uint8_t* p = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x) * 4u;
        ch[0].push_back(p[0]);
        ch[1].push_back(p[1]);
        ch[2].push_back(p[2]);
    };
    for (int32_t x = 0; x < w; ++x) {
        push_px(x, 0);
        if (h > 1) push_px(x, h - 1);
    }
    for (int32_t y = 1; y < h - 1; ++y) {
        push_px(0, y);
        if (w > 1) push_px(w - 1, y);
    }
    for (int c = 0; c < 3; ++c) {
        if (ch[c].empty()) {
            out_bgr[c] = 255u;
        } else {
            const size_t mid = ch[c].size() / 2u;
            std::nth_element(ch[c].begin(), ch[c].begin() + static_cast<std::ptrdiff_t>(mid), ch[c].end());
            out_bgr[c] = ch[c][mid];
        }
    }
}

void SampleBilinearBgr(
    const uint8_t* bgra,
    int32_t w,
    int32_t h,
    int32_t stride,
    float fx,
    float fy,
    const uint8_t pad_bgr[3],
    float out_bgr[3]) noexcept {
    if (fx < 0.0f || fy < 0.0f || fx > static_cast<float>(w - 1) || fy > static_cast<float>(h - 1)) {
        if (fx <= -0.5f || fy <= -0.5f || fx >= static_cast<float>(w) - 0.5f || fy >= static_cast<float>(h) - 0.5f) {
            out_bgr[0] = static_cast<float>(pad_bgr[0]);
            out_bgr[1] = static_cast<float>(pad_bgr[1]);
            out_bgr[2] = static_cast<float>(pad_bgr[2]);
            return;
        }
    }
    const float cx = std::clamp(fx, 0.0f, static_cast<float>(std::max<int32_t>(0, w - 1)));
    const float cy = std::clamp(fy, 0.0f, static_cast<float>(std::max<int32_t>(0, h - 1)));
    const int32_t x0 = static_cast<int32_t>(std::floor(cx));
    const int32_t y0 = static_cast<int32_t>(std::floor(cy));
    const int32_t x1 = std::min(x0 + 1, w - 1);
    const int32_t y1 = std::min(y0 + 1, h - 1);
    const float dx = cx - static_cast<float>(x0);
    const float dy = cy - static_cast<float>(y0);

    const uint8_t* p00 = bgra + static_cast<size_t>(y0) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 4u;
    const uint8_t* p10 = bgra + static_cast<size_t>(y0) * static_cast<size_t>(stride) + static_cast<size_t>(x1) * 4u;
    const uint8_t* p01 = bgra + static_cast<size_t>(y1) * static_cast<size_t>(stride) + static_cast<size_t>(x0) * 4u;
    const uint8_t* p11 = bgra + static_cast<size_t>(y1) * static_cast<size_t>(stride) + static_cast<size_t>(x1) * 4u;

    const float w00 = (1.0f - dx) * (1.0f - dy);
    const float w10 = dx * (1.0f - dy);
    const float w01 = (1.0f - dx) * dy;
    const float w11 = dx * dy;
    for (int c = 0; c < 3; ++c) {
        out_bgr[c] = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
    }
}

bool IsAsciiSpaceToken(const std::string& tok) noexcept {
    return tok.size() == 1u && tok[0] == ' ';
}

}  // namespace

std::vector<std::string> ParsePpOcrDictionaryBytes(const std::string& raw_bytes) {
    std::vector<std::string> dict;
    dict.reserve(6700);
    dict.emplace_back("");  // index 0 = CTC blank

    size_t start = 0;
    const size_t n = raw_bytes.size();
    // Skip UTF-8 BOM if present
    if (n >= 3u &&
        static_cast<unsigned char>(raw_bytes[0]) == 0xEFu &&
        static_cast<unsigned char>(raw_bytes[1]) == 0xBBu &&
        static_cast<unsigned char>(raw_bytes[2]) == 0xBFu) {
        start = 3u;
    }

    while (start < n) {
        size_t end = raw_bytes.find('\n', start);
        if (end == std::string::npos) end = n;
        size_t len = end - start;
        if (len > 0 && raw_bytes[start + len - 1] == '\r') {
            --len;
        }
        if (len > 0) {
            dict.emplace_back(raw_bytes.data() + start, len);
        }
        start = (end < n) ? (end + 1u) : n;
    }
    dict.emplace_back(" ");  // trailing space class (PaddleOCR use_space_char=True)
    return dict;
}

PpOcrDetInput PreparePpOcrDetInput(
    const uint8_t* bgra,
    int32_t orig_w,
    int32_t orig_h,
    int32_t stride_bytes,
    int32_t max_side_len) {
    PpOcrDetInput out{};
    if (bgra == nullptr || orig_w <= 0 || orig_h <= 0 || stride_bytes < orig_w * 4) {
        return out;
    }

    // Add uniform border padding so edge-touching text lines are always cleanly detected by DBNet.
    out.border_pad = 16;
    const int32_t pad_w = orig_w + out.border_pad * 2;
    const int32_t pad_h = orig_h + out.border_pad * 2;
    const int32_t max_side = std::max(pad_w, pad_h);
    const int32_t min_side = std::min(orig_w, orig_h);

    double scale = 1.0;
    if (max_side > max_side_len) {
        scale = static_cast<double>(max_side_len) / static_cast<double>(max_side);
    } else if (min_side <= 64 && max_side <= 480) {
        // Gently upscale ultra-tiny 1-line strips so DBNet core response stays well above 0.5
        scale = 1.5;
    }
    out.scale = scale;
    out.scaled_w = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(pad_w) * scale)));
    out.scaled_h = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(pad_h) * scale)));
    out.tensor_w = RoundUp32(out.scaled_w);
    out.tensor_h = RoundUp32(out.scaled_h);

    uint8_t pad_bgr[3]{255u, 255u, 255u};
    SampleBorderMedianBgr(bgra, orig_w, orig_h, stride_bytes, pad_bgr);

    // PaddleOCR ch_PP-OCRv4_det normalization: BGR order, scale=1/255, mean=[0.485, 0.456, 0.406], std=[0.229, 0.224, 0.225]
    constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
    constexpr float kInvStd[3] = {1.0f / 0.229f, 1.0f / 0.224f, 1.0f / 0.225f};
    constexpr float kInv255 = 1.0f / 255.0f;

    const size_t plane = static_cast<size_t>(out.tensor_w) * static_cast<size_t>(out.tensor_h);
    out.tensor_chw.assign(plane * 3u, 0.0f);
    float norm_pad[3];
    for (int c = 0; c < 3; ++c) {
        norm_pad[c] = (static_cast<float>(pad_bgr[c]) * kInv255 - kMean[c]) * kInvStd[c];
        std::fill(out.tensor_chw.begin() + static_cast<std::ptrdiff_t>(plane * static_cast<size_t>(c)),
                  out.tensor_chw.begin() + static_cast<std::ptrdiff_t>(plane * static_cast<size_t>(c + 1)),
                  norm_pad[c]);
    }

    const float inv_scale = static_cast<float>(1.0 / scale);
    for (int32_t dy = 0; dy < out.scaled_h; ++dy) {
        const float src_y = (static_cast<float>(dy) + 0.5f) * inv_scale - 0.5f - static_cast<float>(out.border_pad);
        const size_t row_off = static_cast<size_t>(dy) * static_cast<size_t>(out.tensor_w);
        for (int32_t dx = 0; dx < out.scaled_w; ++dx) {
            const float src_x = (static_cast<float>(dx) + 0.5f) * inv_scale - 0.5f - static_cast<float>(out.border_pad);
            float bgr[3];
            SampleBilinearBgr(bgra, orig_w, orig_h, stride_bytes, src_x, src_y, pad_bgr, bgr);
            const size_t idx = row_off + static_cast<size_t>(dx);
            out.tensor_chw[idx] = (bgr[0] * kInv255 - kMean[0]) * kInvStd[0];
            out.tensor_chw[plane + idx] = (bgr[1] * kInv255 - kMean[1]) * kInvStd[1];
            out.tensor_chw[plane * 2u + idx] = (bgr[2] * kInv255 - kMean[2]) * kInvStd[2];
        }
    }
    return out;
}

std::vector<PhysicalRect> ExtractPpOcrDetBoxes(
    const float* prob_map,
    const PpOcrDetInput& meta,
    int32_t orig_w,
    int32_t orig_h,
    float pixel_thresh,
    float box_thresh,
    float unclip_ratio) {
    std::vector<PhysicalRect> boxes;
    if (prob_map == nullptr || meta.tensor_w <= 0 || meta.tensor_h <= 0 || orig_w <= 0 || orig_h <= 0) {
        return boxes;
    }

    const int32_t w = meta.scaled_w;
    const int32_t h = meta.scaled_h;
    const int32_t tw = meta.tensor_w;
    std::vector<uint8_t> visited(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);
    std::queue<int32_t> q;

    const double inv_scale = (meta.scale > 1e-6) ? (1.0 / meta.scale) : 1.0;

    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            const size_t v_idx = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            if (visited[v_idx] != 0u) continue;
            const float p = prob_map[static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)];
            if (p < pixel_thresh) continue;

            visited[v_idx] = 1u;
            q.push(y * w + x);

            int32_t min_x = x, max_x = x, min_y = y, max_y = y;
            int32_t count = 0;
            double prob_sum = 0.0;

            while (!q.empty()) {
                const int32_t cur = q.front();
                q.pop();
                const int32_t cy = cur / w;
                const int32_t cx = cur % w;
                min_x = std::min(min_x, cx);
                max_x = std::max(max_x, cx);
                min_y = std::min(min_y, cy);
                max_y = std::max(max_y, cy);
                ++count;
                prob_sum += static_cast<double>(prob_map[static_cast<size_t>(cy) * static_cast<size_t>(tw) + static_cast<size_t>(cx)]);

                static constexpr int32_t kDx[4] = {-1, 1, 0, 0};
                static constexpr int32_t kDy[4] = {0, 0, -1, 1};
                for (int d = 0; d < 4; ++d) {
                    const int32_t nx = cx + kDx[d];
                    const int32_t ny = cy + kDy[d];
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    const size_t n_idx = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                    if (visited[n_idx] != 0u) continue;
                    if (prob_map[static_cast<size_t>(ny) * static_cast<size_t>(tw) + static_cast<size_t>(nx)] >= pixel_thresh) {
                        visited[n_idx] = 1u;
                        q.push(ny * w + nx);
                    }
                }
            }

            const int32_t bw = max_x - min_x + 1;
            const int32_t bh = max_y - min_y + 1;
            if (count < 8 || bw < 3 || bh < 3) continue;

            // Evaluate mean probability over the component bounding box (matches PaddleOCR fast box_score)
            const double comp_mean = prob_sum / static_cast<double>(count);
            if (comp_mean < static_cast<double>(box_thresh)) continue;

            // DBNet polygon unclipping expansion: d = area * unclip_ratio / perimeter
            const double area = static_cast<double>(bw) * static_cast<double>(bh);
            const double perim = 2.0 * static_cast<double>(bw + bh);
            const double d = (perim > 1e-6) ? (area * static_cast<double>(unclip_ratio) / perim) : 0.0;
            const double expand_x = std::max(2.0, d * 1.10);
            const double expand_y = std::max(1.5, d * 0.92);

            const double ox0 = (static_cast<double>(min_x) - expand_x) * inv_scale - static_cast<double>(meta.border_pad);
            const double oy0 = (static_cast<double>(min_y) - expand_y) * inv_scale - static_cast<double>(meta.border_pad);
            const double ox1 = (static_cast<double>(max_x + 1) + expand_x) * inv_scale - static_cast<double>(meta.border_pad);
            const double oy1 = (static_cast<double>(max_y + 1) + expand_y) * inv_scale - static_cast<double>(meta.border_pad);

            const int32_t left = std::clamp(static_cast<int32_t>(std::floor(ox0)), 0, std::max<int32_t>(0, orig_w - 1));
            const int32_t top = std::clamp(static_cast<int32_t>(std::floor(oy0)), 0, std::max<int32_t>(0, orig_h - 1));
            const int32_t right = std::clamp(static_cast<int32_t>(std::ceil(ox1)), left + 1, orig_w);
            const int32_t bottom = std::clamp(static_cast<int32_t>(std::ceil(oy1)), top + 1, orig_h);
            if (right - left >= 4 && bottom - top >= 5) {
                boxes.push_back(PhysicalRect{left, top, right - left, bottom - top});
            }
        }
    }

    // Sort detected boxes in natural reading order (row bands then left-to-right).
    std::sort(boxes.begin(), boxes.end(), [](const PhysicalRect& a, const PhysicalRect& b) {
        const int32_t ov = std::min(a.Bottom(), b.Bottom()) - std::max(a.y, b.y);
        const int32_t mh = std::max(1, std::min(a.height, b.height));
        if (ov * 2 >= mh) return a.x < b.x;
        return a.y < b.y;
    });
    return boxes;
}

PpOcrRecInput PreparePpOcrRecInput(
    const uint8_t* bgra,
    int32_t orig_w,
    int32_t orig_h,
    int32_t stride_bytes,
    const PhysicalRect& box,
    int32_t max_rec_width) {
    PpOcrRecInput out{};
    if (bgra == nullptr || orig_w <= 0 || orig_h <= 0 || box.IsEmpty()) {
        return out;
    }

    const int32_t x0 = std::clamp(box.x, 0, orig_w - 1);
    const int32_t y0 = std::clamp(box.y, 0, orig_h - 1);
    const int32_t x1 = std::clamp(box.Right(), x0 + 1, orig_w);
    const int32_t y1 = std::clamp(box.Bottom(), y0 + 1, orig_h);
    const int32_t cw = x1 - x0;
    const int32_t ch = y1 - y0;
    out.crop_bounds = PhysicalRect{x0, y0, cw, ch};
    out.tensor_h = 48;

    const int32_t scaled_w = std::clamp(
        static_cast<int32_t>(std::ceil(48.0 * static_cast<double>(cw) / static_cast<double>(ch))),
        48,
        std::max<int32_t>(48, max_rec_width));
    // Pad width slightly to multiple of 4 for SIMD-friendly ONNX Runtime convolution kernels
    out.tensor_w = ((scaled_w + 3) / 4) * 4;

    const size_t plane = static_cast<size_t>(out.tensor_w) * 48u;
    out.tensor_chw.assign(plane * 3u, 0.0f);  // 0.0f = mid-gray right padding per PaddleOCR

    uint8_t pad_bgr[3]{255u, 255u, 255u};
    const float sx_ratio = static_cast<float>(cw) / static_cast<float>(scaled_w);
    const float sy_ratio = static_cast<float>(ch) / 48.0f;

    for (int32_t dy = 0; dy < 48; ++dy) {
        const float fy = static_cast<float>(y0) + (static_cast<float>(dy) + 0.5f) * sy_ratio - 0.5f;
        const size_t row_off = static_cast<size_t>(dy) * static_cast<size_t>(out.tensor_w);
        for (int32_t dx = 0; dx < scaled_w; ++dx) {
            const float fx = static_cast<float>(x0) + (static_cast<float>(dx) + 0.5f) * sx_ratio - 0.5f;
            float bgr[3];
            SampleBilinearBgr(bgra, orig_w, orig_h, stride_bytes, fx, fy, pad_bgr, bgr);
            const size_t idx = row_off + static_cast<size_t>(dx);
            // SVTR_LCNet normalization: (v / 255.0 - 0.5) / 0.5  ==  v / 127.5 - 1.0
            out.tensor_chw[idx] = bgr[0] * (1.0f / 127.5f) - 1.0f;
            out.tensor_chw[plane + idx] = bgr[1] * (1.0f / 127.5f) - 1.0f;
            out.tensor_chw[plane * 2u + idx] = bgr[2] * (1.0f / 127.5f) - 1.0f;
        }
    }
    return out;
}

PpOcrDecodeResult DecodePpOcrCtcGreedy(
    const float* logits,
    int32_t timesteps,
    int32_t num_classes,
    const std::vector<std::string>& dict,
    const PhysicalRect& line_box) {
    PpOcrDecodeResult res{};
    if (logits == nullptr || timesteps <= 0 || num_classes <= 1 || dict.empty()) {
        return res;
    }

    struct TokenSpan {
        std::string text;
        int32_t t_start = 0;
        int32_t t_end = 0;
    };
    std::vector<TokenSpan> tokens;

    int32_t prev_idx = 0;
    double conf_sum = 0.0;
    int32_t conf_cnt = 0;

    for (int32_t t = 0; t < timesteps; ++t) {
        const float* row = logits + static_cast<size_t>(t) * static_cast<size_t>(num_classes);
        int32_t best_idx = 0;
        float best_val = row[0];
        for (int32_t c = 1; c < num_classes; ++c) {
            if (row[c] > best_val) {
                best_val = row[c];
                best_idx = c;
            }
        }
        if (best_idx > 0 && best_idx != prev_idx && static_cast<size_t>(best_idx) < dict.size()) {
            const std::string& tok = dict[static_cast<size_t>(best_idx)];
            if (!tok.empty()) {
                tokens.push_back(TokenSpan{tok, t, t + 1});
                // PP-OCRv4 ONNX rec outputs post-softmax probabilities in [0, 1]; clamp safely.
                conf_sum += static_cast<double>(std::clamp(best_val, 0.0f, 1.0f));
                ++conf_cnt;
            }
        } else if (best_idx > 0 && best_idx == prev_idx && !tokens.empty()) {
            tokens.back().t_end = t + 1;
        }
        prev_idx = best_idx;
    }

    // Trim leading/trailing spaces
    while (!tokens.empty() && IsAsciiSpaceToken(tokens.front().text)) tokens.erase(tokens.begin());
    while (!tokens.empty() && IsAsciiSpaceToken(tokens.back().text)) tokens.pop_back();

    if (tokens.empty()) {
        return res;
    }
    res.confidence = (conf_cnt > 0) ? static_cast<float>(conf_sum / static_cast<double>(conf_cnt)) : 0.0f;

    // Assemble full line text and group non-space runs into OcrWords with timestep-mapped X bounds.
    const double t_scale = static_cast<double>(std::max<int32_t>(1, line_box.width)) / static_cast<double>(timesteps);
    std::string cur_word;
    int32_t cur_t0 = -1;
    int32_t cur_t1 = -1;

    auto flush_word = [&]() {
        if (cur_word.empty()) return;
        const int32_t wx0 = line_box.x + static_cast<int32_t>(std::floor(static_cast<double>(cur_t0) * t_scale));
        const int32_t wx1 = line_box.x + static_cast<int32_t>(std::ceil(static_cast<double>(cur_t1) * t_scale));
        const int32_t cx0 = std::clamp(wx0, line_box.x, std::max(line_box.x, line_box.Right() - 1));
        const int32_t cx1 = std::clamp(wx1, cx0 + 1, line_box.Right());
        res.words.push_back(OcrWord{cur_word, PhysicalRect{cx0, line_box.y, std::max<int32_t>(1, cx1 - cx0), line_box.height}});
        cur_word.clear();
        cur_t0 = -1;
        cur_t1 = -1;
    };

    for (const auto& tk : tokens) {
        if (IsAsciiSpaceToken(tk.text)) {
            if (!res.text.empty() && res.text.back() != ' ') {
                res.text.push_back(' ');
            }
            flush_word();
        } else {
            res.text += tk.text;
            if (cur_t0 < 0) cur_t0 = tk.t_start;
            cur_t1 = tk.t_end;
            cur_word += tk.text;
        }
    }
    flush_word();
    return res;
}

}  // namespace livepin
