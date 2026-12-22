#include "livepin/gif/gif_encoder.h"
#include "gif_internal.h"

#include <stdlib.h>
#include <string.h>

struct gif_encoder {
    int32_t width;
    int32_t height;
    int32_t loop_count;
    uint64_t max_output_bytes;
    int finished;

    gif_buf out;

    /* Two full-frame BGRA buffers swapped in O(1) as frames commit. */
    uint8_t* committed_bgra;
    uint8_t* pending_bgra;
    uint8_t* index_scratch;

    int has_pending;
    uint32_t first_ts_ms;
    uint32_t pending_start_ms;
    uint32_t last_ts_ms;

    gif_encoder_stats stats;
};

int gif_buf_reserve(gif_buf* b, size_t extra) {
    if (b->oom) {
        return 0;
    }
    if (extra > SIZE_MAX - b->size) {
        b->oom = 1;
        return 0;
    }
    const size_t need = b->size + extra;
    if (need <= b->cap) {
        return 1;
    }
    size_t next_cap = (b->cap == 0) ? 16384u : b->cap;
    while (next_cap < need) {
        if (next_cap > SIZE_MAX / 2u) {
            next_cap = need;
            break;
        }
        next_cap *= 2u;
    }
    uint8_t* mem = (uint8_t*)realloc(b->data, next_cap);
    if (!mem) {
        b->oom = 1;
        return 0;
    }
    b->data = mem;
    b->cap = next_cap;
    return 1;
}

void gif_buf_put_u8(gif_buf* b, uint8_t v) {
    if (gif_buf_reserve(b, 1u)) {
        b->data[b->size++] = v;
    }
}

void gif_buf_put_u16_le(gif_buf* b, uint16_t v) {
    if (gif_buf_reserve(b, 2u)) {
        b->data[b->size++] = (uint8_t)(v & 0xFFu);
        b->data[b->size++] = (uint8_t)((v >> 8) & 0xFFu);
    }
}

void gif_buf_write(gif_buf* b, const uint8_t* src, size_t len) {
    if (len == 0) {
        return;
    }
    if (gif_buf_reserve(b, len)) {
        memcpy(b->data + b->size, src, len);
        b->size += len;
    }
}

void gif_buf_free(gif_buf* b) {
    free(b->data);
    b->data = NULL;
    b->size = 0;
    b->cap = 0;
    b->oom = 0;
}

static void copy_bgra_packed(uint8_t* dst, const uint8_t* src, int32_t w, int32_t h, int32_t src_stride) {
    const size_t row_bytes = (size_t)w * 4u;
    int32_t y;
    for (y = 0; y < h; ++y) {
        memcpy(dst + (size_t)y * row_bytes, src + (size_t)y * (size_t)src_stride, row_bytes);
    }
}

/* Returns 1 if RGB channels of `bgra` (stride `src_stride`) match packed `ref_bgra` everywhere. */
static int frames_rgb_equal(const uint8_t* ref_bgra, const uint8_t* bgra, int32_t w, int32_t h, int32_t src_stride) {
    int32_t y, x;
    for (y = 0; y < h; ++y) {
        const uint8_t* a = ref_bgra + (size_t)y * (size_t)w * 4u;
        const uint8_t* b = bgra + (size_t)y * (size_t)src_stride;
        for (x = 0; x < w; ++x) {
            if (a[x * 4 + 0] != b[x * 4 + 0] ||
                a[x * 4 + 1] != b[x * 4 + 1] ||
                a[x * 4 + 2] != b[x * 4 + 2]) {
                return 0;
            }
        }
    }
    return 1;
}

/* Computes dirty bounding box of `cur` vs `prev`. Returns 0 if identical. */
static int compute_dirty_rect(
    const uint8_t* cur,
    const uint8_t* prev,
    int32_t w,
    int32_t h,
    int32_t* out_x,
    int32_t* out_y,
    int32_t* out_w,
    int32_t* out_h) {
    int32_t min_x = w, min_y = h, max_x = -1, max_y = -1;
    int32_t y, x;
    for (y = 0; y < h; ++y) {
        const uint8_t* a = cur + (size_t)y * (size_t)w * 4u;
        const uint8_t* b = prev + (size_t)y * (size_t)w * 4u;
        for (x = 0; x < w; ++x) {
            if (a[x * 4 + 0] != b[x * 4 + 0] ||
                a[x * 4 + 1] != b[x * 4 + 1] ||
                a[x * 4 + 2] != b[x * 4 + 2]) {
                if (x < min_x) min_x = x;
                if (x > max_x) max_x = x;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        }
    }
    if (max_x < min_x) {
        return 0;
    }
    *out_x = min_x;
    *out_y = min_y;
    *out_w = max_x - min_x + 1;
    *out_h = max_y - min_y + 1;
    return 1;
}

static void write_gif_header(gif_encoder* enc) {
    static const uint8_t kSig[6] = {'G', 'I', 'F', '8', '9', 'a'};
    gif_buf_write(&enc->out, kSig, 6u);
    gif_buf_put_u16_le(&enc->out, (uint16_t)enc->width);
    gif_buf_put_u16_le(&enc->out, (uint16_t)enc->height);
    /* No Global Color Table (each frame carries an optimal Local Color Table); color res = 7. */
    gif_buf_put_u8(&enc->out, 0x70u);
    gif_buf_put_u8(&enc->out, 0x00u); /* background index */
    gif_buf_put_u8(&enc->out, 0x00u); /* default pixel aspect ratio */

    if (enc->loop_count >= 0) {
        static const uint8_t kNetscape[14] = {
            0x21u, 0xFFu, 0x0Bu,
            'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0'
        };
        const uint16_t loops = (enc->loop_count > 65535) ? 65535u : (uint16_t)enc->loop_count;
        gif_buf_write(&enc->out, kNetscape, sizeof(kNetscape));
        gif_buf_put_u8(&enc->out, 0x03u);
        gif_buf_put_u8(&enc->out, 0x01u);
        gif_buf_put_u16_le(&enc->out, loops);
        gif_buf_put_u8(&enc->out, 0x00u);
    }
}

static gif_result encode_pending_frame(gif_encoder* enc, uint32_t next_ts_ms) {
    int32_t dx = 0, dy = 0, dw = enc->width, dh = enc->height;
    const uint8_t* ref_bgra = NULL;
    gif_palette_result pal;
    uint32_t delay_cs;

    if (enc->stats.frames_written > 0u) {
        if (!compute_dirty_rect(enc->pending_bgra, enc->committed_bgra, enc->width, enc->height,
                                &dx, &dy, &dw, &dh)) {
            /* Should not happen because add_frame merges identical frames, but guard safely. */
            dx = 0;
            dy = 0;
            dw = 1;
            dh = 1;
        }
        ref_bgra = enc->committed_bgra;
    }

    /* Drift-free cumulative centisecond timestamp conversion. */
    const uint32_t target_elapsed_ms = (next_ts_ms > enc->first_ts_ms) ? (next_ts_ms - enc->first_ts_ms) : 0u;
    const uint32_t target_total_cs = (target_elapsed_ms + 5u) / 10u;
    if (target_total_cs > enc->stats.total_delay_cs + 2u) {
        delay_cs = target_total_cs - enc->stats.total_delay_cs;
    } else {
        delay_cs = 2u; /* minimum 20 ms per frame for universal browser/app playback */
    }
    if (delay_cs > 65535u) {
        delay_cs = 65535u;
    }

    if (!gif_quantize_subrect(
            enc->pending_bgra, ref_bgra, enc->width,
            dx, dy, dw, dh, enc->index_scratch, &pal)) {
        enc->out.oom = 1;
        return GIF_ERR_OUT_OF_MEMORY;
    }

    /* Snapshot buffer offset before writing frame so we can roll back strictly <= max_output_bytes. */
    const size_t saved_size = enc->out.size;

    /* Graphic Control Extension: disposal = 1 (do not dispose / preserve canvas). */
    const uint8_t gce_packed = (uint8_t)(0x04u | ((pal.trans_index >= 0) ? 0x01u : 0x00u));
    gif_buf_put_u8(&enc->out, 0x21u);
    gif_buf_put_u8(&enc->out, 0xF9u);
    gif_buf_put_u8(&enc->out, 0x04u);
    gif_buf_put_u8(&enc->out, gce_packed);
    gif_buf_put_u16_le(&enc->out, (uint16_t)delay_cs);
    gif_buf_put_u8(&enc->out, (pal.trans_index >= 0) ? (uint8_t)pal.trans_index : 0u);
    gif_buf_put_u8(&enc->out, 0x00u);

    /* Image Descriptor + Local Color Table */
    const uint8_t img_packed = (uint8_t)(0x80u | (uint8_t)(pal.table_bits - 1));
    gif_buf_put_u8(&enc->out, 0x2Cu);
    gif_buf_put_u16_le(&enc->out, (uint16_t)dx);
    gif_buf_put_u16_le(&enc->out, (uint16_t)dy);
    gif_buf_put_u16_le(&enc->out, (uint16_t)dw);
    gif_buf_put_u16_le(&enc->out, (uint16_t)dh);
    gif_buf_put_u8(&enc->out, img_packed);
    gif_buf_write(&enc->out, pal.rgb, (size_t)pal.table_size * 3u);

    if (!gif_lzw_encode(&enc->out, enc->index_scratch, (size_t)dw * (size_t)dh, pal.min_code_size)) {
        return GIF_ERR_OUT_OF_MEMORY;
    }

    /* Reserve 1 byte for the mandatory 0x3B trailer so final file is strictly <= max_output_bytes. */
    if (enc->max_output_bytes > 0u &&
        enc->stats.frames_written > 0u &&
        (uint64_t)enc->out.size + 1u > enc->max_output_bytes) {
        enc->out.size = saved_size;
        enc->stats.hit_size_limit = 1;
        enc->stats.output_bytes = (uint64_t)saved_size;
        return GIF_ERR_SIZE_LIMIT;
    }

    enc->stats.frames_written++;
    enc->stats.total_delay_cs += delay_cs;
    enc->stats.output_bytes = (uint64_t)enc->out.size;
    return enc->out.oom ? GIF_ERR_OUT_OF_MEMORY : GIF_OK;
}

gif_encoder* gif_encoder_create(const gif_encoder_options* options) {
    gif_encoder* enc;
    size_t pixel_count;
    size_t frame_bytes;

    if (!options || options->width <= 0 || options->height <= 0 ||
        options->width > 16384 || options->height > 16384) {
        return NULL;
    }

    enc = (gif_encoder*)calloc(1, sizeof(gif_encoder));
    if (!enc) {
        return NULL;
    }
    enc->width = options->width;
    enc->height = options->height;
    enc->loop_count = options->loop_count;
    enc->max_output_bytes = options->max_output_bytes;

    pixel_count = (size_t)options->width * (size_t)options->height;
    frame_bytes = pixel_count * 4u;
    enc->committed_bgra = (uint8_t*)malloc(frame_bytes);
    enc->pending_bgra = (uint8_t*)malloc(frame_bytes);
    enc->index_scratch = (uint8_t*)malloc(pixel_count);

    if (!enc->committed_bgra || !enc->pending_bgra || !enc->index_scratch) {
        gif_encoder_destroy(enc);
        return NULL;
    }

    write_gif_header(enc);
    if (enc->out.oom) {
        gif_encoder_destroy(enc);
        return NULL;
    }
    enc->stats.output_bytes = (uint64_t)enc->out.size;
    return enc;
}

void gif_encoder_destroy(gif_encoder* enc) {
    if (!enc) {
        return;
    }
    gif_buf_free(&enc->out);
    free(enc->committed_bgra);
    free(enc->pending_bgra);
    free(enc->index_scratch);
    free(enc);
}

gif_result gif_encoder_add_frame(
    gif_encoder* enc,
    const uint8_t* bgra,
    int32_t stride_bytes,
    uint32_t timestamp_ms) {
    if (!enc || !bgra || stride_bytes < enc->width * 4) {
        return GIF_ERR_INVALID_ARG;
    }
    if (enc->finished) {
        return GIF_ERR_FINISHED;
    }

    if (enc->stats.hit_size_limit) {
        return GIF_ERR_SIZE_LIMIT;
    }

    enc->stats.frames_submitted++;

    if (!enc->has_pending) {
        copy_bgra_packed(enc->pending_bgra, bgra, enc->width, enc->height, stride_bytes);
        enc->has_pending = 1;
        enc->first_ts_ms = timestamp_ms;
        enc->pending_start_ms = timestamp_ms;
        enc->last_ts_ms = timestamp_ms;
        return GIF_OK;
    }

    const uint32_t safe_ts = (timestamp_ms < enc->last_ts_ms) ? enc->last_ts_ms : timestamp_ms;

    if (frames_rgb_equal(enc->pending_bgra, bgra, enc->width, enc->height, stride_bytes)) {
        enc->stats.frames_merged++;
        enc->last_ts_ms = safe_ts;
        return GIF_OK;
    }

    const gif_result res = encode_pending_frame(enc, safe_ts);
    if (res != GIF_OK) {
        return res;
    }

    /* O(1) swap: previously pending frame becomes the committed canvas reference. */
    uint8_t* tmp = enc->committed_bgra;
    enc->committed_bgra = enc->pending_bgra;
    enc->pending_bgra = tmp;

    copy_bgra_packed(enc->pending_bgra, bgra, enc->width, enc->height, stride_bytes);
    enc->pending_start_ms = safe_ts;
    enc->last_ts_ms = safe_ts;
    return GIF_OK;
}

gif_result gif_encoder_finish(gif_encoder* enc, uint32_t end_timestamp_ms) {
    if (!enc) {
        return GIF_ERR_INVALID_ARG;
    }
    if (enc->finished) {
        return GIF_ERR_FINISHED;
    }

    if (enc->has_pending && !enc->stats.hit_size_limit) {
        uint32_t final_ts = end_timestamp_ms;
        if (final_ts < enc->last_ts_ms + 20u) {
            final_ts = enc->last_ts_ms + 20u;
        }
        const gif_result res = encode_pending_frame(enc, final_ts);
        if (res != GIF_OK && res != GIF_ERR_SIZE_LIMIT) {
            return res;
        }
        enc->has_pending = 0;
    }

    gif_buf_put_u8(&enc->out, 0x3Bu); /* GIF89a Trailer */
    enc->finished = 1;
    enc->stats.output_bytes = (uint64_t)enc->out.size;
    return enc->out.oom ? GIF_ERR_OUT_OF_MEMORY : GIF_OK;
}

const uint8_t* gif_encoder_data(const gif_encoder* enc, size_t* out_size) {
    if (!enc) {
        if (out_size) *out_size = 0;
        return NULL;
    }
    if (out_size) {
        *out_size = enc->out.size;
    }
    return enc->out.data;
}

void gif_encoder_get_stats(const gif_encoder* enc, gif_encoder_stats* out_stats) {
    if (!enc || !out_stats) {
        return;
    }
    *out_stats = enc->stats;
}
