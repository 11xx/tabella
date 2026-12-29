#include "predict.h"

#include <immintrin.h>
#include <stdbool.h>
#include <stdlib.h>

enum {
    MODES = 14,
};

static inline __m256i load(const uint32_t *p) {
    return _mm256_loadu_si256((const __m256i *)(const void *)p);
}

/* The mean of two, rounded down. */
static inline __m256i mean(__m256i a, __m256i b) {
    __m256i up = _mm256_avg_epu8(a, b);
    return _mm256_sub_epi8(up, _mm256_and_si256(_mm256_xor_si256(a, b), _mm256_set1_epi8(1)));
}

static inline __m256i apart(__m256i a, __m256i b) {
    return _mm256_or_si256(_mm256_subs_epu8(a, b), _mm256_subs_epu8(b, a));
}

/* The sum of the four bytes of each pixel. */
static inline __m256i sum_bytes(__m256i a) {
    return _mm256_madd_epi16(_mm256_maddubs_epi16(a, _mm256_set1_epi8(1)), _mm256_set1_epi16(1));
}

static inline __m256i select_guess(__m256i l, __m256i t, __m256i tl) {
    __m256i to_left = sum_bytes(apart(t, tl));
    __m256i to_top = sum_bytes(apart(l, tl));
    return _mm256_blendv_epi8(t, l, _mm256_cmpgt_epi32(to_top, to_left));
}

static inline __m256i full_guess(__m256i l, __m256i t, __m256i tl) {
    __m256i zero = _mm256_setzero_si256();
    __m256i low = _mm256_sub_epi16(_mm256_add_epi16(_mm256_unpacklo_epi8(l, zero), _mm256_unpacklo_epi8(t, zero)),
                                   _mm256_unpacklo_epi8(tl, zero));
    __m256i high = _mm256_sub_epi16(_mm256_add_epi16(_mm256_unpackhi_epi8(l, zero), _mm256_unpackhi_epi8(t, zero)),
                                    _mm256_unpackhi_epi8(tl, zero));
    return _mm256_packus_epi16(low, high);
}

/* a + (a - b) / 2 with the division towards zero. */
static inline __m256i half_step(__m256i a, __m256i b) {
    __m256i d = _mm256_sub_epi16(a, b);
    d = _mm256_srai_epi16(_mm256_add_epi16(d, _mm256_srli_epi16(d, 15)), 1);
    return _mm256_add_epi16(a, d);
}

static inline __m256i half_guess(__m256i l, __m256i t, __m256i tl) {
    __m256i zero = _mm256_setzero_si256();
    __m256i a = mean(l, t);
    return _mm256_packus_epi16(half_step(_mm256_unpacklo_epi8(a, zero), _mm256_unpacklo_epi8(tl, zero)),
                               half_step(_mm256_unpackhi_epi8(a, zero), _mm256_unpackhi_epi8(tl, zero)));
}

static inline __attribute__((always_inline)) __m256i guess(uint32_t mode, const uint32_t *p, uint32_t width) {
    __m256i l = load(p - 1);
    __m256i t = load(p - width);
    __m256i tl = load(p - width - 1);
    __m256i tr = load(p - width + 1);
    switch (mode) {
    case 1:
        return l;
    case 2:
        return t;
    case 3:
        return tr;
    case 4:
        return tl;
    case 5:
        return mean(mean(l, tr), t);
    case 6:
        return mean(l, tl);
    case 7:
        return mean(l, t);
    case 8:
        return mean(tl, t);
    case 9:
        return mean(t, tr);
    case 10:
        return mean(mean(l, tl), mean(t, tr));
    case 11:
        return select_guess(l, t, tl);
    case 12:
        return full_guess(l, t, tl);
    case 13:
        return half_guess(l, t, tl);
    default:
        return _mm256_set1_epi32((int)0xFF000000U);
    }
}

/* What is left of up to 8 pixels in a row. Reads 8 of them and their neighbours. */
static inline __attribute__((always_inline)) void leave(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t n,
                                                        uint32_t *out) {
    __m256i left = _mm256_sub_epi8(load(p), guess(mode, p, width));
    if (n >= 8U) {
        _mm256_storeu_si256((__m256i *)(void *)out, left);
        return;
    }
    static const int32_t masks[16] = {-1, -1, -1, -1, -1, -1, -1, -1};
    __m256i mask = _mm256_loadu_si256((const __m256i *)(const void *)(masks + 8 - n));
    _mm256_maskstore_epi32((int *)(void *)out, mask, left);
}

#define EACH_MODE(DO) DO(0) DO(1) DO(2) DO(3) DO(4) DO(5) DO(6) DO(7) DO(8) DO(9) DO(10) DO(11) DO(12) DO(13)

#define ROW_OF(M)                                                                                                      \
    static void row_##M(const uint32_t *p, uint32_t width, uint32_t n, uint32_t *out) {                                \
        for (uint32_t x = 0; x < n; x += 8U) {                                                                         \
            leave(M, p + x, width, n - x, out + x);                                                                    \
        }                                                                                                              \
    }
EACH_MODE(ROW_OF)

#define NAME_OF(M) row_##M,
static void (*const rows[MODES])(const uint32_t *p, uint32_t width, uint32_t n, uint32_t *out) = {EACH_MODE(NAME_OF)};

static inline __attribute__((always_inline)) uint64_t row_cost(uint32_t mode, const uint32_t *p, uint32_t width,
                                                               uint32_t n) {
    __m256i sum = _mm256_setzero_si256();
    for (uint32_t x = 0; x + 8U <= n; x += 8U) {
        __m256i left = _mm256_abs_epi8(_mm256_sub_epi8(load(p + x), guess(mode, p + x, width)));
        sum = _mm256_add_epi64(sum, _mm256_sad_epu8(left, _mm256_setzero_si256()));
    }
    __m128i two = _mm_add_epi64(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
    return (uint64_t)_mm_extract_epi64(two, 0) + (uint64_t)_mm_extract_epi64(two, 1);
}

uint32_t wt_choose_predictors(const uint32_t *p, wt_marks marks, uint32_t width, uint32_t height, uint32_t tile_bits,
                              uint8_t *modes) {
    uint32_t side = 1U << tile_bits;
    uint32_t guessed = 0;
    const char *text = getenv("FLAT");
    uint32_t limit = text != NULL ? (uint32_t)atoi(text) : 35U;
    for (uint32_t y = 0; y < height; y += side) {
        for (uint32_t x = 0; x < width; x += side) {
            uint32_t x0 = x != 0U ? x : 8U;
            uint32_t x1 = x + side < width ? x + side : width - 1U;
            uint32_t y0 = y != 0U ? y : 1U;
            uint32_t y1 = y + side < height ? y + side : height;
            uint8_t *mode = modes++;
            *mode = WT_RAW;
            if (x1 < x0 + 8U || y1 <= y0) {
                continue;
            }
            uint32_t same = 0;
            uint32_t seen = 0;
            for (uint32_t r = y0; r < y1; r += 2U) {
                uint32_t at = r * width + x0;
                uint32_t n = x1 - x0; /* up to 64 */
                uint32_t w = at / 64U;
                uint32_t d = at & 63U;
                uint64_t bits = (marks.left[w] | marks.above[w]) >> d;
                if (d != 0U) {
                    bits |= (marks.left[w + 1U] | marks.above[w + 1U]) << (64U - d);
                }
                same += (uint32_t)__builtin_popcountll(bits & (~UINT64_C(0) >> (64U - n)));
                seen += n;
            }
            if ((uint64_t)same * 100U >= (uint64_t)seen * limit) {
                continue;
            }
            uint64_t cost[MODES] = {0};
            for (uint32_t r = y0; r < y1; r += 2U) {
                const uint32_t *row = p + (size_t)r * width + x0;
#define COST_OF(M) cost[M] += row_cost(M, row, width, x1 - x0);
                COST_OF(1) COST_OF(2) COST_OF(5) COST_OF(7) COST_OF(10) COST_OF(11) COST_OF(12) COST_OF(13)
            }
            uint64_t least = UINT64_MAX;
            for (uint32_t m = 1; m < MODES; ++m) {
                if (cost[m] != 0U && cost[m] < least) {
                    least = cost[m];
                    *mode = (uint8_t)m;
                }
            }
            guessed += 1U;
        }
    }
    return guessed;
}

static inline uint32_t minus(uint32_t a, uint32_t b) {
    uint32_t odd = 0xFF00FF00U;
    return (((a | ~odd) - (b & odd)) & odd) | (((a | odd) - (b & ~odd)) & ~odd);
}

void wt_predict(const uint32_t *p, uint32_t width, uint32_t height, uint32_t tile_bits, const uint8_t *modes,
                uint32_t *out) {
    uint32_t across = (width + (1U << tile_bits) - 1U) >> tile_bits;
    out[0] = minus(p[0], 0xFF000000U);
    for (uint32_t x = 1; x < width; ++x) {
        out[x] = minus(p[x], p[x - 1U]);
    }
    for (uint32_t y = 1; y < height; ++y) {
        const uint32_t *row = p + (size_t)y * width;
        uint32_t *to = out + (size_t)y * width;
        const uint8_t *mode = modes + (size_t)(y >> tile_bits) * across;
        for (uint32_t t = 0; t < across;) {
            uint32_t end = t + 1U;
            while (end < across && mode[end] == mode[t]) {
                end += 1U;
            }
            uint32_t x0 = t != 0U ? t << tile_bits : 1U; /* the first pixel of a row is set below */
            uint32_t x1 = end << tile_bits < width ? end << tile_bits : width;
            if (x1 > x0) {
                rows[mode[t]](row + x0, width, x1 - x0, to + x0);
            }
            t = end;
        }
        to[0] = minus(row[0], row[0 - (int64_t)width]);
    }
}
