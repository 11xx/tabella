#include "image.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "prefix_code.h"

enum {
    LENGTHS = 24,
    DISTANCES = 40,
    FIRST_LENGTH = 256,
    FIRST_CACHED = FIRST_LENGTH + LENGTHS,
    MOST_CACHE_BITS = 10,
    GREENS = FIRST_CACHED + (1 << MOST_CACHE_BITS),
    CODELENS = 19,
    TRAITS = 64,
    MOST_GROUPS = 32,
};

typedef struct counts {
    uint32_t green[GREENS];
    uint32_t red[256], blue[256], alpha[256];
    uint32_t distance[DISTANCES];
} counts;

typedef struct codes {
    wt_prefix_code green[GREENS];
    wt_prefix_code red[256], blue[256], alpha[256];
    wt_prefix_code distance[DISTANCES];
} codes;

/* A symbol of the stream: a pixel, a place in the cache or a copy, and where it begins. */
typedef struct token {
    uint32_t value;  /* the pixel, the place, or the code of the distance */
    uint32_t length; /* 0 for a pixel, IN_CACHE, or the length of a copy */
} token;

#define IN_CACHE UINT32_MAX

static float log_table[4096];

static inline float cost_of(uint32_t n) { /* n * log2(n) */
    if (n < 4096U) {
        return log_table[n];
    }
    return (float)n * log2f((float)n);
}

static void fill_logs(void) {
    if (log_table[2] == 0.0F) {
        for (uint32_t n = 2; n < 4096U; ++n) {
            log_table[n] = (float)n * log2f((float)n);
        }
    }
}

/* Bits for the symbols and roughly for the code itself. */
static float bits_of(const uint32_t *n, uint32_t symbols) {
    uint32_t total = 0;
    uint32_t used = 0;
    float sum = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        if (n[s] != 0U) {
            total += n[s];
            used += 1U;
            sum += cost_of(n[s]);
        }
    }
    if (used < 2U) {
        return 12.0F;
    }
    return cost_of(total) - sum + 30.0F + 3.5F * (float)used;
}

static float bits_of_sum(const uint32_t *a, const uint32_t *b, uint32_t symbols) {
    uint32_t total = 0;
    uint32_t used = 0;
    float sum = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        uint32_t n = a[s] + b[s];
        if (n != 0U) {
            total += n;
            used += 1U;
            sum += cost_of(n);
        }
    }
    if (used < 2U) {
        return 12.0F;
    }
    return cost_of(total) - sum + 30.0F + 3.5F * (float)used;
}

static float counts_bits(const counts *c, uint32_t greens) {
    return bits_of(c->green, greens) + bits_of(c->red, 256) + bits_of(c->blue, 256) + bits_of(c->alpha, 256) +
           bits_of(c->distance, DISTANCES);
}

static float counts_bits_sum(const counts *a, const counts *b, uint32_t greens) {
    return bits_of_sum(a->green, b->green, greens) + bits_of_sum(a->red, b->red, 256) +
           bits_of_sum(a->blue, b->blue, 256) + bits_of_sum(a->alpha, b->alpha, 256) +
           bits_of_sum(a->distance, b->distance, DISTANCES);
}

static void counts_add(counts *to, const counts *from) {
    const uint32_t *f = (const uint32_t *)(const void *)from;
    uint32_t *t = (uint32_t *)(void *)to;
    for (size_t i = 0; i < sizeof *to / sizeof *t; ++i) {
        t[i] += f[i];
    }
}

static inline void count_token(counts *c, token t) {
    if (t.length == 0U) {
        c->green[t.value >> 8U & 255U] += 1U;
        c->red[t.value >> 16U & 255U] += 1U;
        c->blue[t.value & 255U] += 1U;
        c->alpha[t.value >> 24U] += 1U;
    } else if (t.length == IN_CACHE) {
        c->green[FIRST_CACHED + t.value] += 1U;
    } else {
        c->green[FIRST_LENGTH + wt_prefix_of(t.length).symbol] += 1U;
        c->distance[wt_prefix_of(t.value).symbol] += 1U;
    }
}

/* Lists the symbols of the stream, with pixels taken from a cache where it has them. */
static uint32_t list_tokens(token *out, const uint32_t *pixels, uint32_t width, wt_steps steps, uint32_t cache_bits) {
    uint32_t cache[1 << MOST_CACHE_BITS] = {0};
    uint32_t shift = 32U - cache_bits;
    uint32_t count = 0;
    uint32_t i = 0;
    for (uint32_t s = 0; s < steps.count; ++s) {
        wt_step step = steps.at[s];
        for (uint32_t end = i + step.literals; i < end; ++i) {
            uint32_t p = pixels[i];
            uint32_t place = cache_bits != 0U ? p * 0x1e35a7bdU >> shift : 0U;
            if (cache_bits != 0U && cache[place] == p) {
                out[count++] = (token){place, IN_CACHE};
            } else {
                out[count++] = (token){p, 0};
                cache[place] = p;
            }
        }
        if (step.length != 0U) {
            out[count++] = (token){wt_distance_code(step.distance, width), step.length};
            if (cache_bits != 0U) {
                uint32_t before = ~pixels[i];
                for (uint32_t end = i + step.length; i < end; ++i) {
                    if (pixels[i] != before) {
                        before = pixels[i];
                        cache[before * 0x1e35a7bdU >> shift] = before;
                    }
                }
            } else {
                i += step.length;
            }
        }
    }
    return count;
}

static const uint8_t codelen_order[CODELENS] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

static wt_prefix_scratch scratch_new(void *memory, uint32_t symbols) {
    uint64_t *wide = memory;
    uint16_t *narrow = (uint16_t *)(void *)(wide + 2U * (size_t)symbols);
    return (wt_prefix_scratch){wide, wide + symbols, narrow, narrow + 2U * (size_t)symbols};
}

/* Builds the code for counted symbols and writes it. The only symbol of a code takes no bits afterwards. */
static void write_code(wt_bits *b, const uint32_t *n, uint32_t symbols, wt_prefix_code *code) {
    static uint64_t memory[(size_t)GREENS * 3U];
    uint32_t used[3] = {0};
    uint32_t kinds = 0;
    for (uint32_t s = 0; s < symbols && kinds < 3U; ++s) {
        if (n[s] != 0U) {
            used[kinds++] = s;
        }
    }
    memset(code, 0, symbols * sizeof *code);
    if (kinds <= 2U && used[0] < 256U && used[1] < 256U) {
        uint32_t count = kinds == 2U ? 2U : 1U;
        uint32_t wide = used[0] > 1U;
        wt_bits_put(b, 1U | (count - 1U) << 1U | wide << 2U, 3);
        wt_bits_put(b, used[0], wide != 0U ? 8 : 1);
        if (count == 2U) {
            wt_bits_put(b, used[1], 8);
            code[used[0]] = (wt_prefix_code){0, 1};
            code[used[1]] = (wt_prefix_code){1, 1};
        }
        return;
    }
    if (kinds == 1U) {
        code[used[0]].len = 1;
    } else {
        wt_prefix_assign_lengths(n, symbols, 15, code, scratch_new(memory, symbols));
        wt_prefix_assign_bits(code, symbols);
    }
    uint32_t last = symbols;
    while (code[last - 1U].len == 0U) {
        last -= 1U;
    }
    typedef struct item {
        uint8_t symbol, extra, extra_bits;
    } item;
    static item items[GREENS];
    uint32_t count = 0;
    uint32_t often[CODELENS] = {0};
    uint32_t before = 8;
    for (uint32_t s = 0; s < last;) {
        uint32_t len = code[s].len;
        uint32_t run = 1;
        while (s + run < last && code[s + run].len == len) {
            run += 1U;
        }
        s += run;
        if (len != 0U && len != before) {
            items[count++] = (item){(uint8_t)len, 0, 0};
            run -= 1U;
            before = len;
        }
        while (run >= 3U) {
            uint32_t most = len != 0U ? 6U : 138U;
            uint32_t part = run < most ? run : most;
            if (len != 0U) {
                items[count++] = (item){16, (uint8_t)(part - 3U), 2};
            } else if (part <= 10U) {
                items[count++] = (item){17, (uint8_t)(part - 3U), 3};
            } else {
                items[count++] = (item){18, (uint8_t)(part - 11U), 7};
            }
            run -= part;
        }
        for (; run > 0U; --run) {
            items[count++] = (item){(uint8_t)len, 0, 0};
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        often[items[i].symbol] += 1U;
    }
    wt_prefix_code small[CODELENS];
    uint64_t small_memory[CODELENS * 3];
    wt_prefix_assign_lengths(often, CODELENS, 7, small, scratch_new(small_memory, CODELENS));
    bool is_single = true;
    for (uint32_t s = 0; s < CODELENS; ++s) {
        is_single = is_single && small[s].len == 0U;
    }
    if (is_single) {
        small[items[0].symbol].len = 1;
    }
    wt_prefix_assign_bits(small, CODELENS);
    uint32_t listed = CODELENS;
    while (listed > 4U && small[codelen_order[listed - 1U]].len == 0U) {
        listed -= 1U;
    }
    wt_bits_put(b, (listed - 4U) << 1U, 5);
    for (uint32_t s = 0; s < listed; ++s) {
        wt_bits_put(b, small[codelen_order[s]].len, 3);
    }
    if (count == symbols || count < 2U) {
        wt_bits_put(b, 0, 1);
        if (count < symbols) { /* the rest is said as zeros, which cannot happen with one item only */
            abort();
        }
    } else {
        uint32_t half = 0;
        while (count - 2U >= 1U << (2U + 2U * half)) {
            half += 1U;
        }
        wt_bits_put(b, 1U | half << 1U | (count - 2U) << 4U, 4U + 2U + 2U * half);
    }
    for (uint32_t i = 0; i < count; ++i) {
        wt_prefix_code c = small[items[i].symbol];
        uint32_t len = is_single ? 0U : c.len;
        wt_bits_put(b, (uint64_t)c.bits | (uint64_t)items[i].extra << len, len + items[i].extra_bits);
    }
    if (kinds == 1U) {
        code[used[0]].len = 0;
    }
}

static void write_codes(wt_bits *b, const counts *c, codes *k, uint32_t greens) {
    write_code(b, c->green, greens, k->green);
    write_code(b, c->red, 256, k->red);
    write_code(b, c->blue, 256, k->blue);
    write_code(b, c->alpha, 256, k->alpha);
    write_code(b, c->distance, DISTANCES, k->distance);
}

static inline void write_token(wt_bits *b, const codes *k, token t) {
    if (t.length == 0U) {
        wt_prefix_code g = k->green[t.value >> 8U & 255U];
        wt_prefix_code r = k->red[t.value >> 16U & 255U];
        wt_prefix_code l = k->blue[t.value & 255U];
        wt_prefix_code a = k->alpha[t.value >> 24U];
        wt_bits_put(b, (uint64_t)g.bits | (uint64_t)r.bits << g.len | (uint64_t)l.bits << (g.len + r.len),
                    (uint32_t)g.len + r.len + l.len);
        wt_bits_put(b, a.bits, a.len);
    } else if (t.length == IN_CACHE) {
        wt_prefix_code g = k->green[FIRST_CACHED + t.value];
        wt_bits_put(b, g.bits, g.len);
    } else {
        wt_prefix l = wt_prefix_of(t.length);
        wt_prefix d = wt_prefix_of(t.value);
        wt_prefix_code g = k->green[FIRST_LENGTH + l.symbol];
        wt_prefix_code c = k->distance[d.symbol];
        wt_bits_put(b, (uint64_t)g.bits | (uint64_t)l.extra << g.len, g.len + l.extra_bits);
        wt_bits_put(b, (uint64_t)c.bits | (uint64_t)d.extra << c.len, c.len + d.extra_bits);
    }
}

static uint32_t trait_of_length(uint32_t symbol) {
    return symbol < 16U ? symbol / 2U : 7U;
}

/* What a token says about its neighbourhood, in a few numbers. */
static void count_traits(uint32_t *n, token t) {
    if (t.length == 0U) {
        n[t.value >> 12U & 15U] += 1U;
        n[16U + (t.value >> 20U & 15U)] += 1U;
        n[32U + (t.value >> 4U & 15U)] += 1U;
    } else if (t.length == IN_CACHE) {
        n[48] += 1U;
    } else {
        n[49U + trait_of_length(wt_prefix_of(t.length).symbol)] += 1U;
        n[57U + wt_prefix_of(t.value).symbol / 6U] += 1U;
    }
}

/* Sorts tiles into groups that share their codes. Returns how many groups there are. */
static uint32_t group_tiles(uint32_t (*traits)[TRAITS], uint32_t tiles, uint32_t most, uint8_t *group) {
    static float cost[MOST_GROUPS][TRAITS];
    uint32_t sums[MOST_GROUPS][TRAITS] = {0};
    uint32_t filled = 0;
    for (uint32_t t = 0; t < tiles; ++t) {
        uint32_t total = 0;
        for (uint32_t k = 0; k < TRAITS; ++k) {
            total += traits[t][k];
        }
        filled += total > 0U;
    }
    if (filled < 2U) {
        return 1;
    }
    /* The first groups are tiles from all over the picture. */
    uint32_t groups = 0;
    uint32_t seen = 0;
    for (uint32_t t = 0; t < tiles && groups < most; ++t) {
        uint32_t total = 0;
        for (uint32_t k = 0; k < TRAITS; ++k) {
            total += traits[t][k];
        }
        if (total == 0U) {
            continue;
        }
        if ((uint64_t)seen * most >= (uint64_t)groups * filled) {
            memcpy(sums[groups++], traits[t], sizeof sums[0]);
        }
        seen += 1U;
    }
    for (int round = 0; round < 4; ++round) {
        for (uint32_t g = 0; g < groups; ++g) {
            static const uint8_t bounds[] = {0, 16, 32, 48, 57, 64};
            for (int part = 0; part < 5; ++part) {
                /* Greens, lengths and the cache share a code. */
                float total = 0;
                for (uint32_t k = bounds[part]; k < bounds[part + 1]; ++k) {
                    total += (float)sums[g][k] + 0.3F;
                }
                if (part == 0 || part == 3) {
                    total = 0;
                    for (uint32_t k = 0; k < 16U; ++k) {
                        total += (float)sums[g][k] + 0.3F;
                    }
                    for (uint32_t k = 48; k < 57U; ++k) {
                        total += (float)sums[g][k] + 0.3F;
                    }
                }
                for (uint32_t k = bounds[part]; k < bounds[part + 1]; ++k) {
                    cost[g][k] = log2f(total / ((float)sums[g][k] + 0.3F));
                }
            }
        }
        memset(sums, 0, sizeof sums);
        for (uint32_t t = 0; t < tiles; ++t) {
            float least = INFINITY;
            for (uint32_t g = 0; g < groups; ++g) {
                float sum = 0;
                for (uint32_t k = 0; k < TRAITS; ++k) {
                    sum += (float)traits[t][k] * cost[g][k];
                }
                if (sum < least) {
                    least = sum;
                    group[t] = (uint8_t)g;
                }
            }
            for (uint32_t k = 0; k < TRAITS; ++k) {
                sums[group[t]][k] += traits[t][k];
            }
        }
    }
    return groups;
}

/* Joins groups as long as that saves bits, and numbers those that stay from 0. */
static uint32_t join_groups(counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed) {
    float own[MOST_GROUPS];
    static float saved[MOST_GROUPS][MOST_GROUPS];
    uint8_t into[MOST_GROUPS];
    bool gone[MOST_GROUPS] = {0};
    for (uint32_t g = 0; g < groups; ++g) {
        own[g] = counts_bits(&c[g], greens);
        into[g] = (uint8_t)g;
    }
    for (uint32_t a = 0; a < groups; ++a) {
        for (uint32_t d = a + 1U; d < groups; ++d) {
            saved[a][d] = own[a] + own[d] - counts_bits_sum(&c[a], &c[d], greens);
        }
    }
    for (;;) {
        float most = 0;
        uint32_t best_a = 0;
        uint32_t best_d = 0;
        for (uint32_t a = 0; a < groups; ++a) {
            for (uint32_t d = a + 1U; d < groups; ++d) {
                if (!gone[a] && !gone[d] && saved[a][d] > most) {
                    most = saved[a][d];
                    best_a = a;
                    best_d = d;
                }
            }
        }
        if (most <= 0.0F) {
            break;
        }
        counts_add(&c[best_a], &c[best_d]);
        own[best_a] = counts_bits(&c[best_a], greens);
        gone[best_d] = true;
        for (uint32_t g = 0; g < groups; ++g) {
            if (into[g] == best_d) {
                into[g] = (uint8_t)best_a;
            }
        }
        for (uint32_t g = 0; g < groups; ++g) {
            if (!gone[g] && g != best_a) {
                uint32_t a = g < best_a ? g : best_a;
                uint32_t d = g < best_a ? best_a : g;
                saved[a][d] = own[a] + own[d] - counts_bits_sum(&c[a], &c[d], greens);
            }
        }
    }
    uint32_t left = 0;
    uint8_t name[MOST_GROUPS] = {0};
    for (uint32_t g = 0; g < groups; ++g) {
        if (!gone[g]) {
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

/* The token's own length in pixels. */
static inline uint32_t token_pixels(token t) {
    return t.length == 0U || t.length == IN_CACHE ? 1U : t.length;
}

static uint32_t choose_cache(token *tokens, const uint32_t *pixels, uint32_t width, wt_steps steps, uint32_t *count) {
    static const uint32_t tries[] = {0, 6, 8, 10};
    uint32_t best = 0;
    float least = INFINITY;
    counts *c = malloc(sizeof *c);
    for (int t = 0; t < 4; ++t) {
        memset(c, 0, sizeof *c);
        *count = list_tokens(tokens, pixels, width, steps, tries[t]);
        for (uint32_t i = 0; i < *count; ++i) {
            count_token(c, tokens[i]);
        }
        float bits = counts_bits(c, GREENS);
        if (bits < least) {
            least = bits;
            best = tries[t];
        }
    }
    free(c);
    *count = list_tokens(tokens, pixels, width, steps, best);
    return best;
}

void wt_write_image(wt_bits *b, const uint32_t *pixels, uint32_t width, uint32_t height, wt_steps steps,
                    wt_coding coding) {
    fill_logs();
    token *tokens = malloc(((size_t)width * height + 1U) * sizeof *tokens);
    uint32_t cache_bits = coding.cache_bits;
    uint32_t count = 0;
    if (cache_bits == 32U) {
        cache_bits = choose_cache(tokens, pixels, width, steps, &count);
    } else {
        count = list_tokens(tokens, pixels, width, steps, cache_bits);
    }
    uint32_t greens = FIRST_CACHED + (cache_bits != 0U ? 1U << cache_bits : 0U);
    if (cache_bits != 0U) {
        wt_bits_put(b, 1U | cache_bits << 1U, 5);
    } else {
        wt_bits_put(b, 0, 1);
    }

    uint32_t tile_bits = 4;
    while (tile_bits < 9U && ((uint64_t)width * height >> (2U * tile_bits)) > 3000U) {
        tile_bits += 1U;
    }
    uint32_t across = (width + (1U << tile_bits) - 1U) >> tile_bits;
    uint32_t down = (height + (1U << tile_bits) - 1U) >> tile_bits;
    uint32_t tiles = coding.most_groups > 1U ? across * down : 1U;
    uint8_t *group = calloc(tiles, 1);
    counts *c = calloc(coding.most_groups, sizeof *c);
    uint32_t groups = 1;
    if (tiles > 1U) {
        uint32_t(*traits)[TRAITS] = calloc(tiles, sizeof *traits);
        uint32_t i = 0;
        for (uint32_t t = 0; t < count; ++t) {
            count_traits(traits[(i / width >> tile_bits) * across + (i % width >> tile_bits)], tokens[t]);
            i += token_pixels(tokens[t]);
        }
        groups = group_tiles(traits, tiles, coding.most_groups, group);
        i = 0;
        for (uint32_t t = 0; t < count; ++t) {
            count_token(&c[group[(i / width >> tile_bits) * across + (i % width >> tile_bits)]], tokens[t]);
            i += token_pixels(tokens[t]);
        }
        uint8_t renamed[MOST_GROUPS];
        groups = join_groups(c, groups, greens, renamed);
        for (uint32_t t = 0; t < tiles; ++t) {
            group[t] = renamed[group[t]];
        }
        /* A tile without tokens takes the group before it, which is cheapest to say. */
        for (uint32_t t = 1; t < tiles; ++t) {
            bool is_empty = true;
            for (uint32_t k = 0; k < TRAITS; ++k) {
                is_empty = is_empty && traits[t][k] == 0U;
            }
            group[t] = is_empty ? group[t - 1U] : group[t];
        }
        free(traits);
    } else {
        for (uint32_t t = 0; t < count; ++t) {
            count_token(&c[0], tokens[t]);
        }
    }

    if (coding.is_main) {
        wt_bits_put(b, groups > 1U, 1);
        if (groups > 1U) {
            uint32_t *map = malloc(((size_t)tiles + 8U) * sizeof *map);
            for (uint32_t t = 0; t < tiles; ++t) {
                map[t] = 0xFF000000U | (uint32_t)group[t] << 8U;
            }
            wt_bits_put(b, tile_bits - 2U, 3);
            wt_steps found = wt_find(map, across, down, (wt_tuning){3, 4, 4, 1});
            wt_write_image(b, map, across, down, found, (wt_coding){0, 1, 0});
            free(found.at);
            free(map);
        }
    }
    codes *k = malloc(groups * sizeof *k);
    for (uint32_t g = 0; g < groups; ++g) {
        write_codes(b, &c[g], &k[g], greens);
    }
    if (groups == 1U) {
        for (uint32_t t = 0; t < count; ++t) {
            write_token(b, &k[0], tokens[t]);
        }
    } else {
        uint32_t i = 0;
        for (uint32_t t = 0; t < count; ++t) {
            write_token(b, &k[group[(i / width >> tile_bits) * across + (i % width >> tile_bits)]], tokens[t]);
            i += token_pixels(tokens[t]);
        }
    }
    free(k);
    free(c);
    free(group);
    free(tokens);
}
