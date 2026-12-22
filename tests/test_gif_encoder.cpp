#include "livepin/gif/gif_encoder.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "test_harness.h"

namespace {

struct DecodedFrame {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    uint16_t delay_cs = 0;
    bool has_trans = false;
    uint8_t trans_idx = 0;
    std::vector<uint8_t> canvas_rgb;  // full screen width*height*3 after compositing
};

struct DecodedGif {
    int width = 0;
    int height = 0;
    int loop_count = -1;
    std::vector<DecodedFrame> frames;
};

bool DecodeLzwStream(
    const uint8_t* data,
    size_t size,
    size_t& pos,
    size_t expected_pixels,
    std::vector<uint8_t>& out_indices) {
    if (pos >= size) return false;
    const int min_code_size = data[pos++];
    if (min_code_size < 2 || min_code_size > 8) return false;

    std::vector<uint8_t> stream;
    while (pos < size) {
        const uint8_t blen = data[pos++];
        if (blen == 0) break;
        if (pos + blen > size) return false;
        stream.insert(stream.end(), data + pos, data + pos + blen);
        pos += blen;
    }

    const uint32_t clear_code = 1u << min_code_size;
    const uint32_t eoi_code = clear_code + 1u;
    uint32_t next_code = eoi_code + 1u;
    int code_size = min_code_size + 1;

    std::vector<int16_t> prefix(4096, -1);
    std::vector<uint8_t> suffix(4096, 0);
    std::vector<uint8_t> stack;
    stack.reserve(4096);

    auto reset_table = [&]() {
        code_size = min_code_size + 1;
        next_code = eoi_code + 1u;
    };

    size_t bit_pos = 0;
    const size_t total_bits = stream.size() * 8u;
    auto read_code = [&](uint32_t& out_code) -> bool {
        if (bit_pos + static_cast<size_t>(code_size) > total_bits) return false;
        uint32_t val = 0;
        for (int b = 0; b < code_size; ++b) {
            const size_t idx = bit_pos + static_cast<size_t>(b);
            if ((stream[idx >> 3] >> (idx & 7u)) & 1u) {
                val |= (1u << b);
            }
        }
        bit_pos += static_cast<size_t>(code_size);
        out_code = val;
        return true;
    };

    out_indices.clear();
    out_indices.reserve(expected_pixels);
    int32_t prev_code = -1;
    uint8_t first_char = 0;

    while (true) {
        uint32_t code = 0;
        if (!read_code(code)) return false;
        if (code == clear_code) {
            reset_table();
            prev_code = -1;
            continue;
        }
        if (code == eoi_code) {
            break;
        }
        if (prev_code < 0) {
            if (code >= clear_code) return false;
            out_indices.push_back(static_cast<uint8_t>(code));
            prev_code = static_cast<int32_t>(code);
            first_char = static_cast<uint8_t>(code);
            continue;
        }

        uint32_t cur = code;
        stack.clear();
        if (cur == next_code) {
            stack.push_back(first_char);
            cur = static_cast<uint32_t>(prev_code);
        } else if (cur > next_code) {
            return false;
        }
        while (cur >= clear_code) {
            stack.push_back(suffix[cur]);
            cur = static_cast<uint32_t>(prefix[cur]);
        }
        first_char = static_cast<uint8_t>(cur);
        stack.push_back(first_char);

        for (size_t k = stack.size(); k > 0; --k) {
            out_indices.push_back(stack[k - 1]);
        }

        if (next_code < 4096u) {
            prefix[next_code] = static_cast<int16_t>(prev_code);
            suffix[next_code] = first_char;
            next_code++;
            if (next_code == (1u << code_size) && code_size < 12) {
                code_size++;
            }
        }
        prev_code = static_cast<int32_t>(code);
    }

    return out_indices.size() == expected_pixels;
}

bool DecodeGif89a(const uint8_t* data, size_t size, DecodedGif& out) {
    if (!data || size < 14 || std::memcmp(data, "GIF89a", 6) != 0) return false;
    auto u16 = [&](size_t p) -> uint16_t {
        return static_cast<uint16_t>(data[p] | (static_cast<uint16_t>(data[p + 1]) << 8));
    };

    out = DecodedGif{};
    out.width = u16(6);
    out.height = u16(8);
    const uint8_t gflags = data[10];
    size_t pos = 13;
    std::vector<uint8_t> gct;
    if (gflags & 0x80u) {
        const size_t gsz = static_cast<size_t>(1u << ((gflags & 0x07u) + 1u)) * 3u;
        if (pos + gsz > size) return false;
        gct.assign(data + pos, data + pos + gsz);
        pos += gsz;
    }

    std::vector<uint8_t> canvas(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 3u, 0);
    uint16_t cur_delay = 0;
    bool cur_trans = false;
    uint8_t cur_tidx = 0;

    while (pos < size) {
        const uint8_t intro = data[pos++];
        if (intro == 0x3Bu) {
            return true;
        }
        if (intro == 0x21u) {
            if (pos >= size) return false;
            const uint8_t label = data[pos++];
            if (label == 0xF9u) {
                if (pos + 6 > size || data[pos] != 4) return false;
                const uint8_t pf = data[pos + 1];
                cur_trans = (pf & 1u) != 0;
                cur_delay = u16(pos + 2);
                cur_tidx = data[pos + 4];
                pos += 6;
            } else if (label == 0xFFu) {
                if (pos >= size) return false;
                const uint8_t bsz = data[pos++];
                if (pos + bsz > size) return false;
                const bool is_netscape = (bsz == 11 && std::memcmp(data + pos, "NETSCAPE2.0", 11) == 0);
                pos += bsz;
                while (pos < size) {
                    const uint8_t sub = data[pos++];
                    if (sub == 0) break;
                    if (pos + sub > size) return false;
                    if (is_netscape && sub == 3 && data[pos] == 1) {
                        out.loop_count = u16(pos + 1);
                    }
                    pos += sub;
                }
            } else {
                while (pos < size) {
                    const uint8_t sub = data[pos++];
                    if (sub == 0) break;
                    if (pos + sub > size) return false;
                    pos += sub;
                }
            }
        } else if (intro == 0x2Cu) {
            if (pos + 9 > size) return false;
            DecodedFrame f{};
            f.left = u16(pos);
            f.top = u16(pos + 2);
            f.width = u16(pos + 4);
            f.height = u16(pos + 6);
            const uint8_t lflags = data[pos + 8];
            pos += 9;

            const uint8_t* pal = gct.data();
            size_t pal_entries = gct.size() / 3u;
            std::vector<uint8_t> lct;
            if (lflags & 0x80u) {
                pal_entries = static_cast<size_t>(1u << ((lflags & 0x07u) + 1u));
                if (pos + pal_entries * 3u > size) return false;
                lct.assign(data + pos, data + pos + pal_entries * 3u);
                pal = lct.data();
                pos += pal_entries * 3u;
            }
            if (!pal) return false;

            std::vector<uint8_t> indices;
            const size_t expected = static_cast<size_t>(f.width) * static_cast<size_t>(f.height);
            if (!DecodeLzwStream(data, size, pos, expected, indices)) return false;

            for (int y = 0; y < f.height; ++y) {
                for (int x = 0; x < f.width; ++x) {
                    const uint8_t idx = indices[static_cast<size_t>(y) * static_cast<size_t>(f.width) + static_cast<size_t>(x)];
                    if (cur_trans && idx == cur_tidx) continue;
                    if (idx >= pal_entries) return false;
                    const size_t dst = (static_cast<size_t>(f.top + y) * static_cast<size_t>(out.width) +
                                        static_cast<size_t>(f.left + x)) * 3u;
                    canvas[dst + 0] = pal[idx * 3 + 0];
                    canvas[dst + 1] = pal[idx * 3 + 1];
                    canvas[dst + 2] = pal[idx * 3 + 2];
                }
            }
            f.delay_cs = cur_delay;
            f.has_trans = cur_trans;
            f.trans_idx = cur_tidx;
            f.canvas_rgb = canvas;
            out.frames.push_back(std::move(f));
            cur_delay = 0;
            cur_trans = false;
            cur_tidx = 0;
        } else {
            return false;
        }
    }
    return false;
}

void FillSolidBgra(std::vector<uint8_t>& buf, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    buf.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (size_t i = 0; i < buf.size(); i += 4u) {
        buf[i + 0] = b;
        buf[i + 1] = g;
        buf[i + 2] = r;
        buf[i + 3] = 255;
    }
}

void FillRectBgra(std::vector<uint8_t>& buf, int w, int rx, int ry, int rw, int rh, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = ry; y < ry + rh; ++y) {
        for (int x = rx; x < rx + rw; ++x) {
            const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            buf[o + 0] = b;
            buf[o + 1] = g;
            buf[o + 2] = r;
            buf[o + 3] = 255;
        }
    }
}

bool CanvasMatchesBgra(const std::vector<uint8_t>& rgb, const std::vector<uint8_t>& bgra, int w, int h) {
    for (int i = 0; i < w * h; ++i) {
        if (rgb[i * 3 + 0] != bgra[i * 4 + 2] ||
            rgb[i * 3 + 1] != bgra[i * 4 + 1] ||
            rgb[i * 3 + 2] != bgra[i * 4 + 0]) {
            return false;
        }
    }
    return true;
}

void TestIdenticalFrameMergeAndDirtyRect() {
    const int w = 64, h = 48;
    gif_encoder_options opts{w, h, 0, 0};
    gif_encoder* enc = gif_encoder_create(&opts);
    LP_EXPECT_TRUE(enc != nullptr);

    std::vector<uint8_t> f1, f2;
    FillSolidBgra(f1, w, h, 24, 32, 48);
    // Submit identical f1 four times spanning 0..300 ms -> merged into 1 frame!
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f1.data(), w * 4, 0), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f1.data(), w * 4, 100), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f1.data(), w * 4, 200), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f1.data(), w * 4, 300), GIF_OK);

    // Change only a 10x8 sub-rectangle at (15, 20)
    f2 = f1;
    FillRectBgra(f2, w, 15, 20, 10, 8, 20, 184, 166);
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f2.data(), w * 4, 400), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f2.data(), w * 4, 500), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_finish(enc, 600), GIF_OK);

    gif_encoder_stats st{};
    gif_encoder_get_stats(enc, &st);
    LP_EXPECT_EQ(st.frames_submitted, 6u);
    LP_EXPECT_EQ(st.frames_written, 2u);
    LP_EXPECT_EQ(st.frames_merged, 4u);
    LP_EXPECT_EQ(st.total_delay_cs, 60u);

    size_t sz = 0;
    const uint8_t* data = gif_encoder_data(enc, &sz);
    DecodedGif dec;
    LP_EXPECT_TRUE(DecodeGif89a(data, sz, dec));
    LP_EXPECT_EQ(dec.width, w);
    LP_EXPECT_EQ(dec.height, h);
    LP_EXPECT_EQ(dec.loop_count, 0);
    LP_EXPECT_EQ(dec.frames.size(), static_cast<size_t>(2));

    // Frame 0: full 64x48, delay 40 cs (0..400 ms)
    LP_EXPECT_EQ(dec.frames[0].left, 0);
    LP_EXPECT_EQ(dec.frames[0].top, 0);
    LP_EXPECT_EQ(dec.frames[0].width, w);
    LP_EXPECT_EQ(dec.frames[0].height, h);
    LP_EXPECT_EQ(dec.frames[0].delay_cs, static_cast<uint16_t>(40));
    LP_EXPECT_TRUE(CanvasMatchesBgra(dec.frames[0].canvas_rgb, f1, w, h));

    // Frame 1: exact dirty rect (15, 20, 10x8), delay 20 cs (400..600 ms), lossless compositing!
    LP_EXPECT_EQ(dec.frames[1].left, 15);
    LP_EXPECT_EQ(dec.frames[1].top, 20);
    LP_EXPECT_EQ(dec.frames[1].width, 10);
    LP_EXPECT_EQ(dec.frames[1].height, 8);
    LP_EXPECT_EQ(dec.frames[1].delay_cs, static_cast<uint16_t>(20));
    LP_EXPECT_TRUE(CanvasMatchesBgra(dec.frames[1].canvas_rgb, f2, w, h));

    gif_encoder_destroy(enc);
}

void TestLzwMultiClearResetLossless() {
    // 160x120 = 19,200 pseudo-random pixels from 64 exact colors -> forces > 4 LZW table resets (4096).
    const int w = 160, h = 120;
    gif_encoder_options opts{w, h, 0, 0};
    gif_encoder* enc = gif_encoder_create(&opts);
    LP_EXPECT_TRUE(enc != nullptr);

    std::vector<uint8_t> f1(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    uint32_t rng = 0x12345678u;
    for (int i = 0; i < w * h; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const uint8_t idx = static_cast<uint8_t>((rng >> 26) & 63u);
        f1[i * 4 + 0] = static_cast<uint8_t>((idx & 3u) * 80u);
        f1[i * 4 + 1] = static_cast<uint8_t>(((idx >> 2) & 3u) * 80u);
        f1[i * 4 + 2] = static_cast<uint8_t>(((idx >> 4) & 3u) * 80u);
        f1[i * 4 + 3] = 255u;
    }

    LP_EXPECT_EQ(gif_encoder_add_frame(enc, f1.data(), w * 4, 0), GIF_OK);
    LP_EXPECT_EQ(gif_encoder_finish(enc, 100), GIF_OK);

    size_t sz = 0;
    const uint8_t* data = gif_encoder_data(enc, &sz);
    DecodedGif dec;
    LP_EXPECT_TRUE(DecodeGif89a(data, sz, dec));
    LP_EXPECT_EQ(dec.frames.size(), static_cast<size_t>(1));
    LP_EXPECT_TRUE(CanvasMatchesBgra(dec.frames[0].canvas_rgb, f1, w, h));

    gif_encoder_destroy(enc);
}

void TestMedianCutRichColorsAndTimelineDrift() {
    // 128x128 smooth RGB gradient (> 10,000 distinct colors) -> exercises median-cut quantizer.
    const int w = 128, h = 128;
    gif_encoder_options opts{w, h, 0, 0};
    gif_encoder* enc = gif_encoder_create(&opts);
    LP_EXPECT_TRUE(enc != nullptr);

    std::vector<uint8_t> f(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            f[o + 0] = static_cast<uint8_t>((x + y) & 255);
            f[o + 1] = static_cast<uint8_t>(y * 2);
            f[o + 2] = static_cast<uint8_t>(x * 2);
            f[o + 3] = 255;
        }
    }

    // 30 frames at 15 fps (66.67 ms each -> total 2000 ms = 200 cs without drift!)
    for (int i = 0; i < 30; ++i) {
        FillRectBgra(f, w, i * 4, 4, 4, 4, 255, 255, 255);
        const uint32_t ts = static_cast<uint32_t>(std::lround(static_cast<double>(i) * (1000.0 / 15.0)));
        LP_EXPECT_EQ(gif_encoder_add_frame(enc, f.data(), w * 4, ts), GIF_OK);
    }
    LP_EXPECT_EQ(gif_encoder_finish(enc, 2000), GIF_OK);

    gif_encoder_stats st{};
    gif_encoder_get_stats(enc, &st);
    LP_EXPECT_EQ(st.frames_written, 30u);
    LP_EXPECT_EQ(st.total_delay_cs, 200u);  // Zero cumulative drift!

    size_t sz = 0;
    const uint8_t* data = gif_encoder_data(enc, &sz);
    DecodedGif dec;
    LP_EXPECT_TRUE(DecodeGif89a(data, sz, dec));
    LP_EXPECT_EQ(dec.frames.size(), static_cast<size_t>(30));

    // Verify bounded quantization error on rich gradient frame 0
    double sum_abs = 0.0;
    for (int y = 12; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            sum_abs += std::abs(static_cast<int>(dec.frames[0].canvas_rgb[i * 3 + 0]) - (x * 2));
            sum_abs += std::abs(static_cast<int>(dec.frames[0].canvas_rgb[i * 3 + 1]) - (y * 2));
            sum_abs += std::abs(static_cast<int>(dec.frames[0].canvas_rgb[i * 3 + 2]) - ((x + y) & 255));
        }
    }
    const double mae = sum_abs / static_cast<double>((h - 12) * w * 3);
    std::printf("[TELEMETRY] MedianCut gradient MAE = %.2f / 255, 30-frame size = %zu bytes\n", mae, sz);
    LP_EXPECT_TRUE(mae < 12.0);

    gif_encoder_destroy(enc);
}

void Test800x600UiAnimationCompressionGate() {
    // Simulate PRD acceptance: 800x600 desktop app, 6s @ 15fps (90 frames), cursor & button clicks.
    const int w = 800, h = 600;
    gif_encoder_options opts{w, h, 0, 0};
    gif_encoder* enc = gif_encoder_create(&opts);
    LP_EXPECT_TRUE(enc != nullptr);

    std::vector<uint8_t> canvas;
    FillSolidBgra(canvas, w, h, 30, 34, 42);
    FillRectBgra(canvas, w, 0, 0, w, 40, 20, 24, 30);
    FillRectBgra(canvas, w, 20, 60, 200, 500, 38, 44, 54);
    FillRectBgra(canvas, w, 240, 60, 540, 500, 248, 250, 252);

    std::vector<uint8_t> frame = canvas;
    for (int i = 0; i < 90; ++i) {
        frame = canvas;
        const int cx = 260 + (i * 5) % 480;
        const int cy = 100 + (i * 3) % 400;
        FillRectBgra(frame, w, cx, cy, 18, 18, 20, 184, 166);  // moving cursor highlight
        if ((i / 15) % 2 == 1) {
            FillRectBgra(frame, w, 300, 200, 140, 44, 59, 130, 246);  // toggled button
        }
        LP_EXPECT_EQ(gif_encoder_add_frame(enc, frame.data(), w * 4, static_cast<uint32_t>(i * 67)), GIF_OK);
    }
    LP_EXPECT_EQ(gif_encoder_finish(enc, 6030), GIF_OK);

    size_t sz = 0;
    const uint8_t* data = gif_encoder_data(enc, &sz);
    std::printf("[TELEMETRY] 800x600 6s (90 frames) UI GIF size = %.1f KB\n", static_cast<double>(sz) / 1024.0);
    LP_EXPECT_TRUE(sz > 2000u && sz < 1500u * 1024u);  // PRD gate: < 1.5 MB!

    DecodedGif dec;
    LP_EXPECT_TRUE(DecodeGif89a(data, sz, dec));
    LP_EXPECT_EQ(dec.frames.size(), static_cast<size_t>(90));

    gif_encoder_destroy(enc);
}

void TestStrictMaxOutputBytesCap() {
    // Verify transactional rollback keeps final GIF strictly <= max_output_bytes (to the byte!).
    const int w = 96, h = 64;
    const uint64_t kCap = 4096u;
    gif_encoder_options opts{w, h, 0, kCap};
    gif_encoder* enc = gif_encoder_create(&opts);
    LP_EXPECT_TRUE(enc != nullptr);

    std::vector<uint8_t> frame;
    FillSolidBgra(frame, w, h, 24, 32, 48);  // Frame 0 is compact (~200 bytes)
    LP_EXPECT_EQ(gif_encoder_add_frame(enc, frame.data(), w * 4, 0), GIF_OK);

    uint32_t rng = 0xCAFEBABEu;
    bool hit_limit = false;
    for (int i = 1; i < 40; ++i) {
        // Mutate a 32x32 noisy patch each frame (~700 bytes/frame) until rollback triggers at 4096B.
        for (int y = 8; y < 40; ++y) {
            for (int x = 8; x < 40; ++x) {
                rng = rng * 1664525u + 1013904223u;
                const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
                frame[o + 0] = static_cast<uint8_t>((rng >> 24) & 0xC0u);
                frame[o + 1] = static_cast<uint8_t>((rng >> 16) & 0xC0u);
                frame[o + 2] = static_cast<uint8_t>((rng >> 8) & 0xC0u);
                frame[o + 3] = 255u;
            }
        }
        const gif_result r = gif_encoder_add_frame(enc, frame.data(), w * 4, static_cast<uint32_t>(i * 67));
        if (r == GIF_ERR_SIZE_LIMIT) {
            hit_limit = true;
            break;
        }
        LP_EXPECT_EQ(r, GIF_OK);
    }
    LP_EXPECT_TRUE(hit_limit);
    LP_EXPECT_EQ(gif_encoder_finish(enc, 3000), GIF_OK);

    gif_encoder_stats st{};
    gif_encoder_get_stats(enc, &st);
    LP_EXPECT_EQ(st.hit_size_limit, 1);
    LP_EXPECT_TRUE(st.frames_written >= 2u);

    size_t sz = 0;
    const uint8_t* data = gif_encoder_data(enc, &sz);
    LP_EXPECT_TRUE(sz <= kCap);  // Strict <= cap (never even 1 byte over!)
    DecodedGif dec;
    LP_EXPECT_TRUE(DecodeGif89a(data, sz, dec));
    LP_EXPECT_EQ(dec.frames.size(), static_cast<size_t>(st.frames_written));
    gif_encoder_destroy(enc);
}

}  // namespace

int main() {
    TestIdenticalFrameMergeAndDirtyRect();
    TestLzwMultiClearResetLossless();
    TestMedianCutRichColorsAndTimelineDrift();
    Test800x600UiAnimationCompressionGate();
    TestStrictMaxOutputBytesCap();
    return livepin_test::FinalizeSuite("test_gif_encoder");
}
