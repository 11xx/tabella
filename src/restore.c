#include "restore.h"

#include <string.h>

#include "vectors.h"

enum {
    GUESSES = 16, /* the last two do what the first one does */
};

static inline uint32_t plus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a & odd) + (b & odd)) & odd) | (((a & ~odd) + (b & ~odd)) & ~odd);
}

/* Each takes what a guess left of some pixels in a row and puts the pixels there. p[-1] and above[-1] are there. */
typedef void (*undo_guess)(const uint32_t *above, uint32_t count, uint32_t *p);

static void undo_black(const uint32_t *above, uint32_t count, uint32_t *p) {
    (void)above;
    for (uint32_t i = 0; i < count; ++i) {
        p[i] += 0xFF000000U;
    }
}

#if TAB_VECTORS

static inline __m128i one(const uint32_t *p) {
    return _mm_cvtsi32_si128((int)*p);
}

static inline __m128i four(const uint32_t *p) {
    return _mm_loadu_si128((const __m128i *)(const void *)p);
}

static inline __m128i not_of(__m128i a) {
    return _mm_xor_si128(a, _mm_set1_epi8(-1));
}

/* The mean rounded down of what a and b are the complements of, as a complement. */
static inline __m128i not_mean(__m128i a, __m128i b) {
    return _mm_avg_epu8(a, b);
}

/* For guesses that do not look to the left, and take only what the row above has. */
#define UNDO(NAME, GUESS)                                                                                              \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        uint32_t i = 0;                                                                                                \
        for (; i + 4U <= count; i += 4U) {                                                                             \
            const __m128i corner = four(above + i - 1);                                                                \
            const __m128i top = four(above + i);                                                                       \
            const __m128i right = four(above + i + 1);                                                                 \
            (void)corner, (void)top, (void)right;                                                                      \
            _mm_storeu_si128((__m128i *)(void *)(p + i), _mm_add_epi8(four(p + i), GUESS));                            \
        }                                                                                                              \
        for (; i < count; ++i) {                                                                                       \
            const __m128i corner = one(above + i - 1);                                                                 \
            const __m128i top = one(above + i);                                                                        \
            const __m128i right = one(above + i + 1);                                                                  \
            (void)corner, (void)top, (void)right;                                                                      \
            p[i] = (uint32_t)_mm_cvtsi128_si32(_mm_add_epi8(one(p + i), GUESS));                                       \
        }                                                                                                              \
    }

UNDO(undo_top, top)
UNDO(undo_top_right, right)
UNDO(undo_top_left, corner)
UNDO(undo_mean_top_left, not_of(not_mean(not_of(corner), not_of(top))))
UNDO(undo_mean_top_right, not_of(not_mean(not_of(top), not_of(right))))

static void undo_left(const uint32_t *above, uint32_t count, uint32_t *p) {
    (void)above;
    __m128i left = _mm_set1_epi32((int)(p - 1)[0]);
    uint32_t i = 0;
    for (; i + 4U <= count; i += 4U) {
        __m128i v = four(p + i);
        v = _mm_add_epi8(v, _mm_slli_si128(v, 4));
        v = _mm_add_epi8(_mm_add_epi8(v, _mm_slli_si128(v, 8)), left);
        _mm_storeu_si128((__m128i *)(void *)(p + i), v);
        left = _mm_shuffle_epi32(v, 0xFF);
    }
    for (; i < count; ++i) {
        p[i] = plus(p[i], (p - 1)[i]);
    }
}

/*
 * Means with the pixel to the left, which each pixel has to wait for. Its complement is kept, as a processor rounds
 * means up: each is one step then, and to subtract from the complement of a guess adds to the guess.
 */
#define UNDO_MEAN(NAME, NOT_GUESS)                                                                                     \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        __m128i left = not_of(one(p - 1));                                                                             \
        for (uint32_t i = 0; i < count; ++i) {                                                                         \
            const __m128i corner = not_of(one(above + i - 1));                                                         \
            const __m128i top = not_of(one(above + i));                                                                \
            const __m128i right = not_of(one(above + i + 1));                                                          \
            (void)corner, (void)top, (void)right;                                                                      \
            left = _mm_sub_epi8(NOT_GUESS, one(p + i));                                                                \
            p[i] = (uint32_t)_mm_cvtsi128_si32(not_of(left));                                                          \
        }                                                                                                              \
    }

UNDO_MEAN(undo_mean_left_right_top, not_mean(not_mean(left, right), top))
UNDO_MEAN(undo_mean_left_corner, not_mean(left, corner))
UNDO_MEAN(undo_mean_left_top, not_mean(left, top))
UNDO_MEAN(undo_mean_all, not_mean(not_mean(left, corner), not_mean(top, right)))

/* The others that look to the left. */
#define UNDO_ONE(NAME, GUESS)                                                                                          \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        __m128i left = one(p - 1);                                                                                     \
        for (uint32_t i = 0; i < count; ++i) {                                                                         \
            left = _mm_add_epi8(one(p + i), GUESS(left, one(above + i), one(above + i - 1)));                          \
            p[i] = (uint32_t)_mm_cvtsi128_si32(left);                                                                  \
        }                                                                                                              \
    }

/* left + top - corner: at most one of the two differences is not 0. */
static inline __m128i full_guess(__m128i left, __m128i top, __m128i corner) {
    return _mm_subs_epu8(_mm_adds_epu8(left, _mm_subs_epu8(top, corner)), _mm_subs_epu8(corner, top));
}

/* m + (m - corner) / 2 for the mean m, rounded towards m. */
static inline __m128i half_guess(__m128i left, __m128i top, __m128i corner) {
    const __m128i half = _mm_set1_epi8(127);
    const __m128i m = not_of(not_mean(not_of(left), not_of(top)));
    const __m128i more = _mm_and_si128(_mm_srli_epi16(_mm_subs_epu8(m, corner), 1), half);
    const __m128i less = _mm_and_si128(_mm_srli_epi16(_mm_subs_epu8(corner, m), 1), half);
    return _mm_subs_epu8(_mm_adds_epu8(m, more), less);
}

/* The one of left and top that is nearer to left + top - corner. */
static inline __m128i nearer(__m128i left, __m128i top, __m128i corner) {
    const __m128i takes_left = _mm_cmplt_epi32(_mm_sad_epu8(top, corner), _mm_sad_epu8(left, corner));
    return _mm_xor_si128(top, _mm_and_si128(takes_left, _mm_xor_si128(left, top)));
}

/* The same as undo_nearer. What was coded is added to both pixels before one is chosen, so that none waits for it. */
static TAB_AVX2 void undo_nearer_quickly(const uint32_t *above, uint32_t count, uint32_t *p) {
    __m128i left = one(p - 1);
    __m128i corner = one(above - 1);
    for (uint32_t i = 0; i < count; ++i) {
        const __m128i top = one(above + i);
        const __m128i coded = one(p + i);
        const __m128i takes_left = _mm_cmpgt_epi32(_mm_sad_epu8(left, corner), _mm_sad_epu8(top, corner));
        left = _mm_blendv_epi8(_mm_add_epi8(top, coded), _mm_add_epi8(left, coded), takes_left);
        corner = top;
        p[i] = (uint32_t)_mm_cvtsi128_si32(left);
    }
}

UNDO_ONE(undo_nearer, nearer)
UNDO_ONE(undo_full, full_guess)
UNDO_ONE(undo_half, half_guess)

#else

#define UNDO(NAME, GUESS)                                                                                              \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        for (uint32_t i = 0; i < count; ++i) {                                                                         \
            p[i] = plus(p[i], GUESS);                                                                                  \
        }                                                                                                              \
    }

static inline uint32_t mean(uint32_t a, uint32_t b) {
    return (a & b) + (((a ^ b) & 0xFEFEFEFEU) >> 1U);
}

static inline int32_t part(uint32_t p, uint32_t shift) {
    return (int32_t)(p >> shift & 255U);
}

static inline uint32_t clamped(int32_t v) {
    return (v < 0) ? 0U : (v > 255) ? 255U : (uint32_t)v;
}

static uint32_t full_guess(uint32_t left, uint32_t top, uint32_t corner) {
    uint32_t p = 0;
    for (uint32_t s = 0; s < 32U; s += 8U) {
        p |= clamped(part(left, s) + part(top, s) - part(corner, s)) << s;
    }
    return p;
}

static uint32_t half_guess(uint32_t left, uint32_t top, uint32_t corner) {
    const uint32_t a = mean(left, top);
    uint32_t p = 0;
    for (uint32_t s = 0; s < 32U; s += 8U) {
        p |= clamped(part(a, s) + (part(a, s) - part(corner, s)) / 2) << s;
    }
    return p;
}

static int32_t apart(uint32_t a, uint32_t b) {
    int32_t sum = 0;
    for (uint32_t s = 0; s < 32U; s += 8U) {
        const int32_t d = part(a, s) - part(b, s);
        sum += (d < 0) ? -d : d;
    }
    return sum;
}

static uint32_t nearer(uint32_t left, uint32_t top, uint32_t corner) {
    return (apart(top, corner) < apart(left, corner)) ? left : top;
}

UNDO(undo_top, above[i])
UNDO(undo_top_right, above[i + 1U])
UNDO(undo_top_left, (above - 1)[i])
UNDO(undo_mean_top_left, mean((above - 1)[i], above[i]))
UNDO(undo_mean_top_right, mean(above[i], above[i + 1U]))
UNDO(undo_left, ((void)above, (p - 1)[i]))
UNDO(undo_mean_left_right_top, mean(mean((p - 1)[i], above[i + 1U]), above[i]))
UNDO(undo_mean_left_corner, mean((p - 1)[i], (above - 1)[i]))
UNDO(undo_mean_left_top, mean((p - 1)[i], above[i]))
UNDO(undo_mean_all, mean(mean((p - 1)[i], (above - 1)[i]), mean(above[i], above[i + 1U])))
UNDO(undo_nearer, nearer((p - 1)[i], above[i], (above - 1)[i]))
UNDO(undo_full, full_guess((p - 1)[i], above[i], (above - 1)[i]))
UNDO(undo_half, half_guess((p - 1)[i], above[i], (above - 1)[i]))

#endif

enum {
    NEARER = 11,
};

static const undo_guess guesses[GUESSES] = {
    undo_black,
    undo_left,
    undo_top,
    undo_top_right,
    undo_top_left,
    undo_mean_left_right_top,
    undo_mean_left_corner,
    undo_mean_left_top,
    undo_mean_top_left,
    undo_mean_top_right,
    undo_mean_all,
    undo_nearer,
    undo_full,
    undo_half,
    undo_black,
    undo_black,
};

static uint32_t tiles_across(const tab_change *c) {
    return (c->width + (1U << c->bits) - 1U) >> c->bits;
}

static void undo_guesses(const tab_change *c, uint32_t *above, uint32_t y, uint32_t *p) {
    if (y == 0U) {
        p[0] = plus(p[0], 0xFF000000U);
        undo_left(above, c->width - 1U, p + 1);
    } else {
        p[0] = plus(p[0], above[0]);
        above[c->width] = p[0]; /* what the last pixel has to its upper right */
        const uint32_t across = tiles_across(c);
#if TAB_VECTORS
        const bool has_vectors = tab_cpu_has_vectors();
#endif
        const uint32_t *modes = c->data + (size_t)(y >> c->bits) * across;
        for (uint32_t t = 0; t < across;) {
            const uint32_t mode = modes[t] >> 8U & 15U;
            uint32_t end = t + 1U;
            while (end < across && (modes[end] >> 8U & 15U) == mode) {
                end += 1U;
            }
            const uint32_t from = (t != 0U) ? t << c->bits : 1U;
            const uint32_t to = (end < across) ? end << c->bits : c->width;
            if (to > from) {
                undo_guess undo = guesses[mode];
#if TAB_VECTORS
                undo = (mode == NEARER && has_vectors) ? undo_nearer_quickly : undo;
#endif
                undo(above + from, to - from, p + from);
            }
            t = end;
        }
    }
    memcpy(above, p, (size_t)c->width * sizeof *p);
}

#if TAB_VECTORS
static TAB_AVX2 inline __m256i eight(const uint32_t *p) {
    return _mm256_loadu_si256((const __m256i *)(const void *)p);
}

/* A factor of a tile, 8 times as large. */
static inline uint32_t factor_of(uint32_t tile, uint32_t shift) {
    return (uint32_t)((int32_t)(int8_t)(tile >> shift & 255U) * 8) & 0xFFFFU;
}

/*
 * A colour times 256 and a factor times 8 leave the product without its last 5 bits in the upper half. Tiles are whole
 * eights of pixels here, and there is room behind the last one.
 */
static TAB_AVX2 void undo_cross_quickly(const tab_change *c, const uint32_t *tiles, uint32_t *p) {
    const __m256i colour = _mm256_set1_epi32(0xFF00);
    const __m256i both = _mm256_set1_epi32(0x00FF00FF);
    const __m256i blue = _mm256_set1_epi32(255);
    for (uint32_t x = 0; x < c->width;) {
        const uint32_t tile = tiles[x >> c->bits];
        const __m256i by_green = _mm256_set1_epi32((int)(factor_of(tile, 0) << 16U | factor_of(tile, 8)));
        const __m256i by_red = _mm256_set1_epi32((int)factor_of(tile, 16));
        const uint32_t next = x + (1U << c->bits);
        for (const uint32_t end = (next < c->width) ? next : c->width; x < end; x += 8U) {
            __m256i v = eight(p + x);
            const __m256i green = _mm256_and_si256(v, colour);
            const __m256i greens = _mm256_or_si256(green, _mm256_slli_epi32(green, 16));
            v = _mm256_add_epi8(v, _mm256_and_si256(_mm256_mulhi_epi16(greens, by_green), both));
            const __m256i red = _mm256_and_si256(_mm256_srli_epi32(v, 8), colour);
            v = _mm256_add_epi8(v, _mm256_and_si256(_mm256_mulhi_epi16(red, by_red), blue));
            _mm256_storeu_si256((__m256i *)(void *)(p + x), v);
        }
    }
}

static TAB_AVX2 void undo_green_quickly(uint32_t *p, uint32_t width) {
    const __m256i greens =
        _mm256_broadcastsi128_si256(_mm_setr_epi8(1, -1, 1, -1, 5, -1, 5, -1, 9, -1, 9, -1, 13, -1, 13, -1));
    for (uint32_t x = 0; x < width; x += 8U) {
        const __m256i v = eight(p + x);
        _mm256_storeu_si256((__m256i *)(void *)(p + x), _mm256_add_epi8(v, _mm256_shuffle_epi8(v, greens)));
    }
}
#endif

static inline uint32_t part_of(int32_t factor, uint32_t colour) {
    return (uint32_t)((int32_t)(int8_t)factor * (int8_t)colour >> 5);
}

static void undo_cross(const tab_change *c, uint32_t y, uint32_t *p) {
    const uint32_t *tiles = c->data + (size_t)(y >> c->bits) * tiles_across(c);
#if TAB_VECTORS
    if (c->bits > 2U && tab_cpu_has_vectors()) {
        undo_cross_quickly(c, tiles, p);
        return;
    }
#endif
    for (uint32_t x = 0; x < c->width;) {
        const uint32_t t = tiles[x >> c->bits];
        const uint32_t next = (x | ((1U << c->bits) - 1U)) + 1U;
        for (const uint32_t end = (next < c->width) ? next : c->width; x < end; ++x) {
            const uint32_t green = p[x] >> 8U & 255U;
            const uint32_t red = ((p[x] >> 16U) + part_of((int32_t)(t & 255U), green)) & 255U;
            const uint32_t blue =
                (p[x] + part_of((int32_t)(t >> 8U & 255U), green) + part_of((int32_t)(t >> 16U & 255U), red)) & 255U;
            p[x] = (p[x] & 0xFF00FF00U) | red << 16U | blue;
        }
    }
}

static void undo_green(uint32_t *p, uint32_t width) {
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        undo_green_quickly(p, width);
        return;
    }
#endif
    for (uint32_t x = 0; x < width; ++x) {
        const uint32_t green = p[x] >> 8U & 255U;
        p[x] = (p[x] & 0xFF00FF00U) | (((p[x] & 0x00FF00FFU) + (green << 16U | green)) & 0x00FF00FFU);
    }
}

#if TAB_VECTORS
/* For up to 16 colours: eight pixels at a time, whose indices stand in up to four coded ones. */
static TAB_AVX2 void undo_few_colours(const tab_change *c, uint32_t *p) {
    const uint32_t each = 8U >> c->bits;
    const __m128i greens = _mm_setr_epi8(1, 5, 9, 13, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m256i shifts = _mm256_mullo_epi32(_mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7), _mm256_set1_epi32((int)each));
    const __m256i mask = _mm256_set1_epi32((1 << each) - 1);
    const __m256i low = _mm256_loadu_si256((const __m256i *)(const void *)c->data);
    const __m256i high = _mm256_loadu_si256((const __m256i *)(const void *)(c->data + 8));
    for (uint32_t x = (c->width + 7U) & ~7U; x > 0U;) {
        x -= 8U;
        const __m256i held = _mm256_broadcastd_epi32(_mm_shuffle_epi8(four(p + (x >> c->bits)), greens));
        const __m256i index = _mm256_and_si256(_mm256_srlv_epi32(held, shifts), mask);
        const __m256 a = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(low, index));
        const __m256 b = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(high, index));
        const __m256 is_high = _mm256_castsi256_ps(_mm256_slli_epi32(index, 28));
        _mm256_storeu_si256((__m256i *)(void *)(p + x), _mm256_castps_si256(_mm256_blendv_ps(a, b, is_high)));
    }
}
#endif

/* Goes backwards, as there may be more pixels than before. */
static void undo_colours(const tab_change *c, uint32_t *p) {
    if (c->bits == 0U) {
        for (uint32_t x = 0; x < c->width; ++x) {
            p[x] = c->data[p[x] >> 8U & 255U];
        }
        return;
    }
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        undo_few_colours(c, p);
        return;
    }
#endif
    const uint32_t each = 8U >> c->bits;
    const uint32_t mask = (1U << each) - 1U;
    for (uint32_t x = c->width; x-- > 0U;) {
        const uint32_t held = p[x >> c->bits] >> 8U & 255U;
        p[x] = c->data[held >> ((x & ((1U << c->bits) - 1U)) * each) & mask];
    }
}

void tab_restore_row(tab_changes *c, uint32_t y, uint32_t *row) {
    for (uint32_t i = c->count; i-- > 0U;) {
        const tab_change *change = &c->at[i];
        switch (change->kind) {
        case TAB_GUESS:
            undo_guesses(change, c->above, y, row);
            break;
        case TAB_CROSS:
            undo_cross(change, y, row);
            break;
        case TAB_GREEN:
            undo_green(row, change->width);
            break;
        case TAB_COLOURS:
            undo_colours(change, row);
            break;
        }
    }
}

#if TAB_VECTORS
/* Returns how many pixels it stored; the rest are left to the caller. */
static TAB_AVX2 uint32_t store_quickly(const uint32_t *row, uint32_t width, uint32_t bytes, bool is_blue_first,
                                       bool is_opaque, uint8_t *out) {
    const __m256i opaque = _mm256_set1_epi32(is_opaque ? (int)0xFF000000U : 0);
    const __m256i order = _mm256_broadcastsi128_si256(
        is_blue_first ? _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
                      : _mm_setr_epi8(2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15));
    const __m256i closer =
        _mm256_broadcastsi128_si256(_mm_setr_epi8(0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1));
    uint32_t x = 0;
    if (bytes == 4U) {
        for (; x + 8U <= width; x += 8U) {
            const __m256i p = _mm256_loadu_si256((const __m256i *)(const void *)(row + x));
            _mm256_storeu_si256((__m256i *)(void *)(out + (size_t)x * 4U),
                                _mm256_or_si256(_mm256_shuffle_epi8(p, order), opaque));
        }
        return x;
    }
    const __m256i three = _mm256_shuffle_epi8(order, closer);
    for (; x + 10U <= width; x += 8U) {
        const __m256i p = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(row + x)), three);
        _mm_storeu_si128((__m128i *)(void *)(out + (size_t)x * 3U), _mm256_castsi256_si128(p));
        const __m128i high = _mm256_extracti128_si256(p, 1);
        memcpy(out + (size_t)x * 3U + 12U, &high, 12);
    }
    return x;
}
#endif

void tab_store_row(const uint32_t *row, uint32_t width, uint32_t bytes, bool is_blue_first, bool is_opaque,
                   uint8_t *out) {
    uint32_t x = 0;
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        x = store_quickly(row, width, bytes, is_blue_first, is_opaque, out);
    }
#endif
    for (; x < width; ++x) {
        uint8_t *to = out + (size_t)x * bytes;
        const uint32_t p = row[x];
        to[is_blue_first ? 2 : 0] = (uint8_t)(p >> 16U);
        to[1] = (uint8_t)(p >> 8U);
        to[is_blue_first ? 0 : 2] = (uint8_t)p;
        if (bytes == 4U) {
            to[3] = is_opaque ? 255U : (uint8_t)(p >> 24U);
        }
    }
}
