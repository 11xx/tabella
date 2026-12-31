#include "lossy_predict.h"

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    S = TAB_WORK_STRIDE,
    AROUND = 16, /* pixels around a small block, from the lowest one to the left to the last one above */
};

/*
 * Each pixel of a small block is a mean of two or three of the pixels around it. This says which: from 0 on the mean of
 * three with that one in the middle, from 16 on the mean of that one and the next, and MEAN that of all.
 */
enum {
    MEAN = 31,
};
static const uint8_t picks[TAB_BLOCK_MODES][16] = {
    [TAB_MODE_MEAN] = {MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN, MEAN},
    [TAB_MODE_DOWN] = {7, 8, 9, 10, 7, 8, 9, 10, 7, 8, 9, 10, 7, 8, 9, 10},
    [TAB_MODE_ACROSS] = {5, 5, 5, 5, 4, 4, 4, 4, 3, 3, 3, 3, 2, 2, 2, 2},
    [TAB_MODE_DOWN_LEFT] = {8, 9, 10, 11, 9, 10, 11, 12, 10, 11, 12, 13, 11, 12, 13, 14},
    [TAB_MODE_DOWN_RIGHT] = {6, 7, 8, 9, 5, 6, 7, 8, 4, 5, 6, 7, 3, 4, 5, 6},
    [TAB_MODE_STEEP_RIGHT] = {22, 23, 24, 25, 6, 7, 8, 9, 5, 22, 23, 24, 4, 6, 7, 8},
    [TAB_MODE_STEEP_LEFT] = {23, 24, 25, 26, 8, 9, 10, 11, 24, 25, 26, 12, 9, 10, 11, 13},
    [TAB_MODE_FLAT_DOWN] = {21, 6, 7, 8, 20, 5, 21, 6, 19, 4, 20, 5, 18, 3, 19, 4},
    [TAB_MODE_FLAT_UP] = {20, 4, 19, 3, 19, 3, 18, 2, 18, 2, 1, 1, 1, 1, 1, 1},
};

static uint8_t byte_of(int32_t value) {
    return (uint8_t)((value < 0) ? 0 : (value > 255) ? 255 : value);
}

static void slope(uint8_t *p, uint32_t side) {
    const int32_t corner = p[-S - 1];
    for (uint32_t y = 0; y < side; ++y, p += S) {
        const int32_t more = p[-1] - corner;
        const uint8_t *above = p - (size_t)(y + 1U) * S;
        for (uint32_t x = 0; x < side; ++x) {
            p[x] = byte_of(above[x] + more);
        }
    }
}

static uint8_t mean_around(const uint8_t *p, uint32_t side, bool has_above, bool has_left) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < side; ++i) {
        sum += (has_above ? p[(ptrdiff_t)i - S] : 0U) + (has_left ? p[(ptrdiff_t)(i * S) - 1] : 0U);
    }
    const uint32_t count = side * ((uint32_t)has_above + has_left);
    return (uint8_t)((count == 0U) ? 128U : (sum + count / 2U) / count);
}

static void guess_large(uint8_t *p, uint32_t side, uint32_t mode, bool has_above, bool has_left) {
    if (mode == TAB_MODE_SLOPE) {
        slope(p, side);
        return;
    }
    const uint8_t mean = (mode == TAB_MODE_MEAN) ? mean_around(p, side, has_above, has_left) : 0U;
    for (uint32_t y = 0; y < side; ++y) {
        uint8_t *row = p + (size_t)y * S;
        if (mode == TAB_MODE_DOWN) {
            memcpy(row, p - S, side);
        } else {
            memset(row, (mode == TAB_MODE_ACROSS) ? row[-1] : mean, side);
        }
    }
}

/* The pixels around p: the lowest to the left three times, up to the corner, and those above with the last twice. */
static inline void look_around(const uint8_t *p, uint8_t around[AROUND]) {
    around[0] = around[1] = around[2] = p[3 * S - 1];
    around[3] = p[2 * S - 1];
    around[4] = p[S - 1];
    around[5] = p[-1];
    memcpy(around + 6, p - S - 1, 9);
    around[15] = around[14];
}

static void guess_small(uint8_t *p, uint32_t mode) {
    if (mode == TAB_MODE_SLOPE) {
        slope(p, 4);
        return;
    }
    uint8_t around[AROUND];
    look_around(p, around);
    uint8_t made[32] = {0};
    uint32_t sum = 4;
    for (uint32_t i = 1; i < AROUND - 1U; ++i) {
        made[i] = (uint8_t)((around[i - 1U] + 2U * around[i] + around[i + 1U] + 2U) >> 2U);
        made[16U + i] = (uint8_t)((around[i] + around[i + 1U] + 1U) >> 1U);
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        sum += (uint32_t)around[2U + i] + around[7U + i];
    }
    made[MEAN] = (uint8_t)(sum >> 3U);
    for (uint32_t i = 0; i < 16U; ++i) {
        p[i / 4U * S + i % 4U] = made[picks[mode][i]];
    }
}

/* One dimension of the cosine transform backwards, on every step-th number. Sums keep 16 bits. RFC 6386 only says so of
 * what is stored, which is the same for all coefficients that come from pixels. */
static void turn(const int16_t *in, uint32_t step, int16_t out[4]) {
    const int32_t a = in[0] + in[2U * step];
    const int32_t b = in[0] - in[2U * step];
    const int32_t c = ((in[step] * 35468) >> 16) - (in[3U * step] + ((in[3U * step] * 20091) >> 16));
    const int32_t d = in[step] + ((in[step] * 20091) >> 16) + ((in[3U * step] * 35468) >> 16);
    out[0] = (int16_t)(a + d);
    out[1] = (int16_t)(b + c);
    out[2] = (int16_t)(b - c);
    out[3] = (int16_t)(a - d);
}

static void add_small(uint8_t *p, int16_t in[16]) {
    int16_t half[16];
    for (uint32_t x = 0; x < 4U; ++x) {
        turn(in + x, 4, half + (size_t)x * 4U);
    }
    for (uint32_t y = 0; y < 4U; ++y) {
        int16_t made[4];
        turn(half + y, 4, made);
        for (uint32_t x = 0; x < 4U; ++x) {
            uint8_t *to = p + (size_t)y * S + x;
            *to = byte_of(*to + ((int16_t)(made[x] + 4) >> 3));
        }
    }
    memset(in, 0, 16U * sizeof *in);
}

static uint32_t small_at(uint32_t i) {
    return i / 4U * 4U * S + i % 4U * 4U;
}

static void rebuild_plainly(uint8_t *work, const tab_lossy_block *m, int16_t *in, bool has_above, bool has_left) {
    uint8_t *luma = work + TAB_WORK_LUMA;
    if (m->luma != TAB_MODE_SMALL) {
        guess_large(luma, 16, m->luma, has_above, has_left);
    }
    for (uint32_t i = 0; i < 16U; ++i) {
        uint8_t *p = luma + small_at(i);
        if (m->luma == TAB_MODE_SMALL) {
            guess_small(p, m->small[i]);
        }
        if (m->filled[i] != 0U) {
            add_small(p, in + (size_t)i * 16U);
        }
    }
    guess_large(work + TAB_WORK_U, 8, m->chroma, has_above, has_left);
    guess_large(work + TAB_WORK_V, 8, m->chroma, has_above, has_left);
    for (uint32_t i = 16; i < TAB_SMALL_BLOCKS; ++i) {
        if (m->filled[i] != 0U) {
            uint8_t *plane = work + (i < 20U ? TAB_WORK_U : TAB_WORK_V);
            add_small(plane + (size_t)(i / 2U % 2U) * 4U * S + (size_t)(i % 2U) * 4U, in + (size_t)i * 16U);
        }
    }
}

#if TAB_X86

/* Loads and stores that need no alignment. */
static inline TAB_AVX2 __m128i load_16(const uint8_t *p) {
    return _mm_loadu_si128((const __m128i *)(const void *)p);
}

static inline TAB_AVX2 __m128i load_8(const uint8_t *p) {
    return _mm_loadl_epi64((const __m128i *)(const void *)p);
}

static inline TAB_AVX2 uint32_t load_4(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, 4);
    return value;
}

/* Small blocks side by side: their first rows, then their second ones and so on. */
typedef struct four {
    __m256i row[4];
} four;

/* One dimension of the cosine transform backwards, over the rows. */
static inline TAB_AVX2 four turn_rows(four in) {
    const __m256i most = _mm256_set1_epi16(20091);
    const __m256i some = _mm256_set1_epi16(35468 - 65536);
    const __m256i *r = in.row;
    const __m256i a = _mm256_add_epi16(r[0], r[2]);
    const __m256i b = _mm256_sub_epi16(r[0], r[2]);
    const __m256i c = _mm256_sub_epi16(_mm256_add_epi16(r[1], _mm256_mulhi_epi16(r[1], some)),
                                       _mm256_add_epi16(r[3], _mm256_mulhi_epi16(r[3], most)));
    const __m256i d = _mm256_add_epi16(_mm256_add_epi16(r[1], _mm256_mulhi_epi16(r[1], most)),
                                       _mm256_add_epi16(r[3], _mm256_mulhi_epi16(r[3], some)));
    return (four){{_mm256_add_epi16(a, d), _mm256_add_epi16(b, c), _mm256_sub_epi16(b, c), _mm256_sub_epi16(a, d)}};
}

/* Makes rows of columns in each of the blocks. */
static inline TAB_AVX2 four flip(four in) {
    const __m256i a = _mm256_unpacklo_epi16(in.row[0], in.row[1]);
    const __m256i b = _mm256_unpackhi_epi16(in.row[0], in.row[1]);
    const __m256i c = _mm256_unpacklo_epi16(in.row[2], in.row[3]);
    const __m256i d = _mm256_unpackhi_epi16(in.row[2], in.row[3]);
    const __m256i e = _mm256_unpacklo_epi32(a, c);
    const __m256i f = _mm256_unpackhi_epi32(a, c);
    const __m256i g = _mm256_unpacklo_epi32(b, d);
    const __m256i h = _mm256_unpackhi_epi32(b, d);
    return (four){{_mm256_unpacklo_epi64(e, g), _mm256_unpackhi_epi64(e, g), _mm256_unpacklo_epi64(f, h),
                   _mm256_unpackhi_epi64(f, h)}};
}

static inline TAB_AVX2 four differences(four in) {
    four half = flip(turn_rows(in));
    half.row[0] = _mm256_add_epi16(half.row[0], _mm256_set1_epi16(4));
    four made = turn_rows(half);
    for (uint32_t i = 0; i < 4U; ++i) {
        made.row[i] = _mm256_srai_epi16(made.row[i], 3);
    }
    return flip(made);
}

/* The coefficients of four small blocks, the first two from a on and the others from b on, which are 0 afterwards. */
static inline TAB_AVX2 four take_four(int16_t *a, int16_t *b) {
    __m256i *from[4] = {(__m256i *)(void *)a, (__m256i *)(void *)(a + 16), (__m256i *)(void *)b,
                        (__m256i *)(void *)(b + 16)};
    const __m256i first = _mm256_loadu_si256(from[0]);
    const __m256i second = _mm256_loadu_si256(from[1]);
    const __m256i third = _mm256_loadu_si256(from[2]);
    const __m256i fourth = _mm256_loadu_si256(from[3]);
    for (uint32_t i = 0; i < 4U; ++i) {
        _mm256_storeu_si256(from[i], _mm256_setzero_si256());
    }
    const __m256i even = _mm256_unpacklo_epi64(first, second);
    const __m256i odd = _mm256_unpackhi_epi64(first, second);
    const __m256i more_even = _mm256_unpacklo_epi64(third, fourth);
    const __m256i more_odd = _mm256_unpackhi_epi64(third, fourth);
    return (four){{_mm256_permute2x128_si256(even, more_even, 0x20), _mm256_permute2x128_si256(odd, more_odd, 0x20),
                   _mm256_permute2x128_si256(even, more_even, 0x31), _mm256_permute2x128_si256(odd, more_odd, 0x31)}};
}

/* 16 pixels of luma, or 8 of each chroma plane. */
static inline TAB_AVX2 __m128i load_row(const uint8_t *p, bool is_luma) {
    return is_luma ? load_16(p) : _mm_unpacklo_epi64(load_8(p), load_8(p + TAB_WORK_V - TAB_WORK_U));
}

static inline TAB_AVX2 void store_row(uint8_t *p, bool is_luma, __m128i row) {
    if (is_luma) {
        _mm_storeu_si128((__m128i *)(void *)p, row);
    } else {
        _mm_storel_epi64((__m128i *)(void *)p, row);
        _mm_storeh_pd((double *)(void *)(p + TAB_WORK_V - TAB_WORK_U), _mm_castsi128_pd(row));
    }
}

/* Adds to 4 rows. */
static inline TAB_AVX2 void add_four(uint8_t *p, bool is_luma, four in) {
    const four d = differences(in);
    for (uint32_t i = 0; i < 4U; i += 2U, p += 2 * S) {
        const __m256i up = _mm256_add_epi16(_mm256_cvtepu8_epi16(load_row(p, is_luma)), d.row[i]);
        const __m256i down = _mm256_add_epi16(_mm256_cvtepu8_epi16(load_row(p + S, is_luma)), d.row[i + 1U]);
        const __m256i made = _mm256_permute4x64_epi64(_mm256_packus_epi16(up, down), 0xD8);
        store_row(p, is_luma, _mm256_castsi256_si128(made));
        store_row(p + S, is_luma, _mm256_extracti128_si256(made, 1));
    }
}

/* Adds the coefficients of one small block to its 16 pixels. */
static inline TAB_AVX2 __m128i add_one(__m128i pixels, int16_t *in) {
    __m256i *from = (__m256i *)(void *)in;
    const __m256i rows = _mm256_loadu_si256(from);
    _mm256_storeu_si256(from, _mm256_setzero_si256());
    const __m256i lower = _mm256_castsi128_si256(_mm256_extracti128_si256(rows, 1));
    const four d = differences((four){{rows, _mm256_srli_si256(rows, 8), lower, _mm256_srli_si256(lower, 8)}});
    const __m256i all = _mm256_inserti128_si256(_mm256_unpacklo_epi64(d.row[0], d.row[1]),
                                                _mm256_castsi256_si128(_mm256_unpacklo_epi64(d.row[2], d.row[3])), 1);
    const __m256i sums = _mm256_add_epi16(all, _mm256_cvtepu8_epi16(pixels));
    return _mm_packus_epi16(_mm256_castsi256_si128(sums), _mm256_extracti128_si256(sums, 1));
}

/* The 16 pixels of a small block. above begins with the corner, and left goes from the top down. */
static inline TAB_AVX2 __m128i guess_quickly(__m128i above, uint32_t left, uint32_t mode) {
    const __m128i beside = _mm_cvtsi32_si128((int)left);
    if (mode == TAB_MODE_SLOPE) {
        const __m128i lines = _mm_shuffle_epi8(beside, _mm_setr_epi8(0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3));
        const __m128i across = _mm_shuffle_epi32(_mm_srli_si128(above, 1), 0);
        const __m256i sums =
            _mm256_sub_epi16(_mm256_add_epi16(_mm256_cvtepu8_epi16(lines), _mm256_cvtepu8_epi16(across)),
                             _mm256_cvtepu8_epi16(_mm_broadcastb_epi8(above)));
        return _mm_packus_epi16(_mm256_castsi256_si128(sums), _mm256_extracti128_si256(sums, 1));
    }
    /* The pixels around: the lowest to the left three times, up to the corner, and those above, the last twice. */
    const __m128i around =
        _mm_or_si128(_mm_shuffle_epi8(beside, _mm_setr_epi8(3, 3, 3, 2, 1, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1)),
                     _mm_shuffle_epi8(above, _mm_setr_epi8(-1, -1, -1, -1, -1, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 8)));
    const __m128i before = _mm_slli_si128(around, 1);
    const __m128i after = _mm_srli_si128(around, 1);
    const __m128i rest = _mm_and_si128(_mm_xor_si128(before, after), _mm_set1_epi8(1));
    const __m128i three = _mm_avg_epu8(around, _mm_sub_epi8(_mm_avg_epu8(before, after), rest));
    const __m128i eight = _mm_and_si128(around, _mm_setr_epi8(0, 0, -1, -1, -1, -1, 0, -1, -1, -1, -1, 0, 0, 0, 0, 0));
    const __m128i sums = _mm_sad_epu8(eight, _mm_setzero_si128());
    const int sum = _mm_cvtsi128_si32(sums) + _mm_extract_epi16(sums, 4);
    const __m128i two = _mm_insert_epi8(_mm_avg_epu8(around, after), (sum + 4) >> 3, MEAN - 16);
    const __m128i pick = load_16(picks[mode]);
    return _mm_or_si128(_mm_shuffle_epi8(three, _mm_add_epi8(pick, _mm_set1_epi8(0x70))),
                        _mm_shuffle_epi8(two, _mm_sub_epi8(pick, _mm_set1_epi8(16))));
}

/*
 * Small blocks one after the other. What the next one needs of its neighbours stays in registers or comes from a copy,
 * since pixels that were stored a moment ago in smaller parts are slow to load.
 */
static inline TAB_AVX2 void rebuild_small(uint8_t *luma, const tab_lossy_block *m, int16_t *in) {
    const __m128i right = _mm_cvtsi32_si128((int)load_4(luma - S + 16));
    __m128i last = load_16(luma - S);
    __m128i corner = _mm_cvtsi32_si128(luma[-S - 1]);
    for (uint32_t y = 0; y < 4U; ++y, luma += 4 * S) {
        _Alignas(32) uint8_t above[32]; /* begins with the pixel above and to the left */
        _mm256_store_si256((__m256i *)(void *)above, _mm256_setr_m128i(_mm_or_si128(_mm_slli_si128(last, 1), corner),
                                                                       _mm_alignr_epi8(right, last, 15)));
        uint32_t left = (uint32_t)luma[-1] | (uint32_t)luma[S - 1] << 8U | (uint32_t)luma[2 * S - 1] << 16U |
                        (uint32_t)luma[3 * S - 1] << 24U;
        corner = _mm_cvtsi32_si128(luma[3 * S - 1]);
        __m128i made[4];
        for (uint32_t x = 0; x < 4U; ++x, in += 16) {
            made[x] = guess_quickly(load_16(above + (size_t)x * 4U), left, m->small[y * 4U + x]);
            if (m->filled[y * 4U + x] != 0U) {
                made[x] = add_one(made[x], in);
            }
            left = (uint32_t)_mm_cvtsi128_si32(
                _mm_shuffle_epi8(made[x], _mm_setr_epi8(3, 7, 11, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1)));
        }
        const __m128i a = _mm_unpacklo_epi32(made[0], made[1]);
        const __m128i b = _mm_unpackhi_epi32(made[0], made[1]);
        const __m128i c = _mm_unpacklo_epi32(made[2], made[3]);
        const __m128i d = _mm_unpackhi_epi32(made[2], made[3]);
        last = _mm_unpackhi_epi64(b, d);
        store_row(luma, true, _mm_unpacklo_epi64(a, c));
        store_row(luma + S, true, _mm_unpackhi_epi64(a, c));
        store_row(luma + 2 * S, true, _mm_unpacklo_epi64(b, d));
        store_row(luma + 3 * S, true, last);
    }
}

/* Guesses luma, or both chroma planes at once. */
static inline TAB_AVX2 void slope_quickly(uint8_t *p, bool is_luma) {
    const ptrdiff_t second = is_luma ? 0 : TAB_WORK_V - TAB_WORK_U;
    const __m256i corner = _mm256_setr_m128i(_mm_set1_epi16(p[-S - 1]), _mm_set1_epi16(p[second - S - 1]));
    const __m256i more = _mm256_sub_epi16(_mm256_cvtepu8_epi16(load_row(p - S, is_luma)), corner);
    for (uint32_t y = 0; y < (is_luma ? 16U : 8U); ++y, p += S) {
        const __m256i left = _mm256_setr_m128i(_mm_set1_epi16(p[-1]), _mm_set1_epi16(p[second - 1]));
        const __m256i sums = _mm256_add_epi16(more, left);
        store_row(p, is_luma, _mm_packus_epi16(_mm256_castsi256_si128(sums), _mm256_extracti128_si256(sums, 1)));
    }
}

static TAB_AVX2 void rebuild(uint8_t *work, const tab_lossy_block *m, int16_t *in, bool has_above, bool has_left) {
    uint8_t *luma = work + TAB_WORK_LUMA;
    if (m->luma == TAB_MODE_SMALL) {
        rebuild_small(luma, m, in);
    } else {
        if (m->luma == TAB_MODE_SLOPE) {
            slope_quickly(luma, true);
        } else {
            guess_large(luma, 16, m->luma, has_above, has_left);
        }
        for (uint32_t y = 0; y < 4U; ++y) {
            if (load_4(m->filled + (size_t)y * 4U) != 0U) {
                uint8_t *p = luma + (size_t)y * 4U * S;
                add_four(p, true, take_four(in + (size_t)y * 64U, in + (size_t)y * 64U + 32U));
            }
        }
    }
    uint8_t *u = work + TAB_WORK_U;
    uint8_t *v = work + TAB_WORK_V;
    if (m->chroma == TAB_MODE_SLOPE) {
        slope_quickly(u, false);
    } else {
        guess_large(u, 8, m->chroma, has_above, has_left);
        guess_large(v, 8, m->chroma, has_above, has_left);
    }
    for (uint32_t i = 16; i < 20U; i += 2U) {
        if ((m->filled[i] | m->filled[i + 1U] | m->filled[i + 4U] | m->filled[i + 5U]) != 0U) {
            const size_t down = (size_t)(i - 16U) * 2U * S;
            add_four(u + down, false, take_four(in + (size_t)i * 16U, in + (size_t)(i + 4U) * 16U));
        }
    }
}

#endif

void tab_lossy_rebuild(uint8_t work[TAB_WORK_SIZE], const tab_lossy_block *m, int16_t *coefficients, bool has_above,
                       bool has_left) {
    /* The small blocks at the right take what is above and to the right of the large one. */
    for (uint32_t y = 4; m->luma == TAB_MODE_SMALL && y < 16U; y += 4U) {
        memcpy(work + TAB_WORK_LUMA + (size_t)(y - 1U) * S + 16U, work + TAB_WORK_LUMA - S + 16U, 4);
    }
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        rebuild(work, m, coefficients, has_above, has_left);
        return;
    }
#endif
    rebuild_plainly(work, m, coefficients, has_above, has_left);
}
