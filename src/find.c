#include "image.h"

#include <immintrin.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum {
    HASH_BITS = 14,
    WAYS = 4,
    MOST_LENGTH = 4096,
    MOST_DISTANCE = (1 << 20) - 120,
};

static const int8_t near[120][2] = {
    {0, 1},  {1, 0},  {1, 1},  {-1, 1}, {0, 2},  {2, 0},  {1, 2},  {-1, 2}, {2, 1},  {-2, 1}, {2, 2}, {-2, 2},
    {0, 3},  {3, 0},  {1, 3},  {-1, 3}, {3, 1},  {-3, 1}, {2, 3},  {-2, 3}, {3, 2},  {-3, 2}, {0, 4}, {4, 0},
    {1, 4},  {-1, 4}, {4, 1},  {-4, 1}, {3, 3},  {-3, 3}, {2, 4},  {-2, 4}, {4, 2},  {-4, 2}, {0, 5}, {3, 4},
    {-3, 4}, {4, 3},  {-4, 3}, {5, 0},  {1, 5},  {-1, 5}, {5, 1},  {-5, 1}, {2, 5},  {-2, 5}, {5, 2}, {-5, 2},
    {4, 4},  {-4, 4}, {3, 5},  {-3, 5}, {5, 3},  {-5, 3}, {0, 6},  {6, 0},  {1, 6},  {-1, 6}, {6, 1}, {-6, 1},
    {2, 6},  {-2, 6}, {6, 2},  {-6, 2}, {4, 5},  {-4, 5}, {5, 4},  {-5, 4}, {3, 6},  {-3, 6}, {6, 3}, {-6, 3},
    {0, 7},  {7, 0},  {1, 7},  {-1, 7}, {5, 5},  {-5, 5}, {7, 1},  {-7, 1}, {4, 6},  {-4, 6}, {6, 4}, {-6, 4},
    {2, 7},  {-2, 7}, {7, 2},  {-7, 2}, {3, 7},  {-3, 7}, {7, 3},  {-7, 3}, {5, 6},  {-5, 6}, {6, 5}, {-6, 5},
    {8, 0},  {4, 7},  {-4, 7}, {7, 4},  {-7, 4}, {8, 1},  {8, 2},  {6, 6},  {-6, 6}, {8, 3},  {5, 7}, {-5, 7},
    {7, 5},  {-7, 5}, {8, 4},  {6, 7},  {-6, 7}, {7, 6},  {-7, 6}, {8, 5},  {7, 7},  {-7, 7}, {8, 6}, {8, 7},
};

static uint8_t near_codes[8][16];

static void fill_near(void) {
    if (near_codes[0][8] == 0U) {
        for (uint32_t c = 0; c < 120U; ++c) {
            near_codes[near[c][1]][near[c][0] + 7] = (uint8_t)(c + 1U);
        }
    }
}

/* y is the row above that is nearest to the distance, with up to 7 pixels to the right. */
static inline uint32_t code_in_row(uint32_t distance, uint32_t width, uint32_t y) {
    int32_t x = (int32_t)distance - (int32_t)(y * width);
    if (y < 8U && x >= -7 && x <= 8 && width > 16U && near_codes[y][x + 7] != 0U) {
        return near_codes[y][x + 7];
    }
    return distance + 120U;
}

uint32_t wt_distance_code(uint32_t distance, uint32_t width) {
    if (distance >= 8U * width) {
        return distance + 120U;
    }
    fill_near();
    return code_in_row(distance, width, (distance + 7U) / width);
}

typedef struct finder {
    const uint32_t *p;
    uint32_t size, width;
    float rows; /* 1 / width */
    const uint64_t *left;
    const uint64_t *above;
    uint32_t (*recent)[WAYS];
    wt_tuning tuning;
} finder;

static void mark(uint64_t *bits, const uint32_t *p, uint32_t size, uint32_t distance) {
    uint32_t i = distance;
    for (; i < size && (i & 63U) != 0U; ++i) {
        bits[i / 64U] |= (uint64_t)(p[i] == p[i - distance]) << (i & 63U);
    }
    for (; i + 64U <= size; i += 64U) {
        uint64_t word = 0;
        for (uint32_t k = 0; k < 64U; k += 8U) {
            __m256i a = _mm256_loadu_si256((const __m256i *)(const void *)(p + i + k));
            __m256i c = _mm256_loadu_si256((const __m256i *)(const void *)(p + i + k - distance));
            word |= (uint64_t)(uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(a, c))) << k;
        }
        bits[i / 64U] = word;
    }
    for (; i < size; ++i) {
        bits[i / 64U] |= (uint64_t)(p[i] == p[i - distance]) << (i & 63U);
    }
}

wt_marks wt_mark(const uint32_t *pixels, uint32_t width, uint32_t height) {
    uint32_t size = width * height;
    wt_marks m = {
        .left = calloc((size_t)size / 64U + 2U, 8),
        .above = calloc((size_t)size / 64U + 2U, 8),
    };
    mark(m.left, pixels, size, 1);
    mark(m.above, pixels, size, width);
    return m;
}

void wt_marks_free(wt_marks marks) {
    free(marks.left);
    free(marks.above);
}

/* How many bits from i on are set. The word behind the last is 0. */
static inline uint32_t run_from(const uint64_t *bits, uint32_t i) {
    uint32_t w = i / 64U;
    uint64_t word = ~bits[w] >> (i & 63U);
    if (word != 0U) {
        return (uint32_t)__builtin_ctzll(word);
    }
    uint32_t run = 64U - (i & 63U);
    while (bits[++w] == ~UINT64_C(0)) {
        run += 64U;
    }
    return run + (uint32_t)__builtin_ctzll(~bits[w]);
}

static inline uint32_t same_from(const uint32_t *a, const uint32_t *b, uint32_t most) {
    uint32_t n = 0;
    for (; n + 8U <= most; n += 8U) {
        __m256i equal = _mm256_cmpeq_epi32(_mm256_loadu_si256((const __m256i *)(const void *)(a + n)),
                                           _mm256_loadu_si256((const __m256i *)(const void *)(b + n)));
        uint32_t differ = ~(uint32_t)_mm256_movemask_epi8(equal);
        if (differ != 0U) {
            return n + (uint32_t)__builtin_ctz(differ) / 4U;
        }
    }
    while (n < most && a[n] == b[n]) {
        n += 1U;
    }
    return n;
}

static inline uint32_t slot_of(const finder *f, uint32_t i) {
    uint64_t a = 0;
    uint64_t c = 0;
    memcpy(&a, f->p + i, 8);
    memcpy(&c, f->p + i + 2U, 8);
    if (f->tuning.key_pixels == 3U) {
        c &= UINT32_MAX;
    } else if (f->tuning.key_pixels == 2U) {
        c = 0;
    }
    uint64_t h = (a * UINT64_C(0x9E3779B97F4A7C15)) ^ ((c + 0x7F4A7C15U) * UINT64_C(0xC2B2AE3D27D4EB4F));
    h ^= h >> 29U;
    return (uint32_t)((h * UINT64_C(0x9E3779B97F4A7C15)) >> (64 - HASH_BITS));
}

static inline void insert(finder *f, uint32_t slot, uint32_t i) {
    __m128i *r = (__m128i *)(void *)f->recent[slot];
    _mm_storeu_si128(r, _mm_insert_epi32(_mm_slli_si128(_mm_loadu_si128(r), 4), (int)i, 0));
}

typedef struct found {
    int32_t gain; /* bits */
    uint32_t start, length, distance;
} found;

static inline int32_t copy_cost(uint32_t length, uint32_t code) {
    int32_t cost = 4 + (length > 4U ? 30 - __builtin_clz(length - 1U) : 0);
    if (code <= 2U) {
        return cost + 2;
    }
    return cost + 5 + (code > 4U ? 30 - __builtin_clz(code - 1U) : 0);
}

static inline void consider(const finder *f, found *best, uint32_t start, uint32_t length, uint32_t distance) {
    if (length > MOST_LENGTH) {
        length = MOST_LENGTH;
    }
    uint32_t code = code_in_row(distance, f->width, (uint32_t)((float)(distance + 7U) * f->rows));
    int32_t gain = (int32_t)(length * f->tuning.literal_bits) - copy_cost(length, code);
    if (gain > best->gain) {
        *best = (found){gain, start, length, distance};
    }
}

/* The best copy that covers i. It may start before it, but not before from. */
static found best_at(const finder *f, uint32_t i, uint32_t from, uint32_t slot) {
    found best = {0};
    uint32_t run = run_from(f->left, i);
    if (run != 0U) {
        consider(f, &best, i, run, 1);
    }
    run = run_from(f->above, i);
    if (run != 0U) {
        consider(f, &best, i, run, f->width);
    }
    if (slot == UINT32_MAX) {
        return best;
    }
    const uint32_t *r = f->recent[slot];
    const uint32_t *p = f->p;
    for (uint32_t k = 0; k < WAYS; ++k) {
        uint32_t c = r[k];
        if (c == 0U || i - c > MOST_DISTANCE) {
            break;
        }
        if (p[c] != p[i] || p[c + 1U] != p[i + 1U]) {
            continue;
        }
        uint32_t length = same_from(p + c, p + i, f->size - i);
        uint32_t back = 0;
        while (i - back > from && c - back > 1U && p[c - back - 1U] == p[i - back - 1U]) {
            back += 1U;
        }
        consider(f, &best, i - back, length + back, i - c);
    }
    return best;
}

wt_steps wt_find(const uint32_t *pixels, wt_marks marks, uint32_t width, uint32_t height, wt_tuning tuning) {
    uint32_t size = width * height;
    finder f = {.p = pixels,
                .size = size,
                .width = width,
                .tuning = tuning,
                .left = marks.left,
                .above = marks.above,
                .rows = 1.0F / (float)width};
    f.recent = calloc((size_t)1 << HASH_BITS, sizeof *f.recent);
    uint32_t missed = 0;
    fill_near();
    wt_steps steps = {.at = malloc(((size_t)size + 2U) * sizeof *steps.at)};
    uint32_t done = 0; /* all before is in steps */
    uint32_t i = 1;
    uint32_t keyed = size > 4U ? size - 4U : 0U;
    while (i < size) {
        bool is_edge = (f.left[i / 64U] >> (i & 63U) & 1U) == 0U;
        uint32_t slot = is_edge && i < keyed ? slot_of(&f, i) : UINT32_MAX;
        found best = best_at(&f, i, done, slot);
        if (slot != UINT32_MAX) {
            insert(&f, slot, i);
        }
        if (best.gain <= 0) {
            missed += 1U;
            uint32_t stride = missed >> tuning.patience;
            i += 1U + (stride < tuning.stride ? stride : tuning.stride);
            continue;
        }
        missed = 0;
        while (tuning.lazy && i + 1U < keyed && best.length < 64U) {
            uint32_t n = i + 1U;
            bool edge = (f.left[n / 64U] >> (n & 63U) & 1U) == 0U;
            uint32_t s = edge ? slot_of(&f, n) : UINT32_MAX;
            found next = best_at(&f, n, done, s);
            int32_t skipped = next.start > best.start ? (int32_t)((next.start - best.start) * tuning.literal_bits) : 0;
            if (next.gain - skipped / 2 <= best.gain) {
                break;
            }
            if (edge) {
                insert(&f, s, n);
            }
            best = next;
            i = n;
        }
        /* A copy that covers whole steps before it takes their place. */
        while (steps.count != 0U && best.start == done && best.distance != 0U) {
            const wt_step *last = &steps.at[steps.count - 1U];
            uint32_t begin = done - last->length;
            uint32_t s = best.start;
            uint32_t limit = last->literals != 0U ? begin : begin;
            while (s > limit && s > best.distance && pixels[s - 1U] == pixels[s - 1U - best.distance]) {
                s -= 1U;
            }
            if (s > begin || best.length + (best.start - s) > MOST_LENGTH || best.start == s) {
                break;
            }
            best.length += best.start - s;
            best.start = s;
            done = begin - last->literals;
            steps.count -= 1U;
            if (last->literals != 0U) {
                break;
            }
        }
        steps.at[steps.count++] = (wt_step){best.start - done, best.length, best.distance};
        uint32_t end = best.start + best.length;
        for (uint32_t n = i + 1U; n < end && n < keyed;) {
            uint64_t edges = ~f.left[n / 64U] >> (n & 63U);
            if (edges == 0U) {
                n = (n | 63U) + 1U;
                continue;
            }
            n += (uint32_t)__builtin_ctzll(edges);
            if (n < end && n < keyed) {
                insert(&f, slot_of(&f, n), n);
            }
            n += 1U;
        }
        done = end;
        i = end;
    }
    steps.at[steps.count++] = (wt_step){size - done, 0, 0};
    free(f.recent);
    return steps;
}
