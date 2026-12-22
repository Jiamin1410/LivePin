#ifndef LIVEPIN_GIF_INTERNAL_H_
#define LIVEPIN_GIF_INTERNAL_H_

#include <stddef.h>
#include <stdint.h>

typedef struct gif_buf {
    uint8_t* data;
    size_t size;
    size_t cap;
    int oom;
} gif_buf;

typedef struct gif_palette_result {
    uint8_t rgb[256 * 3];
    int color_count;       /* number of opaque entries [0 .. color_count-1] */
    int trans_index;       /* -1 if opaque frame, otherwise index of transparent color */
    int table_bits;        /* 1..8 => table_size = 1 << table_bits */
    int table_size;        /* power of 2 in [2..256] */
    int min_code_size;     /* max(2, table_bits) */
} gif_palette_result;

int gif_buf_reserve(gif_buf* b, size_t extra);
void gif_buf_put_u8(gif_buf* b, uint8_t v);
void gif_buf_put_u16_le(gif_buf* b, uint16_t v);
void gif_buf_write(gif_buf* b, const uint8_t* src, size_t len);
void gif_buf_free(gif_buf* b);

/*
 * Quantizes the dirty sub-rectangle [dx..dx+dw, dy..dy+dh) of `cur_bgra` into `out_indices`
 * (size dw * dh). If `prev_bgra` is non-NULL, pixels whose RGB matches `prev_bgra` are mapped
 * to `out_pal->trans_index`. Returns 1 on success, 0 on OOM.
 */
int gif_quantize_subrect(
    const uint8_t* cur_bgra,
    const uint8_t* prev_bgra,
    int32_t frame_w,
    int32_t dx,
    int32_t dy,
    int32_t dw,
    int32_t dh,
    uint8_t* out_indices,
    gif_palette_result* out_pal);

/* Encodes `indices` (count = dw * dh) with GIF LZW (including min_code_size byte + sub-blocks). */
int gif_lzw_encode(
    gif_buf* out,
    const uint8_t* indices,
    size_t count,
    int min_code_size);

#endif /* LIVEPIN_GIF_INTERNAL_H_ */
