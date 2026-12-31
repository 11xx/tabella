#include "prices.h"

#include <stdlib.h>
#include <string.h>

#include "weigh.h"

enum {
    STEP = 2, /* bits of the place in a cache by which each size that is looked at has more than the one before */
    SIZES = TAB_CACHE_BITS / STEP + 1, /* of the cache, with none */
    COLOURS = 4,
    BLUE = 0,
    GREEN = 1,
    RED = 2,
    ALPHA = 3,
    PARTS = 8, /* that a picture is judged by, at most, as if each had codes of its own */
    PART = 1 << 14, /* pixels that each of them has at least */
    /* What a copy costs more than its symbols do, as pixels get better codes in the groups of a picture than here. */
    FOR_COPY = 3 * TAB_BIT,
    HEADER = 10, /* bits for each symbol that occurs, to say what its code is; several groups may do so */
};

/*
 * What the tokens of a part of a picture would be with a cache of each size. A colour that a cache has is in all larger
 * ones as well, so that a pixel counts only for the smallest one that has it, or for SIZES. Later these are summed up.
 */
typedef struct part {
    uint32_t *cached; /* for each size by the place in the largest one, then by that in this one */
    uint32_t colours[SIZES + 1][COLOURS][256]; /* for each size of blue, green, red and alpha */
    uint32_t length[TAB_LENGTH_SYMBOLS], distance[TAB_DISTANCE_SYMBOLS];
} part;

typedef struct lesson {
    uint32_t sizes;
    uint32_t most_bits; /* of the largest cache */
    uint32_t *cache; /* for each size */
    uint32_t count, pixels; /* of the parts, and in each of them but the last */
    part parts[];
} lesson;

static uint32_t *cache_of(const lesson *l, uint32_t size) {
    return l->cache + ((size_t)size << l->most_bits);
}

static uint32_t *cached_of(const lesson *l, const part *p, uint32_t size) {
    return p->cached + ((size_t)size << l->most_bits);
}

static uint32_t extra_bits(uint32_t symbol) {
    return (symbol < 4U) ? 0U : (symbol - 2U) / 2U;
}

void tab_prices_guess(tab_prices *p, uint32_t pixel, uint32_t cached, uint32_t length, uint32_t distance) {
    for (uint32_t s = 0; s < TAB_GREENS; ++s) {
        p->green[s] = (uint16_t)((s < TAB_FIRST_CACHED) ? pixel * TAB_BIT : cached * TAB_BIT);
    }
    memset(p->red, 0, sizeof p->red);
    memset(p->blue, 0, sizeof p->blue);
    memset(p->alpha, 0, sizeof p->alpha);
    for (uint32_t s = 0; s < TAB_LENGTH_SYMBOLS; ++s) {
        p->length[s] = (uint16_t)((length + extra_bits(s)) * TAB_BIT);
    }
    for (uint32_t s = 0; s < TAB_DISTANCE_SYMBOLS; ++s) {
        p->distance[s] = (uint16_t)((((s < 2U) ? distance / 2U : distance) + extra_bits(s)) * TAB_BIT);
    }
}

/* Puts a pixel into all caches and returns the size of the smallest one that had it, or SIZES. */
static inline uint32_t put_pixel(lesson *l, uint32_t pixel) {
    const uint32_t hash = pixel * 0x1e35a7bdU;
    uint32_t size = l->sizes - 1U;
    while (size > 0U && cache_of(l, size)[hash >> (32U - STEP * size)] == pixel) {
        size -= 1U;
    }
    const uint32_t had = (size + 1U < l->sizes) ? size + 1U : SIZES;
    for (; size > 0U; --size) {
        cache_of(l, size)[hash >> (32U - STEP * size)] = pixel;
    }
    return had;
}

static void see_pixel(lesson *l, part *p, uint32_t pixel) {
    const uint32_t had = put_pixel(l, pixel);
    for (uint32_t c = 0; c < COLOURS; ++c) {
        p->colours[had][c][pixel >> (8U * c) & 255U] += 1U;
    }
    if (had < l->sizes) {
        cached_of(l, p, had)[tab_place_of(pixel, l->most_bits)] += 1U;
    }
}

static void add_counts(uint32_t *to, const uint32_t *from, uint32_t symbols) {
    for (uint32_t s = 0; s < symbols; ++s) {
        to[s] += from[s];
    }
}

/* Makes the counts of each size complete. */
static void sum_up(const lesson *l, part *p) {
    /* Pixels that a cache does not have are those that a larger one has first. */
    for (uint32_t k = SIZES; k-- > 0U;) {
        for (uint32_t c = 0; c < COLOURS; ++c) {
            add_counts(p->colours[k][c], p->colours[k + 1U][c], 256);
        }
    }
    for (uint32_t k = 2; k < l->sizes; ++k) {
        add_counts(cached_of(l, p, k), cached_of(l, p, k - 1U), 1U << l->most_bits);
    }
    for (uint32_t k = 1; k + 1U < l->sizes; ++k) {
        const uint32_t each = 1U << (l->most_bits - STEP * k);
        uint32_t *cached = cached_of(l, p, k);
        for (uint32_t place = 0; place < 1U << (STEP * k); ++place) {
            uint32_t sum = 0;
            for (uint32_t c = 0; c < each; ++c) {
                sum += cached[place * each + c];
            }
            cached[place] = sum;
        }
    }
}

static uint32_t replaced(const tab_look *look, uint32_t pixel) {
    return (look->replace != NULL) ? look->replace(look->context, pixel) : pixel;
}

static void pass_pixels(lesson *l, const tab_look *look, const uint32_t *pixels, tab_marks marks, uint32_t i,
                        uint32_t end) {
    while (i < end && l->sizes > 1U) {
        (void)put_pixel(l, replaced(look, pixels[i]));
        i += 1U;
        i += (i < end) ? tab_run_from(marks.left, i) : 0U;
    }
}

static void see_tokens(lesson *l, const tab_look *look, const uint32_t *pixels, tab_marks marks,
                       const tab_token *tokens, uint32_t count) {
    uint32_t i = 0;
    part *p = l->parts;
    for (uint32_t t = 0; t < count; ++t) {
        const tab_token token = tokens[t];
        while (i >= (uint32_t)(p - l->parts + 1) * l->pixels && p < l->parts + l->count - 1) {
            p += 1;
        }
        const uint32_t next = i + tab_pixels_of(token);
        if (token.length == 0U || token.length == TAB_IN_CACHE) {
            see_pixel(l, p, replaced(look, pixels[i]));
        } else {
            p->length[tab_prefix_of(token.length).symbol] += 1U;
            p->distance[tab_prefix_of(token.value).symbol] += 1U;
            pass_pixels(l, look, pixels, marks, i, next);
        }
        i = next;
    }
}

/* Bits that all symbols of a code take together, and roughly those that say what the code is. */
static double cost_of(const uint32_t *n, uint32_t symbols, double header) {
    const tab_weights w = tab_weigh(n, NULL, (symbols + 7U) & ~7U);
    return (double)tab_bits_for(w) + w.used * header;
}

/* All that share the code of green. */
static void join_greens(const lesson *l, const part *p, uint32_t size, uint32_t *all) {
    memset(all, 0, TAB_GREENS * sizeof *all);
    memcpy(all, p->colours[size + 1U][GREEN], 256 * sizeof *all);
    memcpy(all + TAB_FIRST_LENGTH, p->length, sizeof p->length);
    if (size != 0U) {
        memcpy(all + TAB_FIRST_CACHED, cached_of(l, p, size), sizeof(uint32_t) << (STEP * size));
    }
}

/* What a part costs with a size of the cache, but for the bits that follow symbols. */
static double cost_of_part(const lesson *l, const part *p, uint32_t size, double header) {
    uint32_t greens[TAB_GREENS];
    join_greens(l, p, size, greens);
    double cost = cost_of(greens, TAB_FIRST_CACHED + (1U << (STEP * size)), header);
    cost += cost_of(p->distance, TAB_DISTANCE_SYMBOLS, header);
    for (uint32_t c = 0; c < COLOURS; ++c) {
        cost += (c != GREEN) ? cost_of(p->colours[size + 1U][c], 256, header) : 0;
    }
    return cost;
}

/* Symbols that have not been seen cost a little more than those that were seen once. */
static void price_code(const uint32_t *n, uint32_t symbols, uint16_t *prices) {
    const float few = 0.5F;
    float total = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        total += (float)n[s] + few;
    }
    const float top = tab_log2(total);
    const uint16_t unseen = (uint16_t)((float)TAB_BIT * (top - tab_log2(few)));
    for (uint32_t s = 0; s < symbols; ++s) {
        prices[s] = (n[s] == 0U) ? unseen : (uint16_t)((float)TAB_BIT * (top - tab_log2((float)n[s] + few)));
    }
}

/* Chooses the size of the cache by what the parts cost with codes of their own, and joins them in the first one. */
static void choose_cache(lesson *l, double header, tab_look *look) {
    double costs[SIZES] = {0};
    for (uint32_t k = 0; k < l->sizes; ++k) {
        for (uint32_t p = 0; p < l->count; ++p) {
            costs[k] += cost_of_part(l, &l->parts[p], k, header);
        }
    }
    part *all = l->parts;
    for (uint32_t p = 1; p < l->count; ++p) {
        const part *more = &l->parts[p];
        for (uint32_t k = 0; k <= l->sizes && k <= SIZES; ++k) {
            for (uint32_t c = 0; c < COLOURS; ++c) {
                add_counts(all->colours[k][c], more->colours[k][c], 256);
            }
        }
        add_counts(all->length, more->length, TAB_LENGTH_SYMBOLS);
        add_counts(all->distance, more->distance, TAB_DISTANCE_SYMBOLS);
        add_counts(all->cached, more->cached, l->sizes << l->most_bits);
    }
    for (uint32_t k = 0; k < l->sizes; ++k) {
        const double joined = cost_of_part(l, all, k, header);
        const double cost = (joined < costs[k]) ? joined : costs[k];
        const double saved = (look->cache_bits == 0U && look->least_saved != 0U) ? look->bits / look->least_saved : 0.0;
        if (k == 0U || cost + saved < look->bits) {
            look->bits = cost;
            look->cache_bits = STEP * k;
        }
    }
}

bool tab_is_green_shared(const uint32_t *pixels, const tab_token *tokens, uint32_t count) {
    uint32_t n[4][256] = {{0}}; /* red and blue as they are, and less green */
    uint32_t i = 0;
    for (uint32_t t = 0; t < count; ++t) {
        if (tokens[t].length == 0U || tokens[t].length == TAB_IN_CACHE) {
            const uint32_t p = pixels[i];
            const uint32_t green = p >> 8U;
            n[0][p >> 16U & 255U] += 1U;
            n[1][p & 255U] += 1U;
            n[2][((p >> 16U) - green) & 255U] += 1U;
            n[3][(p - green) & 255U] += 1U;
        }
        i += tab_pixels_of(tokens[t]);
    }
    return cost_of(n[2], 256, HEADER) + cost_of(n[3], 256, HEADER) <
           cost_of(n[0], 256, HEADER) + cost_of(n[1], 256, HEADER);
}

uint32_t tab_most_cache_bits(uint32_t size) {
    uint32_t bits = TAB_CACHE_BITS;
    while (bits > STEP && 1U << bits > size) {
        bits -= STEP;
    }
    return bits;
}

bool tab_look_learn(tab_look *look, const uint32_t *pixels, uint32_t size, tab_marks marks, const tab_token *tokens,
                    uint32_t count, uint32_t times) {
    const uint32_t most_bits = look->most_cache;
    const size_t places = (size_t)(most_bits / STEP + 1U) << most_bits;
    uint32_t parts = size / PART;
    parts = (parts < 1U) ? 1U : (parts < PARTS) ? parts : PARTS;
    lesson *l = calloc(1, sizeof *l + parts * sizeof *l->parts + (parts + 1U) * places * sizeof *l->cache);
    if (l == NULL) {
        return false;
    }
    l->sizes = most_bits / STEP + 1U;
    l->most_bits = most_bits;
    l->count = parts;
    l->pixels = size / parts;
    l->cache = (uint32_t *)(l->parts + parts);
    for (uint32_t p = 0; p < parts; ++p) {
        l->parts[p].cached = l->cache + (p + 1U) * places;
    }
    see_tokens(l, look, pixels, marks, tokens, count);
    for (uint32_t p = 0; p < parts; ++p) {
        sum_up(l, &l->parts[p]);
    }
    choose_cache(l, (double)HEADER / times, look);
    const part *all = l->parts;
    const uint32_t best = look->cache_bits / STEP;
    tab_prices *p = &look->prices;
    uint32_t greens[TAB_GREENS];
    join_greens(l, all, best, greens);
    price_code(greens, TAB_FIRST_CACHED + ((best != 0U) ? 1U << look->cache_bits : 0U), p->green);
    price_code(all->colours[best + 1U][RED], 256, p->red);
    price_code(all->colours[best + 1U][BLUE], 256, p->blue);
    price_code(all->colours[best + 1U][ALPHA], 256, p->alpha);
    price_code(all->distance, TAB_DISTANCE_SYMBOLS, p->distance);
    for (uint32_t s = 0; s < TAB_DISTANCE_SYMBOLS; ++s) {
        p->distance[s] = (uint16_t)(p->distance[s] + extra_bits(s) * TAB_BIT + FOR_COPY);
        look->bits += all->distance[s] * extra_bits(s);
    }
    for (uint32_t s = 0; s < TAB_LENGTH_SYMBOLS; ++s) {
        p->length[s] = (uint16_t)(p->green[TAB_FIRST_LENGTH + s] + extra_bits(s) * TAB_BIT);
        look->bits += all->length[s] * extra_bits(s);
    }
    free(l);
    return true;
}
