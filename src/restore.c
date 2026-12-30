#include "restore.h"

#include <string.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    GUESSES = 16, /* the last two do what the first one does */
};

static inline uint32_t plus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a & odd) + (b & odd)) & odd) | (((a & ~odd) + (b & ~odd)) & ~odd);
}

static inline uint32_t mean(uint32_t a, uint32_t b) {
    return (a & b) + (((a ^ b) & 0xFEFEFEFEU) >> 1U);
}

typedef void (*undo_guess)(const uint32_t *above, uint32_t count, uint32_t *p);

/* Each takes what a guess left of some pixels in a row and puts the pixels there. p[-1] and above[-1] are there. */
#define UNDO(NAME, GUESS)                                                                                              \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        for (uint32_t i = 0; i < count; ++i) {                                                                         \
            p[i] = plus(p[i], GUESS);                                                                                  \
        }                                                                                                              \
    }

static void undo_black(const uint32_t *above, uint32_t count, uint32_t *p) {
    (void)above;
    for (uint32_t i = 0; i < count; ++i) {
        p[i] += 0xFF000000U;
    }
}

UNDO(undo_top, above[i])
UNDO(undo_top_right, above[i + 1U])
UNDO(undo_top_left, (above - 1)[i])
UNDO(undo_mean_top_left, mean((above - 1)[i], above[i]))
UNDO(undo_mean_top_right, mean(above[i], above[i + 1U]))

#if TAB_X86

static inline __m128i one(uint32_t p) {
    return _mm_cvtsi32_si128((int)p);
}

static inline __m128i mean_of(__m128i a, __m128i b) {
    return _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi8(1)));
}

static void undo_left(const uint32_t *above, uint32_t count, uint32_t *p) {
    (void)above;
    __m128i left = _mm_set1_epi32((int)(p - 1)[0]);
    uint32_t i = 0;
    for (; i + 4U <= count; i += 4U) {
        __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(p + i));
        v = _mm_add_epi8(v, _mm_slli_si128(v, 4));
        v = _mm_add_epi8(_mm_add_epi8(v, _mm_slli_si128(v, 8)), left);
        _mm_storeu_si128((__m128i *)(void *)(p + i), v);
        left = _mm_shuffle_epi32(v, 0xFF);
    }
    for (; i < count; ++i) {
        p[i] = plus(p[i], (p - 1)[i]);
    }
}

#define UNDO_ONE(NAME, GUESS)                                                                                          \
    static void NAME(const uint32_t *above, uint32_t count, uint32_t *p) {                                             \
        __m128i left = one((p - 1)[0]);                                                                                \
        for (uint32_t i = 0; i < count; ++i) {                                                                         \
            const __m128i top = one(above[i]);                                                                         \
            left = _mm_add_epi8(one(p[i]), GUESS);                                                                     \
            p[i] = (uint32_t)_mm_cvtsi128_si32(left);                                                                  \
        }                                                                                                              \
    }

static inline __m128i full_guess(__m128i left, __m128i top, __m128i corner) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i sum = _mm_add_epi16(_mm_unpacklo_epi8(left, zero), _mm_unpacklo_epi8(top, zero));
    const __m128i guess = _mm_sub_epi16(sum, _mm_unpacklo_epi8(corner, zero));
    return _mm_packus_epi16(guess, guess);
}

static inline __m128i half_guess(__m128i left, __m128i top, __m128i corner) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i a = _mm_unpacklo_epi8(mean_of(left, top), zero);
    __m128i d = _mm_sub_epi16(a, _mm_unpacklo_epi8(corner, zero));
    d = _mm_srai_epi16(_mm_add_epi16(d, _mm_srli_epi16(d, 15)), 1);
    const __m128i guess = _mm_add_epi16(a, d);
    return _mm_packus_epi16(guess, guess);
}

/* The one of left and top that is nearer to left + top - corner. */
static inline __m128i nearer(__m128i left, __m128i top, __m128i corner) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i to_left = _mm_sad_epu8(_mm_or_si128(_mm_subs_epu8(top, corner), _mm_subs_epu8(corner, top)), zero);
    const __m128i to_top = _mm_sad_epu8(_mm_or_si128(_mm_subs_epu8(left, corner), _mm_subs_epu8(corner, left)), zero);
    const __m128i takes_left = _mm_shuffle_epi32(_mm_cmplt_epi32(to_left, to_top), 0);
    return _mm_or_si128(_mm_and_si128(takes_left, left), _mm_andnot_si128(takes_left, top));
}

UNDO_ONE(undo_mean_left_right_top, mean_of(mean_of(left, one(above[i + 1U])), top))
UNDO_ONE(undo_mean_left_corner, ((void)top, mean_of(left, one((above - 1)[i]))))
UNDO_ONE(undo_mean_left_top, mean_of(left, top))
UNDO_ONE(undo_mean_all, mean_of(mean_of(left, one((above - 1)[i])), mean_of(top, one(above[i + 1U]))))
UNDO_ONE(undo_nearer, nearer(left, top, one((above - 1)[i])))
UNDO_ONE(undo_full, full_guess(left, top, one((above - 1)[i])))
UNDO_ONE(undo_half, half_guess(left, top, one((above - 1)[i])))

#else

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

UNDO(undo_left, ((void)above, (p - 1)[i]))
UNDO(undo_mean_left_right_top, mean(mean((p - 1)[i], above[i + 1U]), above[i]))
UNDO(undo_mean_left_corner, mean((p - 1)[i], (above - 1)[i]))
UNDO(undo_mean_left_top, mean((p - 1)[i], above[i]))
UNDO(undo_mean_all, mean(mean((p - 1)[i], (above - 1)[i]), mean(above[i], above[i + 1U])))
UNDO(undo_nearer, nearer((p - 1)[i], above[i], (above - 1)[i]))
UNDO(undo_full, full_guess((p - 1)[i], above[i], (above - 1)[i]))
UNDO(undo_half, half_guess((p - 1)[i], above[i], (above - 1)[i]))

#endif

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
                guesses[mode](above + from, to - from, p + from);
            }
            t = end;
        }
    }
    memcpy(above, p, (size_t)c->width * sizeof *p);
}

static inline uint32_t part_of(int32_t factor, uint32_t colour) {
    return (uint32_t)((int32_t)(int8_t)factor * (int8_t)colour >> 5);
}

static void undo_cross(const tab_change *c, uint32_t y, uint32_t *p) {
    const uint32_t *tiles = c->data + (size_t)(y >> c->bits) * tiles_across(c);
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
    for (uint32_t x = 0; x < width; ++x) {
        const uint32_t green = p[x] >> 8U & 255U;
        p[x] = (p[x] & 0xFF00FF00U) | (((p[x] & 0x00FF00FFU) + (green << 16U | green)) & 0x00FF00FFU);
    }
}

static void undo_colours(const tab_change *c, uint32_t *p) {
    const uint32_t each = 8U >> c->bits;
    const uint32_t mask = (1U << each) - 1U;
    for (uint32_t x = c->width; x-- > 0U;) { /* backwards, as there are more pixels than before */
        const uint32_t held = p[x >> c->bits] >> 8U & 255U;
        const uint32_t index = held >> ((x & ((1U << c->bits) - 1U)) * each) & mask;
        p[x] = c->data[index];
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

#if TAB_X86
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
#if TAB_X86
    if (tab_cpu_has_avx2()) {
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
