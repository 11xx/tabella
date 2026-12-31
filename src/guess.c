#include "guess.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    WAYS = 14,
    STRIP = 1 << 20, /* pixels among which repeats are looked for, about */
    SLOT_BITS = 14,
    KEYED = 4, /* pixels that a key looks at */
    /* What costs of a tile are weighed with, against 10 for each step that a sample is away from its guess. */
    NEW_EDGE = 90,
    OLD_EDGE = 15,
};

static const uint8_t tried[] = {1, 2, 5, 7, 10, 11, 12, 13};

/* Edges of a tile that were looked at, and those among them that come again. */
typedef struct tally {
    uint32_t edges, repeats;
} tally;

typedef struct guessing {
    const uint32_t *pixels;
    uint32_t width, height, across;
    tab_marks marks;
    uint8_t *modes; /* that are chosen */
    const uint8_t *chosen;
    uint32_t strip_rows;
    uint32_t *slots; /* 1 << SLOT_BITS for each thread */
    tally *tallies; /* for each tile */
    _Atomic uint32_t guessed;
    uint32_t *out;
} guessing;

static inline uint32_t mean(uint32_t a, uint32_t b) {
    return (a & b) + (((a ^ b) & 0xFEFEFEFEU) >> 1U);
}

static inline int32_t part(uint32_t p, uint32_t shift) {
    return (int32_t)(p >> shift & 255U);
}

static inline uint32_t clamped(int32_t v) {
    return (v < 0) ? 0U : (v > 255) ? 255U : (uint32_t)v;
}

static inline int32_t apart(uint32_t a, uint32_t b) {
    int32_t sum = 0;
    for (uint32_t s = 0; s < 32U; s += 8U) {
        sum += abs(part(a, s) - part(b, s));
    }
    return sum;
}

static uint32_t guess_plainly(uint32_t mode, const uint32_t *p, uint32_t width) {
    const uint32_t left = *(p - 1);
    const uint32_t *above = p - width;
    const uint32_t top = above[0];
    const uint32_t corner = *(above - 1);
    const uint32_t right = above[1];
    uint32_t made = 0;
    switch (mode) {
    case 1:
        return left;
    case 2:
        return top;
    case 3:
        return right;
    case 4:
        return corner;
    case 5:
        return mean(mean(left, right), top);
    case 6:
        return mean(left, corner);
    case 7:
        return mean(left, top);
    case 8:
        return mean(corner, top);
    case 9:
        return mean(top, right);
    case 10:
        return mean(mean(left, corner), mean(top, right));
    case 11:
        return (apart(top, corner) < apart(left, corner)) ? left : top;
    case 12:
        for (uint32_t s = 0; s < 32U; s += 8U) {
            made |= clamped(part(left, s) + part(top, s) - part(corner, s)) << s;
        }
        return made;
    case 13:
        for (uint32_t s = 0; s < 32U; s += 8U) {
            const int32_t a = part(mean(left, top), s);
            made |= clamped(a + (a - part(corner, s)) / 2) << s;
        }
        return made;
    default:
        return 0xFF000000U;
    }
}

static inline uint32_t minus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a | ~odd) - (b & odd)) & odd) | (((a | odd) - (b & ~odd)) & ~odd);
}

/* How far a sample is from its guess, in doublings. */
static uint32_t steps_plainly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count) {
    uint32_t sum = 0;
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t rest = minus(p[x], guess_plainly(mode, p + x, width));
        for (uint32_t s = 0; s < 32U; s += 8U) {
            const uint32_t size = (uint32_t)abs((int8_t)(rest >> s & 255U));
            sum += (size == 0U) ? 0U : (size >= 64U) ? 7U : 32U - (uint32_t)__builtin_clz(size);
        }
    }
    return sum;
}

#if TAB_X86

static inline TAB_AVX2 __m256i load(const uint32_t *p) {
    return _mm256_loadu_si256((const __m256i *)(const void *)p);
}

static inline TAB_AVX2 __m256i mean_of(__m256i a, __m256i b) {
    const __m256i odd = _mm256_and_si256(_mm256_xor_si256(a, b), _mm256_set1_epi8(1));
    return _mm256_sub_epi8(_mm256_avg_epu8(a, b), odd);
}

static inline TAB_AVX2 __m256i sum_apart(__m256i a, __m256i b) {
    const __m256i d = _mm256_or_si256(_mm256_subs_epu8(a, b), _mm256_subs_epu8(b, a));
    return _mm256_madd_epi16(_mm256_maddubs_epi16(d, _mm256_set1_epi8(1)), _mm256_set1_epi16(1));
}

static inline TAB_AVX2 __m256i full_guess(__m256i l, __m256i t, __m256i c) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i low = _mm256_add_epi16(_mm256_unpacklo_epi8(l, zero), _mm256_unpacklo_epi8(t, zero));
    const __m256i high = _mm256_add_epi16(_mm256_unpackhi_epi8(l, zero), _mm256_unpackhi_epi8(t, zero));
    return _mm256_packus_epi16(_mm256_sub_epi16(low, _mm256_unpacklo_epi8(c, zero)),
                               _mm256_sub_epi16(high, _mm256_unpackhi_epi8(c, zero)));
}

/* a + (a - b) / 2, where the division goes towards zero. */
static inline TAB_AVX2 __m256i half_step(__m256i a, __m256i b) {
    const __m256i d = _mm256_sub_epi16(a, b);
    return _mm256_add_epi16(a, _mm256_srai_epi16(_mm256_add_epi16(d, _mm256_srli_epi16(d, 15)), 1));
}

static inline TAB_AVX2 __m256i half_guess(__m256i l, __m256i t, __m256i c) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i a = mean_of(l, t);
    return _mm256_packus_epi16(half_step(_mm256_unpacklo_epi8(a, zero), _mm256_unpacklo_epi8(c, zero)),
                               half_step(_mm256_unpackhi_epi8(a, zero), _mm256_unpackhi_epi8(c, zero)));
}

static inline TAB_AVX2 __m256i guess_quickly(uint32_t mode, const uint32_t *p, uint32_t width) {
    const __m256i l = load(p - 1);
    const __m256i t = load(p - width);
    const __m256i c = load(p - width - 1);
    const __m256i r = load(p - width + 1);
    switch (mode) {
    case 1:
        return l;
    case 2:
        return t;
    case 3:
        return r;
    case 4:
        return c;
    case 5:
        return mean_of(mean_of(l, r), t);
    case 6:
        return mean_of(l, c);
    case 7:
        return mean_of(l, t);
    case 8:
        return mean_of(c, t);
    case 9:
        return mean_of(t, r);
    case 10:
        return mean_of(mean_of(l, c), mean_of(t, r));
    case 11:
        return _mm256_blendv_epi8(t, l, _mm256_cmpgt_epi32(sum_apart(l, c), sum_apart(t, c)));
    case 12:
        return full_guess(l, t, c);
    case 13:
        return half_guess(l, t, c);
    default:
        return _mm256_set1_epi32((int)0xFF000000U);
    }
}

/* count is a multiple of 8. */
static inline TAB_AVX2 uint32_t steps_quickly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count) {
    const __m256i low = _mm256_set1_epi8(15);
    /* The size of numbers up to 15, and that of 16 times as much where that is not 0. */
    const __m256i small = _mm256_broadcastsi128_si256(_mm_setr_epi8(0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4));
    const __m256i large = _mm256_broadcastsi128_si256(_mm_setr_epi8(0, 5, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7));
    __m256i sum = _mm256_setzero_si256();
    for (uint32_t x = 0; x < count; x += 8U) {
        const __m256i rest = _mm256_abs_epi8(_mm256_sub_epi8(load(p + x), guess_quickly(mode, p + x, width)));
        const __m256i high = _mm256_and_si256(_mm256_srli_epi16(rest, 4), low);
        const __m256i steps =
            _mm256_max_epu8(_mm256_shuffle_epi8(small, _mm256_and_si256(rest, low)), _mm256_shuffle_epi8(large, high));
        sum = _mm256_add_epi64(sum, _mm256_sad_epu8(steps, _mm256_setzero_si256()));
    }
    const __m128i two = _mm_add_epi64(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
    return (uint32_t)(_mm_cvtsi128_si32(two) + _mm_extract_epi32(two, 2));
}

#define EACH(DO) DO(0) DO(1) DO(2) DO(3) DO(4) DO(5) DO(6) DO(7) DO(8) DO(9) DO(10) DO(11) DO(12) DO(13)

#define STEPS_CASE(M)                                                                                                  \
    case M:                                                                                                            \
        return steps_quickly(M, p, width, count);
#define ROW_CASE(M)                                                                                                    \
    case M:                                                                                                            \
        for (; x + 8U <= count; x += 8U) {                                                                             \
            const __m256i rest = _mm256_sub_epi8(load(p + x), guess_quickly(M, p + x, width));                         \
            _mm256_storeu_si256((__m256i *)(void *)(out + x), rest);                                                   \
        }                                                                                                              \
        break;

static TAB_AVX2 uint32_t steps_of_way(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count) {
    switch (mode) { EACH(STEPS_CASE) }
    return 0;
}

/* Returns how many pixels it did. */
static TAB_AVX2 uint32_t row_quickly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count, uint32_t *out) {
    uint32_t x = 0;
    switch (mode) { EACH(ROW_CASE) }
    return x;
}

#endif

static uint32_t steps_of(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return steps_of_way(mode, p, width, count);
    }
#endif
    return steps_plainly(mode, p, width, count);
}

static inline uint32_t key_of(const uint32_t *p) {
    const uint64_t a = p[0] | (uint64_t)p[1] << 32U;
    const uint64_t b = p[2] | (uint64_t)p[3] << 32U;
    const uint64_t h = (a * UINT64_C(0x9E3779B97F4A7C15)) ^ (b * UINT64_C(0xC2B2AE3D27D4EB4F) >> 7U);
    return (uint32_t)((h ^ h >> 31U) * UINT64_C(0x9E3779B97F4A7C15) >> 32U);
}

/* Counts in each tile of a strip how many edges come again in the strip. Looks at half of them, chosen by content. */
static void tally_task(void *context, uint32_t worker, uint32_t index) {
    const guessing *g = context;
    uint32_t *last = g->slots + ((size_t)worker << SLOT_BITS);
    memset(last, 0, sizeof *last << SLOT_BITS);
    const uint32_t top = index * g->strip_rows;
    const uint32_t bottom = (g->height - top < g->strip_rows) ? g->height : top + g->strip_rows;
    const uint32_t size = g->width * g->height;
    for (uint32_t y = top; y < bottom; ++y) {
        tally *tiles = g->tallies + (size_t)(y >> TAB_GUESS_BITS) * g->across;
        const uint32_t row = y * g->width;
        const uint32_t end = (size - row < g->width + KEYED) ? size - KEYED : row + g->width;
        for (uint32_t w = row / 64U; w * 64U < end; ++w) {
            uint64_t edges = ~(g->marks.left[w] | g->marks.above[w]);
            for (; edges != 0U; edges &= edges - 1U) {
                const uint32_t i = w * 64U + (uint32_t)__builtin_ctzll(edges);
                if (i < row) {
                    continue;
                }
                if (i >= end) {
                    break;
                }
                const uint32_t key = key_of(g->pixels + i);
                if ((key & 1U) != 0U) {
                    continue;
                }
                tally *t = &tiles[(i - row) >> TAB_GUESS_BITS];
                t->edges += 1U;
                uint32_t *slot = &last[key >> (32 - SLOT_BITS)];
                const uint32_t before = *slot;
                *slot = i;
                if (before != 0U && memcmp(g->pixels + before, g->pixels + i, KEYED * sizeof *g->pixels) == 0) {
                    t->repeats += 1U;
                    tally *other = &g->tallies[(size_t)(before / g->width >> TAB_GUESS_BITS) * g->across +
                                               (before % g->width >> TAB_GUESS_BITS)];
                    other->repeats += other->repeats < other->edges;
                }
            }
        }
    }
}

/* The marks of up to 32 pixels from i on. */
static inline uint32_t marks_at(const guessing *g, uint32_t i, uint32_t count) {
    const uint32_t w = i / 64U;
    const uint32_t shift = i & 63U;
    uint64_t bits = (g->marks.left[w] | g->marks.above[w]) >> shift;
    if (shift != 0U) {
        bits |= (g->marks.left[w + 1U] | g->marks.above[w + 1U]) << (64U - shift);
    }
    return (uint32_t)(bits & ((UINT64_C(1) << count) - 1U));
}

static uint8_t choose(const guessing *g, uint32_t tile_x, uint32_t tile_y) {
    const uint32_t x = (tile_x != 0U) ? tile_x << TAB_GUESS_BITS : 8U;
    const uint32_t right = (tile_x + 1U) << TAB_GUESS_BITS;
    const uint32_t count = ((right < g->width) ? right - x : (g->width > x + 1U) ? g->width - 1U - x : 0U) & ~7U;
    const uint32_t top = tile_y << TAB_GUESS_BITS;
    const uint32_t first = (top != 0U) ? top : 1U;
    const uint32_t bottom = (g->height - top < TAB_GUESS_SIDE) ? g->height : top + TAB_GUESS_SIDE;
    if (count == 0U || first >= bottom) {
        return TAB_NO_GUESS;
    }
    uint32_t edges = 0;
    for (uint32_t y = first; y < bottom; y += 2U) {
        edges += count - (uint32_t)__builtin_popcount(marks_at(g, y * g->width + x, count));
    }
    const tally t = g->tallies[(size_t)tile_y * g->across + tile_x];
    if (edges == 0U || t.edges == 0U) {
        return TAB_NO_GUESS;
    }
    const uint32_t fresh = (uint32_t)((uint64_t)edges * (t.edges - t.repeats) / t.edges);
    const uint32_t limit = (fresh * NEW_EDGE + (edges - fresh) * OLD_EDGE) / 10U;
    uint32_t least = limit + 1U;
    uint8_t best = TAB_NO_GUESS;
    for (size_t w = 0; w < sizeof tried; ++w) {
        uint32_t steps = 0;
        for (uint32_t y = first; y < bottom && steps < least; y += 2U) {
            steps += steps_of(tried[w], g->pixels + (size_t)y * g->width + x, g->width, count);
        }
        if (steps < least) {
            least = steps;
            best = tried[w];
        }
    }
    return best;
}

static void choose_task(void *context, uint32_t worker, uint32_t index) {
    guessing *g = context;
    (void)worker;
    uint32_t guessed = 0;
    for (uint32_t t = 0; t < g->across; ++t) {
        const uint8_t mode = choose(g, t, index);
        g->modes[(size_t)index * g->across + t] = mode;
        guessed += mode != TAB_NO_GUESS;
    }
    atomic_fetch_add_explicit(&g->guessed, guessed, memory_order_relaxed);
}

static uint32_t tiles_of(uint32_t side) {
    return (side + TAB_GUESS_SIDE - 1U) >> TAB_GUESS_BITS;
}

bool tab_choose_guesses(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks,
                        uint8_t *modes, uint32_t *guessed) {
    const uint32_t across = tiles_of(width);
    const uint32_t down = tiles_of(height);
    *guessed = 0;
    if ((uint64_t)width * height <= KEYED) {
        memset(modes, TAB_NO_GUESS, (size_t)across * down);
        return true;
    }
    guessing g = {
        .pixels = pixels,
        .width = width,
        .height = height,
        .across = across,
        .marks = marks,
        .modes = modes,
        .strip_rows = (STRIP / width / TAB_GUESS_SIDE + 1U) * TAB_GUESS_SIDE,
        .slots = malloc(((size_t)tab_pool_threads(pool) * sizeof *g.slots) << SLOT_BITS),
        .tallies = calloc((size_t)across * down, sizeof *g.tallies),
    };
    const bool is_fine = g.slots != NULL && g.tallies != NULL;
    if (is_fine) {
        tab_pool_run(pool, (height + g.strip_rows - 1U) / g.strip_rows, tally_task, &g);
        tab_pool_run(pool, down, choose_task, &g);
        *guessed = atomic_load(&g.guessed);
    }
    free(g.slots);
    free(g.tallies);
    return is_fine;
}

static void guess_pixels(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count, uint32_t *out) {
    uint32_t x = 0;
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        x = row_quickly(mode, p, width, count, out);
    }
#endif
    for (; x < count; ++x) {
        out[x] = minus(p[x], guess_plainly(mode, p + x, width));
    }
}

static void guess_task(void *context, uint32_t worker, uint32_t index) {
    const guessing *g = context;
    (void)worker;
    const uint8_t *modes = g->chosen + (size_t)index * g->across;
    const uint32_t top = index << TAB_GUESS_BITS;
    const uint32_t bottom = (g->height - top < TAB_GUESS_SIDE) ? g->height : top + TAB_GUESS_SIDE;
    for (uint32_t y = top; y < bottom; ++y) {
        const uint32_t *row = g->pixels + (size_t)y * g->width;
        uint32_t *out = g->out + (size_t)y * g->width;
        if (y == 0U) {
            out[0] = minus(row[0], 0xFF000000U);
            for (uint32_t x = 1; x < g->width; ++x) {
                out[x] = minus(row[x], row[x - 1U]);
            }
            continue;
        }
        out[0] = minus(row[0], *(row - g->width));
        for (uint32_t t = 0; t < g->across;) {
            uint32_t end = t + 1U;
            while (end < g->across && modes[end] == modes[t]) {
                end += 1U;
            }
            const uint32_t from = (t != 0U) ? t << TAB_GUESS_BITS : 1U;
            const uint32_t to = (end < g->across) ? end << TAB_GUESS_BITS : g->width;
            if (to > from) {
                guess_pixels(modes[t], row + from, g->width, to - from, out + from);
            }
            t = end;
        }
    }
}

void tab_guess(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, const uint8_t *modes,
               uint32_t *out) {
    guessing g = {
        .pixels = pixels,
        .width = width,
        .height = height,
        .across = tiles_of(width),
        .chosen = modes,
        .out = out,
    };
    tab_pool_run(pool, tiles_of(height), guess_task, &g);
}
