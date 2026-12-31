#include "find.h"

#include <string.h>

#include "cpu.h"
#include "near.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    WAYS = 4,
    MOST_LENGTH = 4096,
    MOST_DISTANCE = (1 << 20) - TAB_NEAR_CODES,
    KEYED = 4, /* pixels that a key may look at */
    LAZY = 64, /* a shorter copy has to be better than the one that begins a pixel later */
    DENSE = 48, /* edges in a word of marks, from which on only some are remembered in a noisy picture */
    /* Misses in a row, as a power of two, that make each step longer by a pixel, and the most that it is longer. */
    PATIENCE = 5,
    STRIDE = 8,
    NOISY_PATIENCE = 3,
    NOISY_STRIDE = 30,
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

uint32_t tab_distance_code(uint32_t distance, uint32_t width) {
    return code_in_row(distance, width, (distance + 7U) / width);
}

typedef struct finder {
    const tab_search *s;
    const uint32_t *p;
    const uint64_t *left;
    const uint64_t *above;
    uint32_t from, to;
    uint32_t oldest; /* no copy begins before */
    uint32_t keyed; /* pixels behind have no key */
    float rows; /* 1 / width */
} finder;

typedef struct found {
    int32_t gain; /* bits */
    uint32_t start, length, distance;
} found;

static inline uint32_t slot_of(const uint32_t *p, uint32_t pixels) {
    const uint64_t a = p[0] | (uint64_t)p[1] << 32U;
    const uint64_t b = (pixels == 4U) ? p[2] | (uint64_t)p[3] << 32U : 0U;
    uint64_t h = (a * UINT64_C(0x9E3779B97F4A7C15)) ^ ((b + 0x7F4A7C15U) * UINT64_C(0xC2B2AE3D27D4EB4F));
    h ^= h >> 29U;
    return (uint32_t)((h * UINT64_C(0x9E3779B97F4A7C15)) >> 50U);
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

/* Remembers the edges up to end. Which ones only depends on the pixels, so that any thread can do it. */
static inline void remember(const finder *f, tab_memory *m, uint32_t end) {
    end = (end < f->keyed) ? end : f->keyed;
    uint32_t i = m->end;
    while (i < end) {
        const uint32_t base = i & ~63U;
        uint64_t edges = ~f->left[i / 64U];
        if (f->s->is_noisy && __builtin_popcountll(edges) >= DENSE) {
            edges &= UINT64_C(0x0101010101010101);
        }
        edges &= UINT64_MAX << (i & 63U);
        if (end - base < 64U) {
            edges &= (UINT64_C(1) << (end & 63U)) - 1U;
        }
        for (; edges != 0U; edges &= edges - 1U) {
            const uint32_t n = base + (uint32_t)__builtin_ctzll(edges);
            put(m->recent[slot_of(f->p + n, f->s->key_pixels)], n);
        }
        i = base + 64U;
    }
    m->end = (end > m->end) ? end : m->end;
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

static inline int32_t bits_below(uint32_t value) {
    return (value > 4U) ? 30 - __builtin_clz(value - 1U) : 0;
}

static inline int32_t copy_cost(uint32_t length, uint32_t code) {
    return 4 + bits_below(length) + ((code <= 2U) ? 2 : 5 + bits_below(code));
}

static inline void consider(const finder *f, found *best, uint32_t start, uint32_t length, uint32_t distance) {
    length = (length > f->to - start) ? f->to - start : length;
    length = (length > MOST_LENGTH) ? MOST_LENGTH : length;
    const uint32_t row = (distance < 8U * f->s->width) ? (uint32_t)((float)(distance + 7U) * f->rows) : 8U;
    const int32_t gain =
        (int32_t)length * f->s->literal_bits - copy_cost(length, code_in_row(distance, f->s->width, row));
    if (gain > best->gain) {
        *best = (found){gain, start, length, distance};
    }
}

static inline bool is_edge(const finder *f, uint32_t i) {
    return (f->left[i / 64U] >> (i & 63U) & 1U) == 0U;
}

/* The best copy that has i in it. It may start before, but not before done. */
static inline __attribute__((always_inline)) found best_at(const finder *f, tab_memory *m, uint32_t i, uint32_t done,
                                                           bool is_quick) {
    found best = {0};
    uint32_t run = tab_run_from(f->left, i);
    if (run != 0U) {
        consider(f, &best, i, run, 1);
    }
    run = tab_run_from(f->above, i);
    if (run != 0U) {
        consider(f, &best, i, run, f->s->width);
    }
    if (!is_edge(f, i) || i >= f->keyed) {
        return best;
    }
    remember(f, m, i);
    const uint32_t *p = f->p;
    const uint32_t *r = m->recent[slot_of(p + i, f->s->key_pixels)];
    for (uint32_t k = 0; k < WAYS; ++k) {
        const uint32_t c = r[k];
        if (c < f->oldest || i - c > MOST_DISTANCE) {
            break;
        }
        if (p[c] != p[i] || p[c + 1U] != p[i + 1U]) {
            continue;
        }
        uint32_t length;
#if TAB_X86
        length = is_quick ? same_quickly(p + c, p + i, f->to - i) : same_plainly(p + c, p + i, f->to - i);
#else
        (void)is_quick;
        length = same_plainly(p + c, p + i, f->to - i);
#endif
        uint32_t back = 0;
        while (i - back > done && c > back + 1U && p[c - back - 1U] == p[i - back - 1U]) {
            back += 1U;
        }
        consider(f, &best, i - back, length + back, i - c);
    }
    return best;
}

/* Lets a copy take the place of whole ones before it that it could have made as well. */
static void swallow(const finder *f, tab_steps *steps, uint32_t *done, found *best) {
    while (steps->count != 0U && best->start == *done) {
        const tab_step last = steps->at[steps->count - 1U];
        const uint32_t begin = *done - last.length;
        uint32_t start = best->start;
        while (start > begin && start > best->distance && f->p[start - 1U] == f->p[start - 1U - best->distance]) {
            start -= 1U;
        }
        if (start > begin || best->length + (best->start - start) > MOST_LENGTH) {
            return;
        }
        best->length += best->start - start;
        best->start = start;
        *done = begin - last.literals;
        steps->count -= 1U;
        if (last.literals != 0U) {
            return;
        }
    }
}

static inline __attribute__((always_inline)) void find(const finder *f, tab_memory *m, tab_steps *steps,
                                                       bool is_quick) {
    const uint32_t patience = f->s->is_noisy ? NOISY_PATIENCE : PATIENCE;
    const uint32_t most_stride = f->s->is_noisy ? NOISY_STRIDE : STRIDE;
    uint32_t missed = 0;
    uint32_t done = f->from; /* all before is in the steps */
    uint32_t i = (f->from != 0U) ? f->from : 1U;
    while (i < f->to) {
        found best = best_at(f, m, i, done, is_quick);
        if (best.gain <= 0) {
            missed += 1U;
            const uint32_t stride = missed >> patience;
            i += 1U + ((stride < most_stride) ? stride : most_stride);
            continue;
        }
        missed = 0;
        while (best.length < LAZY && i + 1U < f->to) {
            const found next = best_at(f, m, i + 1U, done, is_quick);
            const int32_t skipped =
                (next.start > best.start) ? (int32_t)(next.start - best.start) * f->s->literal_bits : 0;
            if (next.gain - skipped / 2 <= best.gain) {
                break;
            }
            best = next;
            i += 1U;
        }
        swallow(f, steps, &done, &best);
        steps->at[steps->count++] = (tab_step){best.start - done, best.length, best.distance};
        done = best.start + best.length;
        i = done;
    }
    if (done < f->to) {
        steps->at[steps->count++] = (tab_step){.literals = f->to - done};
    }
}

#if TAB_X86
static TAB_AVX2 void find_quickly(const finder *f, tab_memory *m, tab_steps *steps) {
    find(f, m, steps, true);
}
#endif

void tab_find(const tab_search *s, tab_memory *m, uint32_t from, uint32_t to, tab_steps *out) {
    const uint32_t oldest = (from > MOST_DISTANCE) ? from - MOST_DISTANCE : 1U;
    const finder f = {
        .s = s,
        .p = s->pixels,
        .left = s->marks.left,
        .above = s->marks.above,
        .from = from,
        .to = to,
        .oldest = oldest,
        .keyed = (s->size > KEYED) ? s->size - KEYED : 0U,
        .rows = 1.0F / (float)s->width,
    };
    if (m->end < oldest || m->end > from) {
        memset(m->recent, 0, sizeof *m->recent * TAB_RECENT);
        m->end = oldest;
    }
    remember(&f, m, from);
    out->count = 0;
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        find_quickly(&f, m, out);
        return;
    }
#endif
    find(&f, m, out, false);
}
