#include "groups.h"

#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "log2.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    ROUNDS = 4,
    SAMPLED = 2, /* one tile of so many counts in all rounds but the last */
    CHUNK = 512, /* tiles that a thread takes at a time */
    LOGS = 256,
};

bool tab_traits_are_empty(const tab_traits *t) {
    uint32_t total = 0;
    for (uint32_t k = 0; k < TAB_TRAITS; ++k) {
        total |= t->of[k];
    }
    return total == 0U;
}

/* What each trait costs in a group, in 1/64 of a bit. */
static void price(const uint32_t *sums, int16_t *cost) {
    static const uint8_t bounds[] = {0, 16, 32, 48, 57, 64};
    float totals[5] = {0};
    for (int part = 0; part < 5; ++part) {
        for (uint32_t k = bounds[part]; k < bounds[part + 1]; ++k) {
            totals[part] += (float)sums[k] + 0.3F;
        }
    }
    totals[0] += totals[3]; /* greens, lengths and the cache share a code */
    totals[3] = totals[0];
    for (int part = 0; part < 5; ++part) {
        for (uint32_t k = bounds[part]; k < bounds[part + 1]; ++k) {
            cost[k] = (int16_t)(64.0F * tab_log2(totals[part] / ((float)sums[k] + 0.3F)));
        }
    }
}

#if TAB_X86
static TAB_AVX2 uint32_t cheapest_quickly(const tab_traits *t, const int16_t (*cost)[TAB_TRAITS], uint32_t groups) {
    int32_t least = INT32_MAX;
    uint32_t best = 0;
    for (uint32_t g = 0; g < groups; ++g) {
        __m256i sum = _mm256_setzero_si256();
        for (uint32_t k = 0; k < TAB_TRAITS; k += 16U) {
            const __m256i n = _mm256_loadu_si256((const __m256i *)(const void *)(t->of + k));
            const __m256i c = _mm256_loadu_si256((const __m256i *)(const void *)(cost[g] + k));
            sum = _mm256_add_epi32(sum, _mm256_madd_epi16(n, c));
        }
        __m128i two = _mm_add_epi32(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
        two = _mm_add_epi32(two, _mm_shuffle_epi32(two, 0x4E));
        const int32_t total = _mm_cvtsi128_si32(_mm_add_epi32(two, _mm_shuffle_epi32(two, 0xB1)));
        best = (total < least) ? g : best;
        least = (total < least) ? total : least;
    }
    return best;
}
#endif

static uint32_t cheapest(const tab_traits *t, const int16_t (*cost)[TAB_TRAITS], uint32_t groups) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return cheapest_quickly(t, cost, groups);
    }
#endif
    int32_t least = INT32_MAX;
    uint32_t best = 0;
    for (uint32_t g = 0; g < groups; ++g) {
        int32_t total = 0;
        for (uint32_t k = 0; k < TAB_TRAITS; ++k) {
            total += (int32_t)t->of[k] * cost[g][k];
        }
        best = (total < least) ? g : best;
        least = (total < least) ? total : least;
    }
    return best;
}

typedef struct sorting {
    const tab_traits *traits;
    const uint32_t *filled; /* the tiles that have traits */
    uint32_t count, groups;
    int16_t cost[TAB_MOST_GROUPS][TAB_TRAITS];
    uint8_t *group;
} sorting;

static void sort_task(void *context, uint32_t worker, uint32_t index) {
    sorting *s = context;
    (void)worker;
    const uint32_t from = index * CHUNK;
    const uint32_t to = (s->count - from < CHUNK) ? s->count : from + CHUNK;
    for (uint32_t f = from; f < to; ++f) {
        s->group[s->filled[f]] =
            (uint8_t)cheapest(&s->traits[s->filled[f]], (const int16_t (*)[TAB_TRAITS])s->cost, s->groups);
    }
}

uint32_t tab_groups_sort(tab_pool *pool, const tab_traits *traits, uint32_t tiles, uint8_t *group) {
    uint32_t *filled = malloc(tiles * sizeof *filled);
    if (filled == NULL) {
        return 0;
    }
    sorting s = {.traits = traits, .filled = filled, .group = group};
    for (uint32_t t = 0; t < tiles; ++t) {
        if (!tab_traits_are_empty(&traits[t])) {
            filled[s.count++] = t;
        }
    }
    s.groups = (s.count < TAB_MOST_GROUPS) ? s.count : TAB_MOST_GROUPS;
    uint32_t sums[TAB_MOST_GROUPS][TAB_TRAITS] = {{0}};
    for (uint32_t g = 0; g < s.groups; ++g) { /* begin with tiles from all over the picture */
        const tab_traits *t = &traits[filled[(uint64_t)g * s.count / s.groups]];
        for (uint32_t k = 0; k < TAB_TRAITS; ++k) {
            sums[g][k] = t->of[k];
        }
    }
    const uint32_t sampled = (s.count > SAMPLED * 256U) ? SAMPLED : 1U;
    for (int round = 1; round < ROUNDS && s.groups > 1U; ++round) {
        for (uint32_t g = 0; g < s.groups; ++g) {
            price(sums[g], s.cost[g]);
        }
        memset(sums, 0, sizeof sums);
        for (uint32_t f = 0; f < s.count; f += sampled) {
            const tab_traits *t = &traits[filled[f]];
            uint32_t *sum = sums[cheapest(t, (const int16_t (*)[TAB_TRAITS])s.cost, s.groups)];
            for (uint32_t k = 0; k < TAB_TRAITS; ++k) {
                sum[k] += t->of[k];
            }
        }
    }
    if (s.groups > 1U) {
        for (uint32_t g = 0; g < s.groups; ++g) {
            price(sums[g], s.cost[g]);
        }
        tab_pool_run(pool, (s.count + CHUNK - 1U) / CHUNK, sort_task, &s);
    }
    free(filled);
    return (s.groups > 0U) ? s.groups : 1U;
}

/* Logarithms of numbers from 1 to 2, by 1/256. */
typedef struct logs {
    float of[LOGS];
} logs;

/* n * log2(n), nearly */
static inline float weigh(const logs *l, uint32_t n) {
    const uint32_t top = 31U - (uint32_t)__builtin_clz(n);
    const uint32_t mantissa = (top > 8U) ? n >> (top - 8U) : n << (8U - top);
    return (float)n * ((float)top + l->of[mantissa - LOGS]);
}

/* Bits for the symbols of one or two counts together, and roughly for the code itself. */
static float bits_of(const logs *l, const uint32_t *a, const uint32_t *b, uint32_t symbols) {
    uint32_t total = 0;
    uint32_t used = 0;
    float sum = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        const uint32_t n = a[s] + ((b != NULL) ? b[s] : 0U);
        if (n != 0U) {
            total += n;
            used += 1U;
            sum += weigh(l, n);
        }
    }
    return (used < 2U) ? 12.0F : weigh(l, total) - sum + 30.0F + 3.5F * (float)used;
}

static float bits_of_counts(const logs *l, const tab_counts *a, const tab_counts *b, uint32_t greens) {
    const bool both = b != NULL;
    return bits_of(l, a->green, both ? b->green : NULL, greens) + bits_of(l, a->red, both ? b->red : NULL, 256) +
           bits_of(l, a->blue, both ? b->blue : NULL, 256) + bits_of(l, a->alpha, both ? b->alpha : NULL, 256) +
           bits_of(l, a->distance, both ? b->distance : NULL, TAB_DISTANCE_SYMBOLS);
}

typedef struct joining {
    const tab_counts *c;
    uint32_t groups, greens;
    logs logs;
    float own[TAB_MOST_GROUPS];
    float saved[TAB_MOST_GROUPS][TAB_MOST_GROUPS]; /* by joining the first, which is less, and the second */
    bool gone[TAB_MOST_GROUPS];
    uint32_t joined; /* the group whose savings have changed */
} joining;

static void save(joining *j, uint32_t a, uint32_t b) {
    j->saved[a][b] = j->own[a] + j->own[b] - bits_of_counts(&j->logs, &j->c[a], &j->c[b], j->greens);
}

static void own_task(void *context, uint32_t worker, uint32_t index) {
    joining *j = context;
    (void)worker;
    j->own[index] = bits_of_counts(&j->logs, &j->c[index], NULL, j->greens);
}

static void pairs_task(void *context, uint32_t worker, uint32_t index) {
    joining *j = context;
    (void)worker;
    for (uint32_t b = index + 1U; b < j->groups; ++b) {
        save(j, index, b);
    }
}

static void renew_task(void *context, uint32_t worker, uint32_t index) {
    joining *j = context;
    (void)worker;
    if (index != j->joined && !j->gone[index]) {
        save(j, (index < j->joined) ? index : j->joined, (index < j->joined) ? j->joined : index);
    }
}

void tab_counts_add(tab_counts *to, const tab_counts *from, uint32_t greens) {
    for (uint32_t s = 0; s < greens; ++s) {
        to->green[s] += from->green[s];
    }
    for (uint32_t s = 0; s < 256U; ++s) {
        to->red[s] += from->red[s];
        to->blue[s] += from->blue[s];
        to->alpha[s] += from->alpha[s];
    }
    for (uint32_t s = 0; s < TAB_DISTANCE_SYMBOLS; ++s) {
        to->distance[s] += from->distance[s];
    }
}

uint32_t tab_groups_join(tab_pool *pool, tab_counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed) {
    joining j = {.c = c, .groups = groups, .greens = greens};
    uint32_t into[TAB_MOST_GROUPS];
    for (uint32_t i = 0; i < LOGS; ++i) {
        j.logs.of[i] = tab_log2(1.0F + (float)i / (float)LOGS);
    }
    for (uint32_t g = 0; g < groups; ++g) {
        into[g] = g;
    }
    tab_pool_run(pool, groups, own_task, &j);
    tab_pool_run(pool, groups, pairs_task, &j);
    for (;;) {
        float most = 0;
        uint32_t first = 0;
        uint32_t second = 0;
        for (uint32_t a = 0; a < groups; ++a) {
            for (uint32_t b = a + 1U; b < groups; ++b) {
                if (!j.gone[a] && !j.gone[b] && j.saved[a][b] > most) {
                    most = j.saved[a][b];
                    first = a;
                    second = b;
                }
            }
        }
        if (most <= 0.0F) {
            break;
        }
        tab_counts_add(&c[first], &c[second], greens);
        j.gone[second] = true;
        for (uint32_t g = 0; g < groups; ++g) {
            into[g] = (into[g] == second) ? first : into[g];
        }
        j.joined = first;
        own_task(&j, 0, first);
        tab_pool_run(pool, groups, renew_task, &j);
    }
    uint32_t left = 0;
    uint8_t name[TAB_MOST_GROUPS] = {0};
    for (uint32_t g = 0; g < groups; ++g) {
        if (!j.gone[g]) {
            if (left != g) {
                c[left] = c[g];
            }
            name[g] = (uint8_t)left++;
        }
    }
    for (uint32_t g = 0; g < groups; ++g) {
        renamed[g] = name[into[g]];
    }
    return left;
}
