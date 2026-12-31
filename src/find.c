#include "find.h"

#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "near.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    WAYS = 4,
    MOST_SLOT_BITS = 14,
    LEAST_SLOT_BITS = 6,
    MOST_LENGTH = 4096,
    MOST_DISTANCE = (1 << 20) - TAB_NEAR_CODES,
    PLACE_BITS = 28, /* enough for every pixel of the largest picture */
    DENSE = 48, /* edges in a word of marks, from which on few keys count in a noisy picture */
    FEW = 3, /* bits of a key that are 0 where it counts even so */
    KEYED = 4, /* pixels that a key may look at */
    /* Misses in a row, as a power of two, that make each step longer by a pixel, and the most that it is longer. */
    PATIENCE = 5,
    STRIDE = 8,
    NOISY_PATIENCE = 3,
    NOISY_STRIDE = 30,
    NODES = 1 << 14,
    ENOUGH_NODES = 1 << 12, /* so many are written as soon as nothing can change them */
    OPEN = 32, /* room for copies that may still go on */
    SURE = 256, /* pixels that a copy still has to go for other ones not to be looked for */
    BEFORE_END = 96, /* pixels before its end from where on they are again */
    ENOUGH = 32, /* pixels that a copy which costs no more has to go for others not to be looked for here */
    LONG = 8, /* pixels of a long key */
    SOME = 3, /* bits of a key that are 0 where the long one counts too */
};

/* The code of a distance for each of 8 rows and 7 columns to the right up to 8 to the left, or 0. */
static const uint8_t near_codes[8][16] = {
    {0, 0, 0, 0, 0, 0, 0, 0, 2, 6, 14, 24, 40, 56, 74, 97},
    {80, 60, 44, 28, 18, 10, 4, 1, 3, 9, 17, 27, 43, 59, 79, 102},
    {88, 64, 48, 34, 22, 12, 8, 5, 7, 11, 21, 33, 47, 63, 87, 103},
    {92, 72, 54, 39, 30, 20, 16, 13, 15, 19, 29, 38, 53, 71, 91, 106},
    {101, 84, 68, 50, 37, 32, 26, 23, 25, 31, 36, 49, 67, 83, 100, 111},
    {110, 96, 78, 66, 52, 46, 42, 35, 41, 45, 51, 65, 77, 95, 109, 116},
    {115, 105, 94, 82, 70, 62, 58, 55, 57, 61, 69, 81, 93, 104, 114, 119},
    {118, 113, 108, 99, 90, 86, 76, 73, 75, 85, 89, 98, 107, 112, 117, 120},
};

/* y is the row that is nearest to the distance, with up to 7 pixels to the right. */
static inline uint32_t code_in_row(uint32_t distance, uint32_t width, uint32_t y) {
    if (y < 8U && width > 16U) {
        const int32_t x = (int32_t)distance - (int32_t)(y * width);
        if (x >= -7 && x <= 8 && near_codes[y][x + 7] != 0U) {
            return near_codes[y][x + 7];
        }
    }
    return distance + TAB_NEAR_CODES;
}

/* A place between two pixels, and the cheapest way there. */
typedef struct tab_node {
    uint32_t at;
    uint32_t cost;
    uint32_t from; /* another node */
    uint32_t distance; /* of the copy between them, or 0 for a pixel, or 1 with IS_CACHED added */
} tab_node;

#define IS_CACHED 0x80000000U

/* A copy that may end anywhere before end. */
typedef struct open_copy {
    uint32_t end;
    uint32_t cost; /* up to its start, and of its distance */
    uint32_t start, node, distance;
} open_copy;

typedef struct finder {
    const tab_search *s;
    const uint32_t *p;
    const uint64_t *left;
    const uint64_t *above;
    uint32_t (*recent)[WAYS];
    uint32_t slot_shift;
    uint32_t *cache;
    tab_node *nodes;
    uint32_t from, to;
    uint32_t oldest; /* no copy begins before */
    uint32_t keyed; /* pixels behind have no key */
    uint32_t missed; /* edges in a row without a copy */
    uint32_t look_from; /* the next edge at which it is worth looking */
    float rows; /* 1 / width */
    /* In rising order of their ends and of their costs, since one that ends earlier and costs more is no use. */
    open_copy open[OPEN];
    uint32_t open_first, open_end; /* those from the first one up to the end are open */
    uint32_t left_price, above_price; /* of the distances 1 and width */
    uint32_t length_price[MOST_LENGTH + 1];
} finder;

/* A slot in up to 14 of the upper bits and a tag in the 4 below. */
static inline uint32_t key_of(const uint32_t *p, uint32_t pixels) {
    const uint64_t a = p[0] | (uint64_t)p[1] << 32U;
    const uint64_t b = (pixels == 4U) ? p[2] | (uint64_t)p[3] << 32U : 0U;
    uint64_t h = (a * UINT64_C(0x9E3779B97F4A7C15)) ^ ((b + 0x7F4A7C15U) * UINT64_C(0xC2B2AE3D27D4EB4F));
    h ^= h >> 29U;
    return (uint32_t)((h * UINT64_C(0x9E3779B97F4A7C15)) >> 32U);
}

/* The same for more pixels, which finds what repeats for longer among all that begins alike. */
static inline uint32_t long_key_of(const uint32_t *p) {
    uint64_t h = 0;
    for (uint32_t k = 0; k < LONG; k += 2U) {
        h = (h ^ (p[k] | (uint64_t)p[k + 1U] << 32U)) * UINT64_C(0x9E3779B97F4A7C15);
        h ^= h >> 32U;
    }
    return (uint32_t)((h * UINT64_C(0xC2B2AE3D27D4EB4F)) >> 32U);
}

/* What is remembered of a pixel: its place, and the tag above it. */
static inline uint32_t entry_of(uint32_t key, uint32_t i) {
    return (key >> 14U & 15U) << PLACE_BITS | i;
}

static inline void put(uint32_t *recent, uint32_t i) {
#if TAB_X86
    __m128i *r = (__m128i *)(void *)recent;
    _mm_storeu_si128(r, _mm_or_si128(_mm_slli_si128(_mm_loadu_si128(r), 4), _mm_cvtsi32_si128((int)i)));
#else
    memmove(recent + 1, recent, (WAYS - 1) * sizeof *recent);
    recent[0] = i;
#endif
}

#if TAB_X86
static inline TAB_AVX2 uint32_t same_quickly(const uint32_t *a, const uint32_t *b, uint32_t most) {
    uint32_t n = 0;
    for (; n + 8U <= most; n += 8U) {
        const __m256i equal = _mm256_cmpeq_epi32(_mm256_loadu_si256((const __m256i *)(const void *)(a + n)),
                                                 _mm256_loadu_si256((const __m256i *)(const void *)(b + n)));
        const uint32_t differ = ~(uint32_t)_mm256_movemask_epi8(equal);
        if (differ != 0U) {
            return n + (uint32_t)__builtin_ctz(differ) / 4U;
        }
    }
    while (n < most && a[n] == b[n]) {
        n += 1U;
    }
    return n;
}
#endif

static inline uint32_t same_plainly(const uint32_t *a, const uint32_t *b, uint32_t most) {
    uint32_t n = 0;
    while (n < most && a[n] == b[n]) {
        n += 1U;
    }
    return n;
}

#if TAB_X86
/* How many pixels before a and b are the same. */
static inline TAB_AVX2 uint32_t same_before_quickly(const uint32_t *a, const uint32_t *b, uint32_t most) {
    uint32_t n = 0;
    for (; n + 8U <= most; n += 8U) {
        const __m256i equal = _mm256_cmpeq_epi32(_mm256_loadu_si256((const __m256i *)(const void *)(a - n - 8)),
                                                 _mm256_loadu_si256((const __m256i *)(const void *)(b - n - 8)));
        const uint32_t differ = ~(uint32_t)_mm256_movemask_epi8(equal);
        if (differ != 0U) {
            return n + (uint32_t)__builtin_clz(differ) / 4U;
        }
    }
    while (n < most && *(a - n - 1) == *(b - n - 1)) {
        n += 1U;
    }
    return n;
}
#endif

static inline uint32_t same_before_plainly(const uint32_t *a, const uint32_t *b, uint32_t most) {
    uint32_t n = 0;
    while (n < most && *(a - n - 1) == *(b - n - 1)) {
        n += 1U;
    }
    return n;
}

/* Where pixels with this key were seen. */
static inline uint32_t *recent_of(const finder *f, uint32_t key) {
    return f->recent[key >> f->slot_shift];
}

/* Whether the long key counts too: at some edges, which content chooses so that copies have it in the same places. */
static inline bool is_long(const finder *f, uint32_t key) {
    return !f->s->is_noisy && (key & SOME) == 0U;
}

/* Where long keys were seen, behind the slots for short ones. */
static inline uint32_t *recent_long(const finder *f, uint32_t key) {
    return f->recent[(UINT32_C(1) << (32U - f->slot_shift)) + (key >> f->slot_shift)];
}

static inline bool is_edge(const finder *f, uint32_t i) {
    return (f->left[i / 64U] >> (i & 63U) & 1U) == 0U;
}

/*
 * The bits of a key that have to be 0 for it to count. Where few pixels equal the one before, copies are rare, and long
 * ones are found by few keys as well. Content chooses them, so that a copy has them at the same places.
 */
static inline uint32_t needed_at(const finder *f, uint32_t i) {
    return (f->s->is_noisy && (uint32_t)__builtin_popcountll(~f->left[i / 64U]) >= DENSE) ? FEW : 0U;
}

static inline uint32_t next_edge(const finder *f, uint32_t i) {
    return i + tab_run_from(f->left, i);
}

static inline uint32_t distance_price(const finder *f, uint32_t distance, uint32_t *code) {
    const uint32_t row = (distance < 8U * f->s->width) ? (uint32_t)((float)(distance + 7U) * f->rows) : 8U;
    *code = code_in_row(distance, f->s->width, row);
    return f->s->prices->distance[tab_prefix_of(*code).symbol];
}

/* Adds a copy unless another one is as cheap and goes as far, and drops those that are not needed with it. */
static inline void open_one(finder *f, open_copy c) {
    uint32_t k = f->open_end; /* the first one that goes as far */
    while (k > f->open_first && f->open[k - 1U].end >= c.end) {
        k -= 1U;
    }
    if (k < f->open_end && f->open[k].cost <= c.cost) {
        return;
    }
    uint32_t first = k; /* those from first up to k cost more and end before */
    while (first > f->open_first && f->open[first - 1U].cost >= c.cost) {
        first -= 1U;
    }
    k += k < f->open_end && f->open[k].end == c.end;
    if (first < k) {
        const uint32_t gone = k - first - 1U;
        f->open[first] = c;
        for (; gone != 0U && k < f->open_end; ++k) {
            f->open[k - gone] = f->open[k];
        }
        f->open_end -= gone;
        return;
    }
    if (f->open_end == OPEN) {
        if (f->open_first == 0U) {
            return;
        }
        for (uint32_t m = f->open_first; m < OPEN; ++m) {
            f->open[m - f->open_first] = f->open[m];
        }
        first -= f->open_first;
        f->open_end -= f->open_first;
        f->open_first = 0;
    }
    for (uint32_t m = f->open_end; m > first; --m) {
        f->open[m] = f->open[m - 1U];
    }
    f->open[first] = c;
    f->open_end += 1U;
}

/* Whether a copy goes on from this far away, so that it need not be measured again. */
static inline bool is_open(const finder *f, uint32_t distance) {
    for (uint32_t k = f->open_first; k < f->open_end; ++k) {
        if (f->open[k].distance == distance) {
            return true;
        }
    }
    return false;
}

/* Lets a copy begin at a node. price is that of its distance. */
static inline void open_at(finder *f, uint32_t node, uint32_t end, uint32_t distance, uint32_t price) {
    const uint32_t start = f->nodes[node].at;
    end = (end > f->to) ? f->to : end;
    end = (end > start + MOST_LENGTH) ? start + MOST_LENGTH : end;
    open_one(f, (open_copy){
                    .end = end,
                    .cost = f->nodes[node].cost + price,
                    .start = start,
                    .node = node,
                    .distance = distance,
                });
}

/* The first node that is at most back pixels before the given one. */
static inline uint32_t node_before(const finder *f, uint32_t node, uint32_t back) {
    const uint32_t from = f->nodes[node].at - back;
    if (node == 0U || f->nodes[node - 1U].at < from) {
        return node;
    }
    uint32_t low = 0;
    while (low < node) {
        const uint32_t middle = (low + node) / 2U;
        if (f->nodes[middle].at < from) {
            low = middle + 1U;
        } else {
            node = middle;
        }
    }
    return node;
}

/* Which of the ways of a slot have a tag, as bits. */
static inline uint32_t ways_with(const uint32_t *recent, uint32_t tag) {
#if TAB_X86
    const __m128i all = _mm_loadu_si128((const __m128i *)(const void *)recent);
    const __m128i apart = _mm_srli_epi32(_mm_xor_si128(all, _mm_set1_epi32((int)tag)), PLACE_BITS);
    return (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(apart, _mm_setzero_si128())));
#else
    uint32_t ways = 0;
    for (uint32_t k = 0; k < WAYS; ++k) {
        ways |= (uint32_t)((recent[k] ^ tag) >> PLACE_BITS == 0U) << k;
    }
    return ways;
#endif
}

/* Looks for copies of the pixels from i on, which begin with an edge. Returns whether there were any. */
static inline __attribute__((always_inline)) bool look(finder *f, uint32_t node, const uint32_t *recent, uint32_t key,
                                                       uint32_t i, bool is_quick) {
    const uint32_t *p = f->p;
    const uint32_t tag = entry_of(key, 0);
    const uint32_t farthest = i - f->nodes[0].at;
    bool is_found = false;
    uint32_t must = i + 1U; /* a copy has to go beyond, since one that costs less reaches it */
    for (uint32_t k = f->open_first; k < f->open_end && f->open[k].cost <= f->nodes[node].cost; ++k) {
        must = f->open[k].end;
    }
    if (must >= i + ENOUGH) {
        return true;
    }
    for (uint32_t ways = ways_with(recent, tag); ways != 0U; ways &= ways - 1U) {
        const uint32_t c = recent[__builtin_ctz(ways)] ^ tag;
        if (c < f->oldest || i - c > MOST_DISTANCE) {
            break;
        }
        if (is_open(f, i - c)) {
            is_found = true;
            continue;
        }
        if (p[c] != p[i] || p[c + must - i] != p[must]) {
            continue;
        }
        const uint32_t most_back = (farthest < c) ? farthest : c - 1U;
        uint32_t length;
        uint32_t back;
#if TAB_X86
        length = is_quick ? same_quickly(p + c, p + i, f->to - i) : same_plainly(p + c, p + i, f->to - i);
        back = is_quick ? same_before_quickly(p + c, p + i, most_back) : same_before_plainly(p + c, p + i, most_back);
#else
        (void)is_quick;
        length = same_plainly(p + c, p + i, f->to - i);
        back = same_before_plainly(p + c, p + i, most_back);
#endif
        uint32_t code;
        const uint32_t price = distance_price(f, i - c, &code);
        const uint32_t start = (back != 0U) ? node_before(f, node, back) : node;
        if (f->nodes[start].at + MOST_LENGTH > i) {
            open_at(f, start, i + length, i - c, price);
        }
        must = (i + length > must) ? i + length : must;
        is_found = true;
    }
    return is_found;
}

/* Looks for copies at the edge i, unless many edges before had none, and remembers it. */
static inline __attribute__((always_inline)) void look_and_remember(finder *f, uint32_t node, uint32_t i,
                                                                    bool is_quick) {
    const uint32_t patience = f->s->is_noisy ? NOISY_PATIENCE : PATIENCE;
    const uint32_t most_stride = f->s->is_noisy ? NOISY_STRIDE : STRIDE;
    const uint32_t key = key_of(f->p + i, f->s->key_pixels);
    if ((key & needed_at(f, i)) != 0U) {
        return;
    }
    const bool longs = is_long(f, key);
    const uint32_t more = longs ? long_key_of(f->p + i) : 0U;
    if (i >= f->look_from) {
        bool is_found = longs && look(f, node, recent_long(f, more), more, i, is_quick);
        is_found |= look(f, node, recent_of(f, key), key, i, is_quick);
        f->missed = is_found ? 0U : f->missed + 1U;
        const uint32_t stride = f->missed >> patience;
        f->look_from = is_found ? i : i + 1U + ((stride < most_stride) ? stride : most_stride);
    }
    put(recent_of(f, key), entry_of(key, i));
    if (longs) {
        put(recent_long(f, more), entry_of(more, i));
    }
}

/*
 * Takes the edges from i up to end into the memory. The cache gets the colours themselves, or for a trace 1 and the
 * pixels where they are.
 */
static inline __attribute__((always_inline)) void pass(finder *f, uint32_t i, uint32_t end, bool is_trace) {
    const uint32_t bits = f->s->cache_bits;
    while (i < end) {
        const uint32_t base = i & ~63U;
        uint64_t edges = ~f->left[i / 64U] & (UINT64_MAX << (i & 63U));
        if (end - base < 64U) {
            edges &= (UINT64_C(1) << (end & 63U)) - 1U;
        }
        const uint32_t needed = needed_at(f, i);
        for (; edges != 0U; edges &= edges - 1U) {
            const uint32_t n = base + (uint32_t)__builtin_ctzll(edges);
            if (bits != 0U) {
                f->cache[tab_place_of(f->p[n], bits)] = is_trace ? n + 1U : f->p[n];
            }
            const uint32_t key = key_of(f->p + n, f->s->key_pixels);
            if ((key & needed) == 0U && n < f->keyed && n != 0U && !f->s->has_runs_only) {
                put(recent_of(f, key), entry_of(key, n));
                if (is_long(f, key)) {
                    const uint32_t more = long_key_of(f->p + n);
                    put(recent_long(f, more), entry_of(more, n));
                }
            }
        }
        i = base + 64U;
    }
}

/* What is written for a pixel that is not in the cache. */
static inline uint32_t value_of(const tab_search *s, uint32_t pixel) {
    return (s->replace != NULL) ? s->replace(s->context, pixel) : pixel;
}

/* What a pixel costs that is not copied. */
static inline uint32_t pixel_price(const tab_search *s, uint32_t pixel, bool is_cached) {
    const tab_prices *p = s->prices;
    if (is_cached) {
        return p->green[TAB_FIRST_CACHED + tab_place_of(pixel, s->cache_bits)];
    }
    const uint32_t value = value_of(s, pixel);
    return (uint32_t)p->green[value >> 8U & 255U] + p->red[value >> 16U & 255U] + p->blue[value & 255U] +
           p->alpha[value >> 24U];
}

/* Writes the way to a node, the last one, and begins again there. */
static uint32_t write_way(finder *f, uint32_t last, tab_token *out) {
    tab_node *nodes = f->nodes;
    uint32_t count = 0;
    for (uint32_t n = last; n != 0U; n = nodes[n].from) {
        count += 1U;
    }
    tab_token *to = out + count;
    for (uint32_t n = last; n != 0U; n = nodes[n].from) {
        const uint32_t i = nodes[nodes[n].from].at;
        const uint32_t distance = nodes[n].distance;
        const uint32_t pixel = f->p[i];
        if (distance == 0U) {
            *--to = (tab_token){value_of(f->s, pixel), 0};
        } else if (distance == IS_CACHED) {
            *--to = (tab_token){tab_place_of(pixel, f->s->cache_bits), TAB_IN_CACHE};
        } else {
            uint32_t code;
            (void)distance_price(f, distance, &code);
            *--to = (tab_token){code, nodes[n].at - i};
        }
    }
    nodes[0] = (tab_node){.at = nodes[last].at};
    return count;
}

/* The cheapest way to j by a copy that is open, if it costs less than node says. Closes those that end there. */
static inline void arrive(finder *f, uint32_t j, tab_node *node) {
    for (uint32_t k = f->open_first; k < f->open_end; ++k) {
        const open_copy *c = &f->open[k];
        if (c->cost >= node->cost) {
            break;
        }
        const uint32_t cost = c->cost + f->length_price[j - c->start];
        if (cost < node->cost) {
            *node = (tab_node){.at = j, .cost = cost, .from = c->node, .distance = c->distance};
        }
    }
    while (f->open_first < f->open_end && f->open[f->open_first].end <= j) {
        f->open_first += 1U;
    }
    if (f->open_first == f->open_end) {
        f->open_first = 0;
        f->open_end = 0;
    }
}

/* Goes from node to node: the edges, and the ends of copies. Returns how many tokens it has written. */
static inline __attribute__((always_inline)) uint32_t find(finder *f, tab_token *out, bool is_quick) {
    const tab_search *s = f->s;
    const uint32_t bits = s->cache_bits;
    uint32_t written = 0;
    uint32_t n = 0;
    uint32_t i = f->from;
    f->nodes[0] = (tab_node){.at = i};
    while (i < f->to) {
        const bool edge = is_edge(f, i);
        const uint32_t pixel = f->p[i];
        bool is_cached = false;
        if (edge) {
            if (bits != 0U) {
                uint32_t *place = &f->cache[tab_place_of(pixel, bits)];
                is_cached = *place == pixel;
                *place = pixel;
            }
            if (!s->has_runs_only && i < f->keyed && i != 0U) {
                look_and_remember(f, n, i, is_quick);
            }
        } else {
            is_cached = bits != 0U;
            open_at(f, n, next_edge(f, i), 1, f->left_price);
        }
        if ((f->above[i / 64U] >> (i & 63U) & 1U) != 0U && !is_open(f, s->width)) {
            open_at(f, n, i + tab_run_from(f->above, i), s->width, f->above_price);
        }
        uint32_t j = i + 1U;
        if (!edge && !(j < f->to && is_edge(f, j)) && f->open_end != 0U) {
            const uint32_t e = next_edge(f, i);
            j = (e < f->open[f->open_first].end) ? e : f->open[f->open_first].end;
            f->nodes[n + 1U] = (tab_node){.cost = UINT32_MAX};
        } else {
            f->nodes[n + 1U] = (tab_node){
                .at = j,
                .cost = f->nodes[n].cost + pixel_price(s, pixel, is_cached),
                .from = n,
                .distance = is_cached ? IS_CACHED : 0U,
            };
        }
        if (f->open_end != 0U) {
            const open_copy last = f->open[f->open_end - 1U];
            if (last.end >= i + SURE) {
                j = next_edge(f, last.end - BEFORE_END);
                j = (j < last.end) ? j : last.end;
                pass(f, i + 1U, j, false);
                f->open[0] = last;
                f->open_first = 0;
                f->open_end = 1;
                f->nodes[n + 1U].cost = UINT32_MAX;
            }
            arrive(f, j, &f->nodes[n + 1U]);
        }
        n += 1U;
        i = j;
        if ((n >= ENOUGH_NODES && f->open_end == 0U) || n + 1U == NODES) {
            written += write_way(f, n, out + written);
            f->open_first = 0;
            f->open_end = 0;
            n = 0;
        }
    }
    return written + write_way(f, n, out + written);
}

#if TAB_X86
static TAB_AVX2 uint32_t find_quickly(finder *f, tab_token *out) {
    return find(f, out, true);
}
#endif

uint32_t tab_slot_bits(uint32_t size) {
    uint32_t bits = MOST_SLOT_BITS;
    while (bits > LEAST_SLOT_BITS && size >> (bits + 1U) == 0U) {
        bits -= 1U;
    }
    return bits;
}

bool tab_memory_open(tab_memory *m, uint32_t size) {
    *m = (tab_memory){.slot_bits = tab_slot_bits(size)};
    m->recent = calloc((size_t)2 << m->slot_bits, sizeof *m->recent);
    m->nodes = malloc(NODES * sizeof *m->nodes);
    return m->recent != NULL && m->nodes != NULL;
}

void tab_memory_close(tab_memory *m) {
    free(m->recent);
    free(m->nodes);
}

static finder finder_for(const tab_search *s, uint32_t (*recent)[WAYS], uint32_t *cache) {
    return (finder){
        .s = s,
        .p = s->pixels,
        .left = s->marks.left,
        .above = s->marks.above,
        .recent = recent,
        .slot_shift = 32U - tab_slot_bits(s->size),
        .cache = cache,
        .keyed = (s->size > KEYED) ? s->size - KEYED : 0U,
        .rows = 1.0F / (float)s->width,
    };
}

void tab_trace_pixels(const tab_search *s, tab_trace t, uint32_t from, uint32_t to) {
    finder f = finder_for(s, t.recent, t.last);
    pass(&f, from, to, true);
}

void tab_memory_join(const tab_search *s, tab_memory *m, const tab_trace *traces, uint32_t count, uint32_t end) {
    memset(m->cache, 0, sizeof m->cache);
    m->end = end;
    memset(m->recent, 0, sizeof *m->recent << (m->slot_bits + 1U));
    for (uint32_t slot = 0; slot < 2U << m->slot_bits; ++slot) {
        uint32_t ways = 0;
        for (uint32_t t = count; t-- > 0U && ways < WAYS;) {
            const uint32_t *from = traces[t].recent[slot];
            for (uint32_t k = 0; k < WAYS && ways < WAYS && from[k] != 0U; ++k) {
                m->recent[slot][ways++] = from[k];
            }
        }
    }
    for (uint32_t place = 0; s->cache_bits != 0U && place < 1U << s->cache_bits; ++place) {
        for (uint32_t t = count; t-- > 0U;) {
            if (traces[t].last[place] != 0U) {
                m->cache[place] = s->pixels[traces[t].last[place] - 1U];
                break;
            }
        }
    }
}

uint32_t tab_find(const tab_search *s, tab_memory *m, uint32_t from, uint32_t to, tab_token *out) {
    finder f = finder_for(s, m->recent, m->cache);
    f.nodes = m->nodes;
    f.from = from;
    f.to = to;
    f.oldest = (from > MOST_DISTANCE) ? from - MOST_DISTANCE : 1U;
    for (uint32_t l = 1; l <= MOST_LENGTH && l <= to - from; ++l) {
        f.length_price[l] = s->prices->length[tab_prefix_of(l).symbol];
    }
    uint32_t code;
    f.left_price = distance_price(&f, 1, &code);
    f.above_price = distance_price(&f, s->width, &code);
    m->end = to;
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return find_quickly(&f, out);
    }
#endif
    return find(&f, out, false);
}
