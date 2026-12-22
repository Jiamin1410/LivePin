#ifndef LIVEPIN_GIF_GIF_ENCODER_H_
#define LIVEPIN_GIF_GIF_ENCODER_H_

/*
 * Pure C11 incremental animated GIF89a encoder.
 *
 * - Identical consecutive frames are merged (previous frame's delay is extended).
 * - Only the dirty bounding rectangle versus the previous source frame is encoded.
 * - Unchanged pixels inside the dirty rectangle become transparent (disposal = 1).
 * - Exact palette when <= 255/256 distinct colors, otherwise RGB555 median-cut.
 * - Timestamps are in milliseconds; delays are derived without cumulative drift.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gif_encoder gif_encoder;

typedef enum gif_result {
    GIF_OK = 0,
    GIF_ERR_INVALID_ARG = 1,
    GIF_ERR_OUT_OF_MEMORY = 2,
    GIF_ERR_FINISHED = 3,
    GIF_ERR_SIZE_LIMIT = 4
} gif_result;

typedef struct gif_encoder_options {
    int32_t width;
    int32_t height;
    /* 0 = loop forever (NETSCAPE2.0), N = repeat N times, -1 = no loop extension. */
    int32_t loop_count;
    /* 0 = unlimited; otherwise strictly caps final GIF byte size (including trailer) <= limit. */
    uint64_t max_output_bytes;
} gif_encoder_options;

typedef struct gif_encoder_stats {
    uint32_t frames_submitted;
    uint32_t frames_written;
    uint32_t frames_merged;
    uint32_t total_delay_cs;
    uint64_t output_bytes;
    int hit_size_limit;
} gif_encoder_stats;

gif_encoder* gif_encoder_create(const gif_encoder_options* options);
void gif_encoder_destroy(gif_encoder* enc);

/* bgra: top-down 32-bit B,G,R,X pixels; stride_bytes >= width * 4. */
gif_result gif_encoder_add_frame(
    gif_encoder* enc,
    const uint8_t* bgra,
    int32_t stride_bytes,
    uint32_t timestamp_ms);

/* Flushes the pending frame (displayed until end_timestamp_ms) and writes the trailer. */
gif_result gif_encoder_finish(gif_encoder* enc, uint32_t end_timestamp_ms);

/* Valid after finish (or at any time for partial inspection). */
const uint8_t* gif_encoder_data(const gif_encoder* enc, size_t* out_size);
void gif_encoder_get_stats(const gif_encoder* enc, gif_encoder_stats* out_stats);

#ifdef __cplusplus
}
#endif

#endif /* LIVEPIN_GIF_GIF_ENCODER_H_ */
