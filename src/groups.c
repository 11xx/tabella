#include "groups.h"

#include <stdlib.h>
#include <string.h>

#include "vectors.h"
#include "weigh.h"

/* Bits that a code takes itself: with a single kind of symbol, or always, and for each one that occurs. */
#define ONE_KIND 12.0F
#define FOR_CODE 90.0F
#define FOR_SYMBOL 6.0F
#define UNSEEN 6.0F /* more than the least of those that a group has, for one that it has not */

enum {
    ROUNDS = 4,
    PER_GROUP = 512, /* pixels and cached colours that make it worth beginning with one more group */
    SAMPLED = 2, /* one tile of so many counts in all rounds but the last */
    CHUNK = 512, /* tiles that a thread takes at a time */
    TURN = 80, /* what it costs that a tile is in another group than the one before, in 1/8 of a bit */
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

#if TAB_VECTORS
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
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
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

/* With how many groups it is worth beginning. */
static uint32_t most_groups(const sorting *s) {
    uint64_t all = 0;
    for (uint32_t f = 0; f < s->count; ++f) {
        const uint16_t *n = s->traits[s->filled[f]].of;
        for (uint32_t k = 0; k < 16U; ++k) {
            all += n[k]; /* greens */
        }
        all += n[48];
    }
    const uint32_t most = (s->count < TAB_MOST_GROUPS) ? s->count : TAB_MOST_GROUPS;
    const uint64_t worth = 3U + all / PER_GROUP;
    return (worth < most) ? (uint32_t)worth : most;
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
    s.groups = most_groups(&s);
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

/* Bits for the symbols of one or two counts together, and roughly for the code itself. */
static float bits_of(const uint32_t *a, const uint32_t *b, uint32_t symbols) {
    const tab_weights w = tab_weigh(a, b, symbols);
    return (w.used < 2U) ? ONE_KIND : tab_bits_for(w) + FOR_CODE + FOR_SYMBOL * (float)w.used;
}

static float bits_of_counts(const tab_counts *a, const tab_counts *b, uint32_t greens) {
    const bool both = b != NULL;
    return bits_of(a->green, both ? b->green : NULL, (greens + 7U) & ~7U) + bits_of(a->red, both ? b->red : NULL, 256) +
           bits_of(a->blue, both ? b->blue : NULL, 256) + bits_of(a->alpha, both ? b->alpha : NULL, 256) +
           bits_of(a->distance, both ? b->distance : NULL, TAB_DISTANCE_SYMBOLS);
}

typedef struct joining {
    const tab_counts *c;
    uint32_t groups, greens;
    float own[TAB_MOST_GROUPS];
    float saved[TAB_MOST_GROUPS][TAB_MOST_GROUPS]; /* by joining the first, which is less, and the second */
    bool gone[TAB_MOST_GROUPS];
    uint32_t joined; /* the group whose savings have changed */
} joining;

static void save(joining *j, uint32_t a, uint32_t b) {
    j->saved[a][b] = j->own[a] + j->own[b] - bits_of_counts(&j->c[a], &j->c[b], j->greens);
}

static void own_task(void *context, uint32_t worker, uint32_t index) {
    joining *j = context;
    (void)worker;
    j->own[index] = bits_of_counts(&j->c[index], NULL, j->greens);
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

static bool has_tokens(const tab_counts *c, uint32_t greens) {
    for (uint32_t s = 0; s < greens; ++s) {
        if (c->green[s] != 0U) {
            return true;
        }
    }
    return false;
}

/*
 * Joins groups without tokens to the first one with some. Readers take the highest group that a tile names for the last
 * one, so that a group which no tile needs must not be written. Savings do not see to that: where a group has more
 * than 2^30 bits, what an empty one costs is lost in rounding.
 */
static void drop_empty(joining *j, uint32_t *into) {
    uint32_t first = 0;
    while (first + 1U < j->groups && (j->gone[first] || !has_tokens(&j->c[first], j->greens))) {
        first += 1U;
    }
    for (uint32_t g = 0; g < j->groups; ++g) {
        if (!j->gone[g] && g != first && !has_tokens(&j->c[g], j->greens)) {
            j->gone[g] = true;
            for (uint32_t k = 0; k < j->groups; ++k) {
                into[k] = (into[k] == g) ? first : into[k];
            }
        }
    }
}

uint32_t tab_groups_join(tab_pool *pool, tab_counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed) {
    joining j = {.c = c, .groups = groups, .greens = greens};
    uint32_t into[TAB_MOST_GROUPS];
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
    drop_empty(&j, into);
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

static void price_code(const uint32_t *n, uint32_t symbols, uint32_t group, uint8_t (*prices)[TAB_PRICED_GROUPS]) {
    uint32_t total = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        total += n[s];
    }
    const float all = tab_log2((float)total + 1.0F);
    for (uint32_t s = 0; s < symbols; ++s) {
        const float bits = (n[s] != 0U) ? all - tab_log2((float)n[s]) : all + UNSEEN;
        prices[s][group] = (uint8_t)((bits > 31.0F) ? 255.0F : (bits < 0.0F) ? 0.0F : 8.0F * bits + 0.5F);
    }
}

void tab_groups_price(const tab_counts *c, uint32_t groups, uint32_t greens, tab_group_prices *prices) {
    for (uint32_t g = 0; g < groups; ++g) {
        price_code(c[g].green, greens, g, prices->of);
        price_code(c[g].red, 256, g, prices->of + TAB_FIRST_RED);
        price_code(c[g].blue, 256, g, prices->of + TAB_FIRST_BLUE);
        price_code(c[g].alpha, 256, g, prices->of + TAB_FIRST_ALPHA);
        price_code(c[g].distance, TAB_DISTANCE_SYMBOLS, g, prices->of + TAB_FIRST_DISTANCE);
    }
}

void tab_groups_assign(uint32_t (*costs)[TAB_PRICED_GROUPS], uint32_t tiles, uint32_t groups, uint8_t *group) {
    uint32_t (*from)[TAB_PRICED_GROUPS] =
        costs; /* the group of the tile before, in the place of a cost that is known */
    uint32_t sum[TAB_PRICED_GROUPS] = {0};
    for (uint32_t t = 0; t < tiles; ++t) {
        uint32_t best = 0;
        for (uint32_t g = 1; g < groups; ++g) {
            best = (sum[g] < sum[best]) ? g : best;
        }
        const uint32_t least = sum[best];
        for (uint32_t g = 0; g < groups; ++g) {
            const bool turns = sum[g] - least > TURN;
            sum[g] = (turns ? TURN : sum[g] - least) + costs[t][g];
            from[t][g] = turns ? best : g;
        }
    }
    uint32_t g = 0;
    for (uint32_t k = 1; k < groups; ++k) {
        g = (sum[k] < sum[g]) ? k : g;
    }
    for (uint32_t t = tiles; t-- > 0U;) {
        group[t] = (uint8_t)g;
        g = from[t][g];
    }
}
