#include "livepin/core/ocr_preprocess.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace livepin {
namespace {

inline uint8_t ClampU8(int v) noexcept {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline uint8_t ClampFloatU8(float v) noexcept {
    return ClampU8(static_cast<int>(std::lround(v)));
}

// Mitchell-Netravali cubic filter (B=1/3, C=1/3): crisp text edges with minimal ringing halos.
inline float CubicWeight(float x) noexcept {
    const float ax = std::fabs(x);
    if (ax < 1.0f) {
        return ((7.0f * ax - 12.0f) * ax * ax + 5.3333333f) / 6.0f;
    }
    if (ax < 2.0f) {
        return (((-2.3333333f * ax + 12.0f) * ax - 20.0f) * ax + 10.6666667f) / 6.0f;
    }
    return 0.0f;
}

int FindHistogramPercentile(const std::array<uint32_t, 256>& hist, uint32_t total, double pct) noexcept {
    if (total == 0) return 0;
    const uint32_t target = static_cast<uint32_t>(std::lround(static_cast<double>(total - 1u) * pct));
    uint32_t acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[static_cast<size_t>(i)];
        if (acc > target) {
            return i;
        }
    }
    return 255;
}

double ChooseAdaptiveScale(int32_t w, int32_t h) noexcept {
    const int32_t max_side = std::max(w, h);
    const int32_t min_side = std::min(w, h);
    double s = 1.0;
    if (min_side <= 105 && max_side <= 600) {
        s = 2.5;
    } else if (max_side <= 900) {
        s = 2.0;
    } else if (max_side <= 1500) {
        s = 1.5;
    } else {
        s = 1.0;
    }
    constexpr double kMaxUpscaledSide = 2500.0;
    if (static_cast<double>(max_side) * s > kMaxUpscaledSide) {
        s = std::max(1.0, kMaxUpscaledSide / static_cast<double>(max_side));
    }
    return s;
}

std::vector<uint8_t> ResizeMitchellGray(
    const std::vector<uint8_t>& src,
    int32_t sw,
    int32_t sh,
    int32_t dw,
    int32_t dh) {
    if (sw == dw && sh == dh) {
        return src;
    }

    std::vector<float> tmp(static_cast<size_t>(dw) * static_cast<size_t>(sh));
    const float sx_ratio = static_cast<float>(sw) / static_cast<float>(dw);
    for (int32_t dx = 0; dx < dw; ++dx) {
        const float fx = (static_cast<float>(dx) + 0.5f) * sx_ratio - 0.5f;
        const int32_t ix = static_cast<int32_t>(std::floor(fx));
        const float t = fx - static_cast<float>(ix);
        const int32_t x0 = std::clamp(ix - 1, 0, sw - 1);
        const int32_t x1 = std::clamp(ix, 0, sw - 1);
        const int32_t x2 = std::clamp(ix + 1, 0, sw - 1);
        const int32_t x3 = std::clamp(ix + 2, 0, sw - 1);
        const float w0 = CubicWeight(t + 1.0f);
        const float w1 = CubicWeight(t);
        const float w2 = CubicWeight(1.0f - t);
        const float w3 = CubicWeight(2.0f - t);
        const float wsum = w0 + w1 + w2 + w3;
        const float inv = (wsum > 1e-6f) ? (1.0f / wsum) : 1.0f;
        for (int32_t y = 0; y < sh; ++y) {
            const uint8_t* row = src.data() + static_cast<size_t>(y) * static_cast<size_t>(sw);
            tmp[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(dx)] =
                (row[x0] * w0 + row[x1] * w1 + row[x2] * w2 + row[x3] * w3) * inv;
        }
    }

    std::vector<uint8_t> dst(static_cast<size_t>(dw) * static_cast<size_t>(dh));
    const float sy_ratio = static_cast<float>(sh) / static_cast<float>(dh);
    for (int32_t dy = 0; dy < dh; ++dy) {
        const float fy = (static_cast<float>(dy) + 0.5f) * sy_ratio - 0.5f;
        const int32_t iy = static_cast<int32_t>(std::floor(fy));
        const float t = fy - static_cast<float>(iy);
        const float* r0 = tmp.data() + static_cast<size_t>(std::clamp(iy - 1, 0, sh - 1)) * static_cast<size_t>(dw);
        const float* r1 = tmp.data() + static_cast<size_t>(std::clamp(iy, 0, sh - 1)) * static_cast<size_t>(dw);
        const float* r2 = tmp.data() + static_cast<size_t>(std::clamp(iy + 1, 0, sh - 1)) * static_cast<size_t>(dw);
        const float* r3 = tmp.data() + static_cast<size_t>(std::clamp(iy + 2, 0, sh - 1)) * static_cast<size_t>(dw);
        const float w0 = CubicWeight(t + 1.0f);
        const float w1 = CubicWeight(t);
        const float w2 = CubicWeight(1.0f - t);
        const float w3 = CubicWeight(2.0f - t);
        const float wsum = w0 + w1 + w2 + w3;
        const float inv = (wsum > 1e-6f) ? (1.0f / wsum) : 1.0f;
        uint8_t* out_row = dst.data() + static_cast<size_t>(dy) * static_cast<size_t>(dw);
        for (int32_t dx = 0; dx < dw; ++dx) {
            out_row[dx] = ClampFloatU8((r0[dx] * w0 + r1[dx] * w1 + r2[dx] * w2 + r3[dx] * w3) * inv);
        }
    }
    return dst;
}

}  // namespace

OcrPreprocessResult PreprocessImageForOcr(
    const uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes) {
    OcrPreprocessResult out{};
    if (bgra == nullptr || width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return out;
    }

    const size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<uint8_t> gray(pixel_count);
    std::array<uint32_t, 256> hist{};
    hist.fill(0);

    // 1. ClearType-neutral luminance extraction
    for (int32_t y = 0; y < height; ++y) {
        const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride_bytes);
        uint8_t* dst = gray.data() + static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int32_t x = 0; x < width; ++x) {
            const uint32_t b = row[x * 4 + 0];
            const uint32_t g = row[x * 4 + 1];
            const uint32_t r = row[x * 4 + 2];
            const uint8_t luma = static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
            dst[x] = luma;
            hist[luma]++;
        }
    }

    // 2. Dark-mode polarity detection via median luminance (handles dark IDEs & saturated dark banners)
    const int med_luma = FindHistogramPercentile(hist, static_cast<uint32_t>(pixel_count), 0.50);
    if (med_luma < 122) {
        out.inverted = true;
        hist.fill(0);
        for (uint8_t& px : gray) {
            px = static_cast<uint8_t>(255u - px);
            hist[px]++;
        }
    }

    // 3. Selective contrast stretch: ONLY boost truly low-contrast or colored-background captures
    // so normal high-contrast white pages keep light gray table gridlines faint and non-intrusive.
    const int lo = FindHistogramPercentile(hist, static_cast<uint32_t>(pixel_count), 0.005);
    const int hi = FindHistogramPercentile(hist, static_cast<uint32_t>(pixel_count), 0.90);
    if (hi - lo >= 18 && (hi - lo < 180 || hi < 230 || lo > 50)) {
        const float inv_span = 255.0f / static_cast<float>(hi - lo);
        for (uint8_t& px : gray) {
            px = ClampFloatU8(static_cast<float>(static_cast<int>(px) - lo) * inv_span);
        }
    }

    // 4. Ringing-free adaptive Mitchell-Netravali upscaling
    out.scale = ChooseAdaptiveScale(width, height);
    const int32_t up_w = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(width) * out.scale)));
    const int32_t up_h = std::max<int32_t>(1, static_cast<int32_t>(std::lround(static_cast<double>(height) * out.scale)));
    std::vector<uint8_t> upscaled = ResizeMitchellGray(gray, width, height, up_w, up_h);

    // 5. Uniform bright border padding so edge-touching text is never dropped
    const int32_t pad = 32;
    out.pad_x = pad;
    out.pad_y = pad;
    out.width = up_w + pad * 2;
    out.height = up_h + pad * 2;

    std::vector<uint8_t> edge_samples;
    edge_samples.reserve(static_cast<size_t>(up_w) * 2u + static_cast<size_t>(up_h) * 2u);
    for (int32_t x = 0; x < up_w; ++x) {
        edge_samples.push_back(upscaled[static_cast<size_t>(x)]);
        edge_samples.push_back(upscaled[static_cast<size_t>(up_h - 1) * static_cast<size_t>(up_w) + static_cast<size_t>(x)]);
    }
    for (int32_t y = 0; y < up_h; ++y) {
        edge_samples.push_back(upscaled[static_cast<size_t>(y) * static_cast<size_t>(up_w)]);
        edge_samples.push_back(upscaled[static_cast<size_t>(y) * static_cast<size_t>(up_w) + static_cast<size_t>(up_w - 1)]);
    }
    uint8_t pad_luma = 255u;
    if (!edge_samples.empty()) {
        const size_t mid = edge_samples.size() / 2u;
        std::nth_element(edge_samples.begin(), edge_samples.begin() + static_cast<std::ptrdiff_t>(mid), edge_samples.end());
        pad_luma = std::max<uint8_t>(edge_samples[mid], 235u);
    }

    out.bgra.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4u, pad_luma);
    for (size_t i = 3; i < out.bgra.size(); i += 4) {
        out.bgra[i] = 255u;
    }

    for (int32_t y = 0; y < up_h; ++y) {
        const uint8_t* src_row = upscaled.data() + static_cast<size_t>(y) * static_cast<size_t>(up_w);
        uint8_t* dst_row = out.bgra.data() +
                           (static_cast<size_t>(y + pad) * static_cast<size_t>(out.width) + static_cast<size_t>(pad)) * 4u;
        for (int32_t x = 0; x < up_w; ++x) {
            const uint8_t v = src_row[x];
            dst_row[x * 4 + 0] = v;
            dst_row[x * 4 + 1] = v;
            dst_row[x * 4 + 2] = v;
            dst_row[x * 4 + 3] = 255u;
        }
    }

    return out;
}

PhysicalRect MapPreprocessedRectToOriginal(
    float proc_x,
    float proc_y,
    float proc_w,
    float proc_h,
    const OcrPreprocessResult& meta,
    int32_t orig_w,
    int32_t orig_h) noexcept {
    const double inv = (meta.scale > 1e-6) ? (1.0 / meta.scale) : 1.0;
    const double x0 = (static_cast<double>(proc_x) - static_cast<double>(meta.pad_x)) * inv;
    const double y0 = (static_cast<double>(proc_y) - static_cast<double>(meta.pad_y)) * inv;
    const double x1 = (static_cast<double>(proc_x + proc_w) - static_cast<double>(meta.pad_x)) * inv;
    const double y1 = (static_cast<double>(proc_y + proc_h) - static_cast<double>(meta.pad_y)) * inv;

    const int32_t left = std::clamp(static_cast<int32_t>(std::floor(x0)), 0, std::max<int32_t>(0, orig_w - 1));
    const int32_t top = std::clamp(static_cast<int32_t>(std::floor(y0)), 0, std::max<int32_t>(0, orig_h - 1));
    const int32_t right = std::clamp(static_cast<int32_t>(std::ceil(x1)), left + 1, std::max<int32_t>(1, orig_w));
    const int32_t bottom = std::clamp(static_cast<int32_t>(std::ceil(y1)), top + 1, std::max<int32_t>(1, orig_h));
    return PhysicalRect{left, top, std::max<int32_t>(1, right - left), std::max<int32_t>(1, bottom - top)};
}

namespace {

struct ScriptStats {
    int cjk_han = 0;
    int max_adj_cjk = 0;
    int ascii_alpha = 0;
    int ascii_digit = 0;
    int ascii_punct = 0;
    int non_ascii_other = 0;
};

ScriptStats AnalyzeLineScripts(const std::string& text) noexcept {
    ScriptStats st{};
    int cur_adj_cjk = 0;
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        uint32_t cp = c;
        size_t len = 1;
        if ((c & 0x80u) == 0u) {
            len = 1;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < n) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            len = 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < n) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            len = 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < n) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            len = 4;
        }
        i += len;
        if (cp == ' ') continue;
        if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)) {
            st.cjk_han++;
            cur_adj_cjk++;
            st.max_adj_cjk = std::max(st.max_adj_cjk, cur_adj_cjk);
        } else {
            cur_adj_cjk = 0;
            if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) {
                st.ascii_alpha++;
            } else if (cp >= '0' && cp <= '9') {
                st.ascii_digit++;
            } else if (cp > 32 && cp < 127) {
                st.ascii_punct++;
            } else if (cp >= 128) {
                st.non_ascii_other++;
            }
        }
    }
    return st;
}

bool ShouldPreferEnglishLine(const OcrLine& zh_line, const OcrLine& en_line) noexcept {
    const ScriptStats zs = AnalyzeLineScripts(zh_line.text);
    const ScriptStats es = AnalyzeLineScripts(en_line.text);
    const int e_ascii = es.ascii_alpha + es.ascii_digit + es.ascii_punct;
    if (e_ascii < 2) return false;

    // Never override a line containing genuine multi-character Chinese phrases (e.g. "缩放 150%").
    if (zs.max_adj_cjk >= 2) {
        return false;
    }
    if (zs.cjk_han == 0) {
        return true;
    }
    // 1..2 isolated non-adjacent CJK chars surrounded by ASCII letters or digits is a zh-Hans misread.
    if (zs.cjk_han <= 2 && (es.ascii_alpha >= 3 || es.ascii_digit >= 2)) {
        return true;
    }
    return false;
}

}  // namespace

bool ShouldConsultEnglishOcr(const OcrDocument& primary_doc) noexcept {
    for (const auto& line : primary_doc.lines) {
        const ScriptStats st = AnalyzeLineScripts(line.text);
        const int ascii_total = st.ascii_alpha + st.ascii_digit + st.ascii_punct;
        if (ascii_total >= 3 && (st.max_adj_cjk <= 1 || ascii_total >= st.cjk_han * 2)) {
            return true;
        }
        if (st.non_ascii_other > 0 && ascii_total >= 2) {
            return true;
        }
    }
    return false;
}

void FuseDualLanguageOcrDocuments(OcrDocument& primary_doc, const OcrDocument& en_doc) {
    if (en_doc.lines.empty()) return;
    std::vector<bool> en_used(en_doc.lines.size(), false);
    std::vector<bool> zh_drop(primary_doc.lines.size(), false);

    for (size_t zi = 0; zi < primary_doc.lines.size(); ++zi) {
        if (zh_drop[zi]) continue;
        auto& zl = primary_doc.lines[zi];
        std::vector<size_t> matched;
        for (size_t ei = 0; ei < en_doc.lines.size(); ++ei) {
            if (en_used[ei]) continue;
            const auto& eb = en_doc.lines[ei].bounds;
            const int32_t ov_y = std::min(zl.bounds.Bottom(), eb.Bottom()) - std::max(zl.bounds.y, eb.y);
            const int32_t min_h = std::max(1, std::min(zl.bounds.height, eb.height));
            const int32_t ov_x = std::min(zl.bounds.Right(), eb.Right()) - std::max(zl.bounds.x, eb.x);
            const int32_t min_w = std::max(1, std::min(zl.bounds.width, eb.width));
            if (ov_y * 2 >= min_h && ov_x * 3 >= min_w) {
                matched.push_back(ei);
            }
        }
        if (matched.empty()) continue;

        OcrLine en_combined{};
        for (size_t idx : matched) {
            const auto& el = en_doc.lines[idx];
            if (!en_combined.text.empty()) en_combined.text.push_back(' ');
            en_combined.text += el.text;
            en_combined.bounds = en_combined.bounds.IsEmpty() ? el.bounds : UnionRects(en_combined.bounds, el.bounds);
            for (const auto& w : el.words) en_combined.words.push_back(w);
        }

        // Collect all primary_doc lines covered by en_combined (prevents duplicate fragments when
        // primary split one English code line into two fragments while en-US kept it whole).
        std::vector<size_t> covered_zh;
        std::string combined_zh_text;
        for (size_t zj = zi; zj < primary_doc.lines.size(); ++zj) {
            if (zh_drop[zj]) continue;
            const auto& zb = primary_doc.lines[zj].bounds;
            const int32_t ov_y = std::min(zb.Bottom(), en_combined.bounds.Bottom()) - std::max(zb.y, en_combined.bounds.y);
            const int32_t min_h = std::max(1, std::min(zb.height, en_combined.bounds.height));
            const int32_t ov_x = std::min(zb.Right(), en_combined.bounds.Right()) - std::max(zb.x, en_combined.bounds.x);
            if (ov_y * 2 >= min_h && ov_x * 100 >= std::max(1, zb.width) * 55) {
                covered_zh.push_back(zj);
                if (!combined_zh_text.empty()) combined_zh_text.push_back(' ');
                combined_zh_text += primary_doc.lines[zj].text;
            }
        }

        OcrLine zh_probe{};
        zh_probe.text = combined_zh_text;
        const int32_t ov_x = std::min(zl.bounds.Right(), en_combined.bounds.Right()) -
                             std::max(zl.bounds.x, en_combined.bounds.x);
        if (ov_x * 100 >= std::max(1, zl.bounds.width) * 65 && ShouldPreferEnglishLine(zh_probe, en_combined)) {
            zl.text = std::move(en_combined.text);
            zl.words = std::move(en_combined.words);
            zl.bounds = en_combined.bounds;
            for (size_t idx : matched) en_used[idx] = true;
            for (size_t zj : covered_zh) {
                if (zj != zi) zh_drop[zj] = true;
            }
        } else if (!zl.words.empty() && !en_combined.words.empty()) {
            // Word-level numeric/date/time fusion on mixed CN+EN lines (e.g. "2026-12-22", "1,299.00", "10:30", "1.93"):
            // replaces zh-Hans mis-punctuated numeric spans ("1，299，00", "2026·12·22") with crisp en-US tokens.
            bool changed = false;
            std::vector<OcrWord> merged = zl.words;
            for (const auto& ew : en_combined.words) {
                const ScriptStats es = AnalyzeLineScripts(ew.text);
                const bool is_rich_num = (es.ascii_digit >= 2 && es.ascii_punct >= 1 && es.cjk_han == 0);
                if (!is_rich_num) continue;

                std::vector<size_t> hit_idx;
                bool touches_real_cjk = false;
                for (size_t wi = 0; wi < merged.size(); ++wi) {
                    const auto& wb = merged[wi].bounds;
                    const int32_t wov = std::min(wb.Right(), ew.bounds.Right()) - std::max(wb.x, ew.bounds.x);
                    if (wov * 2 >= std::max(1, wb.width)) {
                        const ScriptStats ws = AnalyzeLineScripts(merged[wi].text);
                        const bool is_dash_like_yi = (merged[wi].text == "\xE4\xB8\x80");  // '一' misread for '-'
                        if (ws.max_adj_cjk >= 2 || (ws.cjk_han >= 1 && ws.ascii_digit == 0 && !is_dash_like_yi)) {
                            touches_real_cjk = true;
                            break;
                        }
                        hit_idx.push_back(wi);
                    }
                }
                if (touches_real_cjk || hit_idx.empty()) continue;

                // Replace the first overlapping numeric span and erase the rest.
                merged[hit_idx[0]] = ew;
                for (size_t k = hit_idx.size(); k > 1; --k) {
                    merged.erase(merged.begin() + static_cast<std::ptrdiff_t>(hit_idx[k - 1]));
                }
                changed = true;
            }
            if (changed) {
                zl.words = std::move(merged);
                zl.text.clear();
                for (size_t wi = 0; wi < zl.words.size(); ++wi) {
                    if (wi > 0) zl.text.push_back(' ');
                    zl.text += zl.words[wi].text;
                }
            }
        }
    }

    std::vector<OcrLine> kept;
    kept.reserve(primary_doc.lines.size());
    for (size_t i = 0; i < primary_doc.lines.size(); ++i) {
        if (!zh_drop[i]) kept.push_back(std::move(primary_doc.lines[i]));
    }
    primary_doc.lines = std::move(kept);
}

}  // namespace livepin
