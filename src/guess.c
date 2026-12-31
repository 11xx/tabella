#include "guess.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "vectors.h"

enum {
    MODES = 14,
    STRIP = 1 << 20, /* pixels among which repeats are looked for, about */
    SLOT_BITS = 14,
    KEYED = 4, /* pixels that a key looks at */
    DENSE = 48, /* edges in a word of marks, from which on fewer of them count */
    REGION_BITS = 5, /* the side of the largest tiles, within which all are guessed or none */
    REGION = 1 << REGION_BITS,
    BLOCK_BITS = 2, /* the side of the smallest tiles */
    BLOCKS = REGION >> BLOCK_BITS,
    LEVELS = REGION_BITS - BLOCK_BITS + 1,
    FINE = 1 << 20, /* pixels, up to which small tiles are tried */
    LARGE_FINEST = 2, /* the finest of LEVELS in larger pictures */
    TURN = 60, /* what it costs to guess in another way than in the tile before, in 1/8 of a bit */
    FOR_TILE = 4, /* and for any tile */
    /* What an edge costs that is not guessed, in 1/8 of a bit. */
    NEW_EDGE = 72,
    OLD_EDGE = 12,
    FIRST = 4, /* ways to guess that are tried anywhere, the others only if one of these is worth it */
};

/* Edges of a region that were looked at, and those among them that come again. */
typedef struct tally {
    uint32_t edges, repeats;
} tally;

/* An edge that was looked at: 0 or what it has in common with those like it, and its region. */
typedef struct seen {
    uint32_t key, tile;
} seen;

typedef struct guessing {
    const uint32_t *pixels;
    uint32_t width, height, eagerness;
    uint32_t across; /* regions */
    uint32_t step; /* one row of so many is looked at */
    uint32_t finest; /* the smallest tiles, as a power of two */
    tab_marks marks;
    uint8_t *modes[LEVELS]; /* for tiles of each size */
    uint32_t tiles[LEVELS]; /* in a row */
    _Atomic uint64_t costs[LEVELS];
    uint32_t strip_rows;
    seen *slots; /* 1 << SLOT_BITS for each thread */
    tally *tallies; /* for each region */
    uint8_t *needs; /* of each region */
    tab_guesses *guesses;
    uint32_t *out;
} guessing;

/* What each block of a region costs with one way to guess, in 1/8 of a bit. */
typedef struct block_costs {
    uint32_t of[BLOCKS][BLOCKS];
} block_costs;

/* What a colour costs by how far it is from its guess, below 16 and by 16. */
static const uint8_t near_cost[16] = {0, 8, 13, 16, 19, 21, 22, 24, 25, 27, 28, 29, 30, 30, 31, 32};
static const uint8_t far_cost[16] = {0, 36, 42, 46, 49, 51, 53, 54, 56, 56, 56, 56, 56, 56, 56, 56};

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

/* Without green in red and blue. */
static inline uint32_t less_green(uint32_t p) {
    return minus(p, (p >> 8U & 255U) * 0x00010001U);
}

/* Adds what a row of up to REGION pixels costs to its blocks. */
static void add_row_plainly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count, uint32_t *costs) {
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t rest = less_green(minus(p[x], guess_plainly(mode, p + x, width)));
        for (uint32_t s = 0; s < 32U; s += 8U) {
            const uint32_t size = (uint32_t)abs((int8_t)(rest >> s & 255U));
            costs[x >> BLOCK_BITS] += (size < 16U) ? near_cost[size] : far_cost[size >> 4U];
        }
    }
}

#if TAB_VECTORS

static inline TAB_AVX2 __m256i load(const uint32_t *p) {
    return _mm256_loadu_si256((const __m256i *)(const void *)p);
}

static inline TAB_AVX2 __m256i mean_of(__m256i a, __m256i b) {
#if TAB_ARM
    return (__m256i){vhaddq_u8(a.low, b.low), vhaddq_u8(a.high, b.high)};
#else
    const __m256i odd = _mm256_and_si256(_mm256_xor_si256(a, b), _mm256_set1_epi8(1));
    return _mm256_sub_epi8(_mm256_avg_epu8(a, b), odd);
#endif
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

typedef struct cost_tables {
    __m256i near, far, greens, low;
} cost_tables;

/* All bits of the first count pixels of eight. */
static inline TAB_AVX2 __m256i first_pixels(uint32_t count) {
    const __m256i places = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    return _mm256_cmpgt_epi32(_mm256_set1_epi32((int32_t)count), places);
}

static inline TAB_AVX2 cost_tables cost_tables_all(void) {
    return (cost_tables){
        .near = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)near_cost)),
        .far = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)far_cost)),
        .greens = _mm256_broadcastsi128_si256(_mm_setr_epi8(1, -1, 1, -1, 5, -1, 5, -1, 9, -1, 9, -1, 13, -1, 13, -1)),
        .low = _mm256_set1_epi8(15),
    };
}

/* What 8 pixels cost, two of them in each quarter. */
static inline TAB_AVX2 __m256i cost_quickly(uint32_t mode, const uint32_t *p, uint32_t width, cost_tables t,
                                            __m256i mask) {
    const __m256i all = _mm256_sub_epi8(load(p), guess_quickly(mode, p, width));
    const __m256i rest =
        _mm256_and_si256(_mm256_abs_epi8(_mm256_sub_epi8(all, _mm256_shuffle_epi8(all, t.greens))), mask);
    const __m256i high = _mm256_and_si256(_mm256_srli_epi16(rest, 4), t.low);
    const __m256i cost =
        _mm256_max_epu8(_mm256_shuffle_epi8(t.near, _mm256_and_si256(rest, t.low)), _mm256_shuffle_epi8(t.far, high));
    return _mm256_sad_epu8(cost, _mm256_setzero_si256());
}

/* The same as add_row_plainly for some rows of whole regions. */
static inline __attribute__((always_inline)) TAB_AVX2 void add_rows(uint32_t mode, const uint32_t *p, uint32_t width,
                                                                    uint32_t from, uint32_t to, uint32_t step,
                                                                    block_costs *costs) {
    const cost_tables t = cost_tables_all();
    const __m256i every = _mm256_set1_epi32(-1);
    const __m256i order = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7);
    for (uint32_t y = from; y < to; y += step) {
        const uint32_t *row = p + (size_t)y * width;
        const __m256 a = _mm256_castsi256_ps(cost_quickly(mode, row, width, t, every));
        const __m256 b = _mm256_castsi256_ps(cost_quickly(mode, row + 8, width, t, every));
        const __m256 c = _mm256_castsi256_ps(cost_quickly(mode, row + 16, width, t, every));
        const __m256 d = _mm256_castsi256_ps(cost_quickly(mode, row + 24, width, t, every));
        const __m256i sums = _mm256_hadd_epi32(_mm256_castps_si256(_mm256_shuffle_ps(a, b, 0x88)),
                                               _mm256_castps_si256(_mm256_shuffle_ps(c, d, 0x88)));
        __m256i *at = (__m256i *)(void *)costs->of[y >> BLOCK_BITS];
        _mm256_storeu_si256(at, _mm256_add_epi32(_mm256_loadu_si256(at), _mm256_permutevar8x32_epi32(sums, order)));
    }
}

/* The same for rows of count pixels, which may be fewer than a region has. */
static inline __attribute__((always_inline)) TAB_AVX2 void add_short_rows(uint32_t mode, const uint32_t *p,
                                                                          uint32_t width, uint32_t count, uint32_t from,
                                                                          uint32_t to, uint32_t step,
                                                                          block_costs *costs) {
    const cost_tables t = cost_tables_all();
    for (uint32_t y = from; y < to; y += step) {
        uint32_t *at = costs->of[y >> BLOCK_BITS];
        for (uint32_t x = 0; x < count; x += 8U) {
            const __m256i cost = cost_quickly(mode, p + (size_t)y * width + x, width, t, first_pixels(count - x));
            const __m128i low = _mm256_castsi256_si128(cost);
            const __m128i high = _mm256_extracti128_si256(cost, 1);
            at[x >> BLOCK_BITS] += (uint32_t)(_mm_cvtsi128_si32(low) + _mm_extract_epi32(low, 2));
            at[(x >> BLOCK_BITS) + 1U] += (uint32_t)(_mm_cvtsi128_si32(high) + _mm_extract_epi32(high, 2));
        }
    }
}

#define EACH(DO) DO(0) DO(1) DO(2) DO(3) DO(4) DO(5) DO(6) DO(7) DO(8) DO(9) DO(10) DO(11) DO(12) DO(13)

#define SHORT_CASE(M)                                                                                                  \
    case M:                                                                                                            \
        add_short_rows(M, p, width, count, from, to, step, costs);                                                     \
        break;
#define COST_CASE(M)                                                                                                   \
    case M:                                                                                                            \
        add_rows(M, p, width, from, to, step, costs);                                                                  \
        break;
#define ROW_CASE(M)                                                                                                    \
    case M:                                                                                                            \
        for (; x + 8U <= count; x += 8U) {                                                                             \
            const __m256i rest = _mm256_sub_epi8(load(p + x), guess_quickly(M, p + x, width));                         \
            _mm256_storeu_si256((__m256i *)(void *)(out + x), rest);                                                   \
        }                                                                                                              \
        if (x < count) {                                                                                               \
            const __m256i rest = _mm256_sub_epi8(load(p + x), guess_quickly(M, p + x, width));                         \
            _mm256_maskstore_epi32((int *)(void *)(out + x), first_pixels(count - x), rest);                           \
        }                                                                                                              \
        break;

static TAB_AVX2 void add_rows_quickly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t from, uint32_t to,
                                      uint32_t step, block_costs *costs) {
    switch (mode) { EACH(COST_CASE) }
}

static TAB_AVX2 void add_short_rows_quickly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count,
                                            uint32_t from, uint32_t to, uint32_t step, block_costs *costs) {
    switch (mode) { EACH(SHORT_CASE) }
}

static TAB_AVX2 void row_quickly(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count, uint32_t *out) {
    uint32_t x = 0;
    switch (mode) { EACH(ROW_CASE) }
}

#endif

/* A number that four pixels have in common with few others. */
static inline uint32_t key_of(const uint32_t *p) {
    const uint64_t a = p[0] | (uint64_t)p[1] << 32U;
    const uint64_t b = p[2] | (uint64_t)p[3] << 32U;
    const uint64_t h = (a * UINT64_C(0x9E3779B97F4A7C15)) ^ (b * UINT64_C(0xC2B2AE3D27D4EB4F) >> 7U);
    return (uint32_t)((h ^ h >> 31U) * UINT64_C(0x9E3779B97F4A7C15) >> 32U);
}

/* Which of the edges in a word count: a part of them that content chooses, smaller where there are many. */
static inline uint32_t choose_edges(const guessing *g, uint32_t base, uint64_t edges, uint32_t *chosen) {
    const uint32_t few = (__builtin_popcountll(edges) >= DENSE) ? 30U : 31U;
    uint32_t count = 0;
    for (; edges != 0U; edges &= edges - 1U) {
        const uint32_t i = base + (uint32_t)__builtin_ctzll(edges);
        const uint32_t *p = g->pixels + i;
        chosen[count] = i;
        count += (p[0] * 0x9E3779B1U + p[1] * 0x85EBCA77U) >> few == 0U;
    }
    return count;
}

/* Counts in each tile of a strip how many of the chosen edges come again in the strip. */
static void tally_task(void *context, uint32_t worker, uint32_t index) {
    const guessing *g = context;
    seen *last = g->slots + ((size_t)worker << SLOT_BITS);
    memset(last, 0, sizeof *last << SLOT_BITS);
    const uint32_t top = index * g->strip_rows;
    const uint32_t bottom = (g->height - top < g->strip_rows) ? g->height : top + g->strip_rows;
    const uint32_t size = g->width * g->height;
    for (uint32_t y = top; y < bottom; ++y) {
        tally *tiles = g->tallies + (size_t)(y >> REGION_BITS) * g->across;
        const uint32_t row = y * g->width;
        const uint32_t end = (size - row < g->width + KEYED) ? size - KEYED : row + g->width;
        for (uint32_t i = row; i < end; i = (i & ~63U) + 64U) {
            const uint32_t base = i & ~63U;
            uint64_t edges = ~(g->marks.left[i / 64U] | g->marks.above[i / 64U]) & UINT64_MAX << (i & 63U);
            edges &= (end - base < 64U) ? (UINT64_C(1) << (end & 63U)) - 1U : UINT64_MAX;
            uint32_t chosen[64];
            const uint32_t count = choose_edges(g, base, edges, chosen);
            for (uint32_t k = 0; k < count; ++k) {
                const uint32_t key = key_of(g->pixels + chosen[k]);
                tally *t = &tiles[(chosen[k] - row) >> REGION_BITS];
                seen *slot = &last[key >> (32 - SLOT_BITS)];
                const seen before = *slot;
                *slot = (seen){.key = key | 1U, .tile = (uint32_t)(t - g->tallies)};
                t->edges += 1U;
                if (before.key == (key | 1U)) {
                    t->repeats += 1U;
                    tally *other = &g->tallies[before.tile];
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

/* What a region costs when its pixels stay as they are. */
static uint32_t cost_as_is(const guessing *g, uint32_t region_x, uint32_t region_y) {
    const uint32_t x = region_x << REGION_BITS;
    const uint32_t top = region_y << REGION_BITS;
    const uint32_t count = (g->width - x < REGION) ? g->width - x : REGION;
    const uint32_t bottom = (g->height - top < REGION) ? g->height : top + REGION;
    uint32_t edges = 0;
    for (uint32_t y = (top != 0U) ? top : g->step; y < bottom; y += g->step) {
        edges += count - (uint32_t)__builtin_popcount(marks_at(g, y * g->width + x, count));
    }
    const tally t = g->tallies[(size_t)region_y * g->across + region_x];
    if (edges == 0U || t.edges == 0U) {
        return 0;
    }
    const uint32_t fresh = (uint32_t)((uint64_t)edges * (t.edges - t.repeats) / t.edges);
    return (fresh * NEW_EDGE + (edges - fresh) * OLD_EDGE) / 8U;
}

static void cost_of_mode(const guessing *g, uint32_t mode, uint32_t region_x, uint32_t region_y, block_costs *costs) {
    const uint32_t x = region_x << REGION_BITS;
    const uint32_t top = region_y << REGION_BITS;
    const uint32_t count = (g->width - x < REGION) ? g->width - x : REGION;
    const uint32_t rows = (g->height - top < REGION) ? g->height - top : REGION;
    const uint32_t *p = g->pixels + (size_t)top * g->width + x;
    const uint32_t first = (top != 0U) ? 0U : g->step;
    memset(costs, 0, sizeof *costs);
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        if (count == REGION) {
            add_rows_quickly(mode, p, g->width, first, rows, g->step, costs);
        } else {
            add_short_rows_quickly(mode, p, g->width, count, first, rows, g->step, costs);
        }
        return;
    }
#endif
    for (uint32_t y = first; y < rows; y += g->step) {
        add_row_plainly(mode, p + (size_t)y * g->width, g->width, count, costs->of[y >> BLOCK_BITS]);
    }
}

/* Chooses the cheapest way for each tile in a region, for tiles of one size. Returns what they cost. */
static inline __attribute__((always_inline)) uint64_t choose_tiles(const guessing *g, const block_costs *costs,
                                                                   uint32_t level, uint32_t region_x,
                                                                   uint32_t region_y) {
    const uint32_t bits = BLOCK_BITS + level;
    const uint32_t most = 1U << (REGION_BITS - bits); /* tiles in a row of the region */
    const uint32_t left = region_x << (REGION_BITS - bits);
    const uint32_t top = region_y << (REGION_BITS - bits);
    const uint32_t across = (g->tiles[level] - left < most) ? g->tiles[level] - left : most;
    uint64_t sum = 0;
    for (uint32_t ty = 0; ty < most && (top + ty) << bits < g->height; ++ty) {
        uint32_t least[BLOCKS];
        uint32_t best[BLOCKS] = {0};
        memset(least, 0xFF, sizeof least);
        for (uint32_t m = 1; m < MODES; ++m) {
            const uint32_t *cost = costs[m].of[ty];
            for (uint32_t tx = 0; tx < BLOCKS; ++tx) {
                best[tx] = (cost[tx] < least[tx]) ? m : best[tx];
                least[tx] = (cost[tx] < least[tx]) ? cost[tx] : least[tx];
            }
        }
        uint8_t *modes = g->modes[level] + (size_t)(top + ty) * g->tiles[level] + left;
        uint32_t before = (left != 0U) ? *(modes - 1) : (uint32_t)TAB_NO_GUESS;
        for (uint32_t tx = 0; tx < across; ++tx) {
            const uint32_t same = (before != TAB_NO_GUESS) ? costs[before].of[ty][tx] : UINT32_MAX;
            const bool stays = same <= least[tx] + TURN;
            before = stays ? before : best[tx];
            sum += (uint64_t)(stays ? same : least[tx] + TURN) * g->step + FOR_TILE;
            modes[tx] = (uint8_t)before;
        }
    }
    return sum;
}

/* Turns the costs of tiles into those of tiles twice as large. */
static inline __attribute__((always_inline)) void join_tiles(block_costs *costs, uint32_t level) {
    const uint32_t across = BLOCKS >> (level + 1U);
    for (uint32_t m = 1; m < MODES; ++m) {
        for (uint32_t y = 0; y < across; ++y) {
            const uint32_t *a = costs[m].of[2U * y];
            const uint32_t *b = costs[m].of[2U * y + 1U];
            for (uint32_t x = 0; x < across; ++x) {
                costs[m].of[y][x] = a[2U * x] + a[2U * x + 1U] + b[2U * x] + b[2U * x + 1U];
            }
        }
    }
}

static inline __attribute__((always_inline)) void choose_sizes(const guessing *g, block_costs *costs, uint32_t region_x,
                                                               uint32_t region_y, uint64_t *sums) {
    for (uint32_t level = 0; level < LEVELS; ++level) {
        if (level >= g->finest) {
            sums[level] += choose_tiles(g, costs, level, region_x, region_y);
        }
        if (level + 1U < LEVELS) {
            join_tiles(costs, level);
        }
    }
}

#if TAB_X86
static TAB_AVX2 void choose_sizes_quickly(const guessing *g, block_costs *costs, uint32_t region_x, uint32_t region_y,
                                          uint64_t *sums) {
    choose_sizes(g, costs, region_x, region_y, sums);
}
#endif

static uint32_t cost_of_region(const block_costs *costs) {
    uint32_t sum = 0;
    for (uint32_t y = 0; y < BLOCKS; ++y) {
        for (uint32_t x = 0; x < BLOCKS; ++x) {
            sum += costs->of[y][x];
        }
    }
    return sum;
}

/* Costs of all ways to guess a region. Returns those of the best one, or more when it is not worth it anyway. */
static uint32_t cost_region(const guessing *g, uint32_t limit, uint32_t region_x, uint32_t region_y,
                            block_costs *costs) {
    static const uint8_t order[MODES - 1] = {1, 2, 7, 12, 11, 5, 10, 3, 4, 6, 8, 9, 13};
    uint32_t least = UINT32_MAX;
    for (uint32_t k = 0; k < sizeof order; ++k) {
        if (k == FIRST && least > limit) {
            break;
        }
        cost_of_mode(g, order[k], region_x, region_y, &costs[order[k]]);
        const uint32_t cost = cost_of_region(&costs[order[k]]);
        least = (cost < least) ? cost : least;
    }
    return least;
}

static void choose_task(void *context, uint32_t worker, uint32_t index) {
    guessing *g = context;
    (void)worker;
    uint64_t sums[LEVELS] = {0};
    for (uint32_t r = 0; r < g->across; ++r) {
        uint8_t *need = &g->needs[(size_t)index * g->across + r];
        *need = 255;
        const uint32_t as_is = cost_as_is(g, r, index);
        if (as_is == 0U) {
            continue;
        }
        block_costs costs[MODES];
        const uint32_t least = cost_region(g, as_is * g->eagerness, r, index, costs);
        const uint32_t ratio = (least + as_is - 1U) / as_is;
        if (ratio > g->eagerness) {
            continue;
        }
        *need = (uint8_t)ratio;
#if TAB_X86
        if (tab_cpu_has_avx2()) {
            choose_sizes_quickly(g, costs, r, index, sums);
            continue;
        }
#endif
        choose_sizes(g, costs, r, index, sums);
    }
    for (uint32_t level = 0; level < LEVELS; ++level) {
        atomic_fetch_add_explicit(&g->costs[level], sums[level], memory_order_relaxed);
    }
}

static uint32_t tiles_of(uint32_t side, uint32_t bits) {
    return (side + (1U << bits) - 1U) >> bits;
}

bool tab_guesses_choose(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks,
                        uint32_t eagerness, tab_guesses *guesses) {
    const uint32_t size = width * height;
    const uint32_t regions = tiles_of(height, REGION_BITS);
    *guesses = (tab_guesses){0};
    if (size <= KEYED) {
        return true;
    }
    guessing g = {
        .pixels = pixels,
        .width = width,
        .height = height,
        .across = tiles_of(width, REGION_BITS),
        .eagerness = eagerness,
        .step = (size <= FINE) ? 1U : 2U,
        .finest = (size <= FINE) ? 0U : LARGE_FINEST,
        .marks = marks,
        .strip_rows = (STRIP / width / REGION + 1U) * REGION,
        .slots = malloc(((size_t)tab_pool_threads(pool) * sizeof *g.slots) << SLOT_BITS),
        .tallies = calloc((size_t)tiles_of(width, REGION_BITS) * regions, sizeof *g.tallies),
        .needs = malloc((size_t)tiles_of(width, REGION_BITS) * regions),
    };
    bool is_fine = g.slots != NULL && g.tallies != NULL && g.needs != NULL;
    for (uint32_t level = g.finest; level < LEVELS; ++level) {
        const uint32_t bits = BLOCK_BITS + level;
        g.tiles[level] = tiles_of(width, bits);
        g.modes[level] = calloc(g.tiles[level], tiles_of(height, bits));
        is_fine = is_fine && g.modes[level] != NULL;
    }
    if (is_fine) {
        tab_pool_run(pool, (height + g.strip_rows - 1U) / g.strip_rows, tally_task, &g);
        tab_pool_run(pool, regions, choose_task, &g);
        uint32_t best = LEVELS - 1U;
        for (uint32_t level = best; level-- > g.finest;) {
            best = (atomic_load(&g.costs[level]) < atomic_load(&g.costs[best])) ? level : best;
        }
        const uint32_t bits = BLOCK_BITS + best;
        *guesses = (tab_guesses){
            .bits = bits,
            .across = g.tiles[best],
            .down = tiles_of(height, bits),
            .modes = g.modes[best],
            .needs = malloc((size_t)g.tiles[best] * tiles_of(height, bits)),
        };
        g.modes[best] = NULL;
        is_fine = guesses->needs != NULL;
        for (uint32_t t = 0; is_fine && t < guesses->across * guesses->down; ++t) {
            const uint32_t x = t % guesses->across >> (REGION_BITS - bits);
            const uint32_t y = t / guesses->across >> (REGION_BITS - bits);
            guesses->needs[t] = g.needs[(size_t)y * g.across + x];
        }
    }
    free(g.needs);
    for (uint32_t level = 0; level < LEVELS; ++level) {
        free(g.modes[level]);
    }
    free(g.slots);
    free(g.tallies);
    return is_fine;
}

uint32_t tab_guesses_share(const tab_guesses *guesses, uint32_t eagerness) {
    const uint32_t tiles = guesses->across * guesses->down;
    uint32_t guessed = 0;
    for (uint32_t t = 0; t < tiles; ++t) {
        guessed += guesses->needs[t] <= eagerness;
    }
    return (tiles != 0U) ? (uint32_t)((uint64_t)guessed * 100U / tiles) : 0U;
}

void tab_guesses_close(tab_guesses *guesses) {
    free(guesses->needs);
    free(guesses->modes);
}

static void guess_pixels(uint32_t mode, const uint32_t *p, uint32_t width, uint32_t count, uint32_t *out) {
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        row_quickly(mode, p, width, count, out);
        return;
    }
#endif
    for (uint32_t x = 0; x < count; ++x) {
        out[x] = minus(p[x], guess_plainly(mode, p + x, width));
    }
}

/* Finds out for each tile what green says about red and blue in some rows of tiles, and takes that off. */
static void cross_tiles(const guessing *g, uint32_t top, uint32_t bottom) {
    static const tab_cross all = {TAB_CROSS_ONE, TAB_CROSS_ONE, 0};
    const tab_guesses *s = g->guesses;
    const uint32_t side = 1U << s->cross_bits;
    for (; top < bottom; top += side) {
        const uint32_t end = (bottom - top < side) ? bottom : top + side;
        const uint32_t row = (top >> s->bits) * s->across;
        tab_cross *cross = s->cross + (size_t)(top >> s->cross_bits) * s->cross_across;
        tab_cross before = all;
        for (uint32_t t = 0; t < s->cross_across; ++t) {
            const uint32_t left = t << s->cross_bits;
            const uint32_t count = (g->width - left < side) ? g->width - left : side;
            uint32_t *tile = g->out + (size_t)top * g->width + left;
            const bool is_guessed = tab_guess_mode(s, row + (left >> s->bits), g->eagerness) != TAB_NO_GUESS;
            before = is_guessed ? tab_cross_choose(tile, g->width, count, end - top, before) : all;
            for (uint32_t y = top; y < end; ++y) {
                tab_cross_row(before, g->out + (size_t)y * g->width + left, count);
            }
            cross[t] = before;
        }
    }
}

static void guess_row(const guessing *g, uint32_t y) {
    const tab_guesses *s = g->guesses;
    const uint32_t tiles = (y >> s->bits) * s->across;
    const uint32_t *row = g->pixels + (size_t)y * g->width;
    uint32_t *out = g->out + (size_t)y * g->width;
    if (y == 0U) {
        out[0] = minus(row[0], 0xFF000000U);
        for (uint32_t x = 1; x < g->width; ++x) {
            out[x] = minus(row[x], row[x - 1U]);
        }
        return;
    }
    out[0] = minus(row[0], *(row - g->width));
    for (uint32_t t = 0; t < s->across;) {
        const uint32_t mode = tab_guess_mode(s, tiles + t, g->eagerness);
        uint32_t end = t + 1U;
        while (end < s->across && tab_guess_mode(s, tiles + end, g->eagerness) == mode) {
            end += 1U;
        }
        const uint32_t from = (t != 0U) ? t << s->bits : 1U;
        const uint32_t to = (end < s->across) ? end << s->bits : g->width;
        if (to > from) {
            guess_pixels(mode, row + from, g->width, to - from, out + from);
        }
        t = end;
    }
}

static void guess_task(void *context, uint32_t worker, uint32_t index) {
    const guessing *g = context;
    (void)worker;
    const uint32_t top = index << REGION_BITS;
    const uint32_t bottom = (g->height - top < REGION) ? g->height : top + REGION;
    for (uint32_t y = top; y < bottom; ++y) {
        guess_row(g, y);
    }
    cross_tiles(g, top, bottom);
}

bool tab_guess(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_guesses *guesses,
               uint32_t eagerness, uint32_t *out) {
    guesses->cross_bits = (guesses->bits + 2U < REGION_BITS) ? guesses->bits + 2U : REGION_BITS;
    guesses->cross_across = tiles_of(width, guesses->cross_bits);
    guesses->cross_down = tiles_of(height, guesses->cross_bits);
    guesses->cross = malloc((size_t)guesses->cross_across * guesses->cross_down * sizeof *guesses->cross);
    if (guesses->cross == NULL) {
        return false;
    }
    guessing g = {
        .pixels = pixels,
        .width = width,
        .height = height,
        .eagerness = eagerness,
        .guesses = guesses,
        .out = out,
    };
    tab_pool_run(pool, tiles_of(height, REGION_BITS), guess_task, &g);
    return true;
}
