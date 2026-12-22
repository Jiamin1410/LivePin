#include "gif_internal.h"

#include <stdlib.h>
#include <string.h>

#define LZW_HT_SIZE 8192u
#define LZW_HT_MASK (LZW_HT_SIZE - 1u)
#define LZW_MAX_CODE 4096u

typedef struct lzw_bit_writer {
    gif_buf* out;
    uint32_t bit_buf;
    int bit_count;
    uint8_t block[255];
    uint8_t block_len;
} lzw_bit_writer;

static void bw_flush_block(lzw_bit_writer* bw) {
    if (bw->block_len > 0) {
        gif_buf_put_u8(bw->out, bw->block_len);
        gif_buf_write(bw->out, bw->block, bw->block_len);
        bw->block_len = 0;
    }
}

static void bw_put_code(lzw_bit_writer* bw, uint32_t code, int code_size) {
    bw->bit_buf |= (code << bw->bit_count);
    bw->bit_count += code_size;
    while (bw->bit_count >= 8) {
        bw->block[bw->block_len++] = (uint8_t)(bw->bit_buf & 0xFFu);
        bw->bit_buf >>= 8;
        bw->bit_count -= 8;
        if (bw->block_len == 255u) {
            bw_flush_block(bw);
        }
    }
}

static void bw_finish(lzw_bit_writer* bw) {
    if (bw->bit_count > 0) {
        bw->block[bw->block_len++] = (uint8_t)(bw->bit_buf & 0xFFu);
        bw->bit_buf = 0;
        bw->bit_count = 0;
    }
    bw_flush_block(bw);
    gif_buf_put_u8(bw->out, 0u); /* sub-block terminator */
}

int gif_lzw_encode(
    gif_buf* out,
    const uint8_t* indices,
    size_t count,
    int min_code_size) {
    uint32_t* ht_key;
    uint16_t* ht_code;
    uint32_t* ht_gen;
    uint32_t gen = 1u;
    const uint32_t clear_code = 1u << min_code_size;
    const uint32_t eoi_code = clear_code + 1u;
    uint32_t next_code = eoi_code + 1u;
    int code_size = min_code_size + 1;
    lzw_bit_writer bw;
    uint32_t prefix;
    size_t i;

    if (min_code_size < 2 || min_code_size > 8) {
        return 0;
    }

    ht_key = (uint32_t*)malloc(LZW_HT_SIZE * sizeof(uint32_t));
    ht_code = (uint16_t*)malloc(LZW_HT_SIZE * sizeof(uint16_t));
    ht_gen = (uint32_t*)calloc(LZW_HT_SIZE, sizeof(uint32_t));
    if (!ht_key || !ht_code || !ht_gen) {
        free(ht_key);
        free(ht_code);
        free(ht_gen);
        out->oom = 1;
        return 0;
    }

    gif_buf_put_u8(out, (uint8_t)min_code_size);
    memset(&bw, 0, sizeof(bw));
    bw.out = out;

    bw_put_code(&bw, clear_code, code_size);

    if (count > 0) {
        prefix = indices[0];
        for (i = 1; i < count; ++i) {
            const uint8_t k = indices[i];
            const uint32_t key = (prefix << 8) | (uint32_t)k;
            uint32_t slot = ((key * 2654435761u) >> 19) & LZW_HT_MASK;
            int found = 0;

            while (ht_gen[slot] == gen) {
                if (ht_key[slot] == key) {
                    prefix = ht_code[slot];
                    found = 1;
                    break;
                }
                slot = (slot + 1u) & LZW_HT_MASK;
            }

            if (!found) {
                bw_put_code(&bw, prefix, code_size);
                if (next_code < LZW_MAX_CODE) {
                    /* Match GIF89a decoder timing: widen after emitting code when table fills current width. */
                    if (next_code == (1u << code_size) && code_size < 12) {
                        code_size++;
                    }
                    ht_key[slot] = key;
                    ht_code[slot] = (uint16_t)next_code;
                    ht_gen[slot] = gen;
                    next_code++;
                } else {
                    bw_put_code(&bw, clear_code, code_size);
                    code_size = min_code_size + 1;
                    next_code = eoi_code + 1u;
                    gen++;
                    if (gen == 0u) {
                        memset(ht_gen, 0, LZW_HT_SIZE * sizeof(uint32_t));
                        gen = 1u;
                    }
                }
                prefix = k;
            }
        }
        bw_put_code(&bw, prefix, code_size);
    }

    bw_put_code(&bw, eoi_code, code_size);
    bw_finish(&bw);

    free(ht_key);
    free(ht_code);
    free(ht_gen);
    return !out->oom;
}
