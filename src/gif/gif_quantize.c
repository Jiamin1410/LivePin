#include "gif_internal.h"

#include <stdlib.h>
#include <string.h>

#define EXACT_HT_SIZE 1024u
#define EXACT_HT_MASK (EXACT_HT_SIZE - 1u)
#define HIST_SIZE 32768u

typedef struct mc_box {
    uint32_t start;
    uint32_t end;
    uint32_t pixel_count;
    uint8_t rmin, rmax;
    uint8_t gmin, gmax;
    uint8_t bmin, bmax;
} mc_box;

static inline uint32_t pack_rgb24(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint16_t pack_rgb555(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r >> 3) << 10) | ((uint16_t)(g >> 3) << 5) | (uint16_t)(b >> 3));
}

static inline uint32_t hash_rgb24(uint32_t rgb) {
    return ((rgb * 2654435761u) >> 22) & EXACT_HT_MASK;
}

static void finalize_palette_layout(gif_palette_result* pal, int opaque_count, int need_trans) {
    int total;
    int bits = 1;
    if (opaque_count < 1) {
        pal->rgb[0] = 0;
        pal->rgb[1] = 0;
        pal->rgb[2] = 0;
        opaque_count = 1;
    }
    pal->color_count = opaque_count;
    if (need_trans) {
        pal->trans_index = opaque_count;
        pal->rgb[opaque_count * 3 + 0] = 0;
        pal->rgb[opaque_count * 3 + 1] = 0;
        pal->rgb[opaque_count * 3 + 2] = 0;
        total = opaque_count + 1;
    } else {
        pal->trans_index = -1;
        total = opaque_count;
    }
    while ((1 << bits) < total && bits < 8) {
        bits++;
    }
    pal->table_bits = bits;
    pal->table_size = 1 << bits;
    pal->min_code_size = (bits < 2) ? 2 : bits;
}

/* Fast lossless exact-palette path when distinct colors <= max_colors (common on UI captures). */
static int try_exact_palette(
    const uint8_t* cur_bgra,
    const uint8_t* prev_bgra,
    int32_t frame_w,
    int32_t dx,
    int32_t dy,
    int32_t dw,
    int32_t dh,
    int max_colors,
    int need_trans,
    uint8_t* out_indices,
    gif_palette_result* out_pal) {
    uint32_t ht_key[EXACT_HT_SIZE];
    int16_t ht_val[EXACT_HT_SIZE];
    int count = 0;
    int32_t row, col;

    memset(ht_val, -1, sizeof(ht_val));

    for (row = 0; row < dh; ++row) {
        const size_t row_off = (size_t)(dy + row) * (size_t)frame_w + (size_t)dx;
        const uint8_t* c = cur_bgra + row_off * 4u;
        const uint8_t* p = prev_bgra ? (prev_bgra + row_off * 4u) : NULL;
        uint8_t* dst = out_indices + (size_t)row * (size_t)dw;

        for (col = 0; col < dw; ++col) {
            const uint8_t b = c[col * 4 + 0];
            const uint8_t g = c[col * 4 + 1];
            const uint8_t r = c[col * 4 + 2];
            if (p != NULL &&
                b == p[col * 4 + 0] &&
                g == p[col * 4 + 1] &&
                r == p[col * 4 + 2]) {
                dst[col] = 255u; /* placeholder replaced with trans_index below */
                continue;
            }
            const uint32_t rgb = pack_rgb24(r, g, b);
            uint32_t slot = hash_rgb24(rgb);
            int idx = -1;
            while (ht_val[slot] >= 0) {
                if (ht_key[slot] == rgb) {
                    idx = (int)ht_val[slot];
                    break;
                }
                slot = (slot + 1u) & EXACT_HT_MASK;
            }
            if (idx < 0) {
                if (count >= max_colors) {
                    return 0; /* > max_colors distinct colors -> fall back to median-cut */
                }
                idx = count++;
                ht_key[slot] = rgb;
                ht_val[slot] = (int16_t)idx;
                out_pal->rgb[idx * 3 + 0] = r;
                out_pal->rgb[idx * 3 + 1] = g;
                out_pal->rgb[idx * 3 + 2] = b;
            }
            dst[col] = (uint8_t)idx;
        }
    }

    finalize_palette_layout(out_pal, count, need_trans);
    if (need_trans) {
        const uint8_t tidx = (uint8_t)out_pal->trans_index;
        for (row = 0; row < dh; ++row) {
            const size_t row_off = (size_t)(dy + row) * (size_t)frame_w + (size_t)dx;
            const uint8_t* c = cur_bgra + row_off * 4u;
            const uint8_t* p = prev_bgra + row_off * 4u;
            uint8_t* dst = out_indices + (size_t)row * (size_t)dw;
            for (col = 0; col < dw; ++col) {
                if (c[col * 4 + 0] == p[col * 4 + 0] &&
                    c[col * 4 + 1] == p[col * 4 + 1] &&
                    c[col * 4 + 2] == p[col * 4 + 2]) {
                    dst[col] = tidx;
                }
            }
        }
    }
    return 1;
}

static void update_box_bounds(mc_box* box, const uint16_t* bins, const uint32_t* counts) {
    uint8_t rmin = 31, rmax = 0, gmin = 31, gmax = 0, bmin = 31, bmax = 0;
    uint32_t total = 0;
    uint32_t i;
    for (i = box->start; i < box->end; ++i) {
        const uint16_t bin = bins[i];
        const uint8_t r = (uint8_t)((bin >> 10) & 31u);
        const uint8_t g = (uint8_t)((bin >> 5) & 31u);
        const uint8_t b = (uint8_t)(bin & 31u);
        if (r < rmin) rmin = r;
        if (r > rmax) rmax = r;
        if (g < gmin) gmin = g;
        if (g > gmax) gmax = g;
        if (b < bmin) bmin = b;
        if (b > bmax) bmax = b;
        total += counts[bin];
    }
    box->rmin = rmin;
    box->rmax = rmax;
    box->gmin = gmin;
    box->gmax = gmax;
    box->bmin = bmin;
    box->bmax = bmax;
    box->pixel_count = total;
}

/* Linear-time O(N) 32-bucket counting sort of `bins[start..end)` along channel axis 0=R,1=G,2=B. */
static void sort_bins_by_axis(uint16_t* bins, uint16_t* scratch, uint32_t start, uint32_t end, int axis) {
    uint32_t bucket_cnt[32];
    uint32_t bucket_pos[32];
    uint32_t i;
    const int shift = (axis == 0) ? 10 : ((axis == 1) ? 5 : 0);

    memset(bucket_cnt, 0, sizeof(bucket_cnt));
    for (i = start; i < end; ++i) {
        bucket_cnt[(bins[i] >> shift) & 31u]++;
    }
    bucket_pos[0] = 0;
    for (i = 1; i < 32u; ++i) {
        bucket_pos[i] = bucket_pos[i - 1] + bucket_cnt[i - 1];
    }
    for (i = start; i < end; ++i) {
        const uint32_t k = (bins[i] >> shift) & 31u;
        scratch[bucket_pos[k]++] = bins[i];
    }
    memcpy(bins + start, scratch, (size_t)(end - start) * sizeof(uint16_t));
}

static int quantize_median_cut(
    const uint8_t* cur_bgra,
    const uint8_t* prev_bgra,
    int32_t frame_w,
    int32_t dx,
    int32_t dy,
    int32_t dw,
    int32_t dh,
    int max_colors,
    int need_trans,
    uint8_t* out_indices,
    gif_palette_result* out_pal) {
    uint32_t* counts = (uint32_t*)calloc(HIST_SIZE, sizeof(uint32_t));
    uint64_t* sum_r = (uint64_t*)calloc(HIST_SIZE, sizeof(uint64_t));
    uint64_t* sum_g = (uint64_t*)calloc(HIST_SIZE, sizeof(uint64_t));
    uint64_t* sum_b = (uint64_t*)calloc(HIST_SIZE, sizeof(uint64_t));
    uint16_t* bins = (uint16_t*)malloc(HIST_SIZE * sizeof(uint16_t));
    uint16_t* scratch = (uint16_t*)malloc(HIST_SIZE * sizeof(uint16_t));
    uint8_t* lut = (uint8_t*)malloc(HIST_SIZE * sizeof(uint8_t));
    mc_box boxes[256];
    uint32_t active_bins = 0;
    int box_count = 0;
    int32_t row, col;
    uint32_t i;

    if (!counts || !sum_r || !sum_g || !sum_b || !bins || !scratch || !lut) {
        free(counts);
        free(sum_r);
        free(sum_g);
        free(sum_b);
        free(bins);
        free(scratch);
        free(lut);
        return 0;
    }

    for (row = 0; row < dh; ++row) {
        const size_t row_off = (size_t)(dy + row) * (size_t)frame_w + (size_t)dx;
        const uint8_t* c = cur_bgra + row_off * 4u;
        const uint8_t* p = prev_bgra ? (prev_bgra + row_off * 4u) : NULL;
        for (col = 0; col < dw; ++col) {
            const uint8_t b = c[col * 4 + 0];
            const uint8_t g = c[col * 4 + 1];
            const uint8_t r = c[col * 4 + 2];
            if (p != NULL &&
                b == p[col * 4 + 0] &&
                g == p[col * 4 + 1] &&
                r == p[col * 4 + 2]) {
                continue;
            }
            const uint16_t bin = pack_rgb555(r, g, b);
            counts[bin]++;
            sum_r[bin] += r;
            sum_g[bin] += g;
            sum_b[bin] += b;
        }
    }

    for (i = 0; i < HIST_SIZE; ++i) {
        if (counts[i] > 0) {
            bins[active_bins++] = (uint16_t)i;
        }
    }

    if (active_bins > 0) {
        boxes[0].start = 0;
        boxes[0].end = active_bins;
        update_box_bounds(&boxes[0], bins, counts);
        box_count = 1;

        while (box_count < max_colors) {
            int best = -1;
            uint64_t best_score = 0;
            int bi;
            for (bi = 0; bi < box_count; ++bi) {
                if (boxes[bi].end - boxes[bi].start < 2u) {
                    continue;
                }
                const uint32_t dr = (uint32_t)(boxes[bi].rmax - boxes[bi].rmin);
                const uint32_t dg = (uint32_t)(boxes[bi].gmax - boxes[bi].gmin);
                const uint32_t db = (uint32_t)(boxes[bi].bmax - boxes[bi].bmin);
                uint32_t max_d = dr;
                if (dg > max_d) max_d = dg;
                if (db > max_d) max_d = db;
                /* Weight perceptual spread by pixel population to preserve both gradients and accents. */
                const uint64_t score = (uint64_t)(max_d + 1u) * (uint64_t)(max_d + 1u) * (uint64_t)boxes[bi].pixel_count;
                if (score > best_score) {
                    best_score = score;
                    best = bi;
                }
            }
            if (best < 0) {
                break;
            }

            const uint32_t dr = (uint32_t)(boxes[best].rmax - boxes[best].rmin);
            const uint32_t dg = (uint32_t)(boxes[best].gmax - boxes[best].gmin);
            const uint32_t db = (uint32_t)(boxes[best].bmax - boxes[best].bmin);
            int axis = 0;
            if (dg >= dr && dg >= db) axis = 1;
            else if (db >= dr && db >= dg) axis = 2;

            sort_bins_by_axis(bins, scratch, boxes[best].start, boxes[best].end, axis);

            const uint32_t half = boxes[best].pixel_count / 2u;
            uint32_t acc = 0;
            uint32_t split = boxes[best].start + 1u;
            for (i = boxes[best].start; i < boxes[best].end - 1u; ++i) {
                acc += counts[bins[i]];
                if (acc >= half) {
                    split = i + 1u;
                    break;
                }
            }

            boxes[box_count].start = split;
            boxes[box_count].end = boxes[best].end;
            boxes[best].end = split;
            update_box_bounds(&boxes[best], bins, counts);
            update_box_bounds(&boxes[box_count], bins, counts);
            box_count++;
        }

        for (int bi = 0; bi < box_count; ++bi) {
            uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (i = boxes[bi].start; i < boxes[bi].end; ++i) {
                const uint16_t bin = bins[i];
                sr += sum_r[bin];
                sg += sum_g[bin];
                sb += sum_b[bin];
                cnt += counts[bin];
                lut[bin] = (uint8_t)bi;
            }
            if (cnt == 0) cnt = 1;
            out_pal->rgb[bi * 3 + 0] = (uint8_t)((sr + cnt / 2u) / cnt);
            out_pal->rgb[bi * 3 + 1] = (uint8_t)((sg + cnt / 2u) / cnt);
            out_pal->rgb[bi * 3 + 2] = (uint8_t)((sb + cnt / 2u) / cnt);
        }
    }

    finalize_palette_layout(out_pal, box_count, need_trans);

    const uint8_t tidx = need_trans ? (uint8_t)out_pal->trans_index : 0u;
    for (row = 0; row < dh; ++row) {
        const size_t row_off = (size_t)(dy + row) * (size_t)frame_w + (size_t)dx;
        const uint8_t* c = cur_bgra + row_off * 4u;
        const uint8_t* p = prev_bgra ? (prev_bgra + row_off * 4u) : NULL;
        uint8_t* dst = out_indices + (size_t)row * (size_t)dw;
        for (col = 0; col < dw; ++col) {
            const uint8_t b = c[col * 4 + 0];
            const uint8_t g = c[col * 4 + 1];
            const uint8_t r = c[col * 4 + 2];
            if (p != NULL &&
                b == p[col * 4 + 0] &&
                g == p[col * 4 + 1] &&
                r == p[col * 4 + 2]) {
                dst[col] = tidx;
            } else {
                dst[col] = lut[pack_rgb555(r, g, b)];
            }
        }
    }

    free(counts);
    free(sum_r);
    free(sum_g);
    free(sum_b);
    free(bins);
    free(scratch);
    free(lut);
    return 1;
}

int gif_quantize_subrect(
    const uint8_t* cur_bgra,
    const uint8_t* prev_bgra,
    int32_t frame_w,
    int32_t dx,
    int32_t dy,
    int32_t dw,
    int32_t dh,
    uint8_t* out_indices,
    gif_palette_result* out_pal) {
    const int need_trans = (prev_bgra != NULL) ? 1 : 0;
    const int max_colors = need_trans ? 255 : 256;
    memset(out_pal, 0, sizeof(*out_pal));

    if (try_exact_palette(
            cur_bgra, prev_bgra, frame_w, dx, dy, dw, dh,
            max_colors, need_trans, out_indices, out_pal)) {
        return 1;
    }
    return quantize_median_cut(
        cur_bgra, prev_bgra, frame_w, dx, dy, dw, dh,
        max_colors, need_trans, out_indices, out_pal);
}
