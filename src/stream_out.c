#include "stream_out.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "fresh.h"
#include "groups.h"

enum {
    STRIP = 1 << 17, /* pixels that a thread takes at a time, about */
    MOST_STRIPS = 64, /* about; larger pictures have larger ones, as each strip looks at what all before it left */
    LEAST_TILES = 3000, /* or tiles are as small as they can be */
    LEAST_GROUPED = 4096, /* pixels, or all share their codes */
    LEAST_TILE_BITS = 3,
    MOST_TILE_BITS = 7, /* so that a tile's traits count to no more than 16 bits hold */
    BATCHES = 2, /* for each thread */
    AHEAD = 2, /* tokens that would find room before the first one in a strip */
    FEW = 64, /* tokens whose prices add up to no more than 16 bits hold */
};

typedef struct strip {
    uint32_t from, to;
    /* First tokens, then the bits that they become, which begin before them and never reach those still to be read. */
    uint8_t *room;
    uint32_t count; /* tokens */
    uint64_t bits;
} strip;

typedef struct worker_state {
    void *nodes; /* room for searching */
    tab_counts *counts; /* for each group */
} worker_state;

typedef struct writing {
    const tab_search *s;
    strip *strips;
    uint32_t strip_count;
    /* Threads search batches of strips that follow each other. These are their first strips, and the count of all. */
    uint32_t batches[TAB_MOST_THREADS * BATCHES + 1];
    uint32_t batch_count;
    void *memory; /* of all that follows and of the nodes of all workers */
    uint8_t *memories; /* for each batch */
    uint8_t *tokens; /* of a noisy picture, which has many, or null for each strip to find its own room */
    worker_state *workers;
    uint32_t worker_count;
    uint32_t tile_bits, across, tiles;
    tab_traits *traits;
    uint8_t *group; /* of each tile, or null for one group */
    const tab_codes *codes;
    const tab_group_prices *prices;
    uint32_t (*costs)[TAB_PRICED_GROUPS]; /* of each tile in every group, in the place of its traits */
    _Atomic bool has_failed;
} writing;

/* Where in the picture a token begins. */
typedef struct place {
    uint32_t x, y;
    uint32_t tile;
    uint32_t tile_end; /* the first x behind it */
} place;

static place place_at(const writing *w, uint32_t x, uint32_t y) {
    y += x / w->s->width;
    x %= w->s->width;
    const uint32_t column = x >> w->tile_bits;
    const uint32_t end = (column + 1U) << w->tile_bits;
    return (place){
        .x = x,
        .y = y,
        .tile = (y >> w->tile_bits) * w->across + column,
        .tile_end = (end < w->s->width) ? end : w->s->width,
    };
}

static inline void move(const writing *w, place *p, uint32_t pixels) {
    p->x += pixels;
    if (p->x >= p->tile_end) {
        *p = place_at(w, p->x, p->y);
    }
}

static_assert(sizeof(uint32_t[TAB_PRICED_GROUPS]) == sizeof(tab_traits), "they share their place");

/* The room of the memory of a batch. */
static void *room_of(const writing *w, uint32_t batch) {
    return w->memories + batch * tab_memory_bytes(w->s->size);
}

/* Empties the traits or costs of all tiles in a strip, which nobody else touches before. */
static void clear_tiles(const writing *w, const strip *s) {
    const uint32_t from = (s->from / w->s->width >> w->tile_bits) * w->across;
    const uint32_t to = (((s->to - 1U) / w->s->width >> w->tile_bits) + 1U) * w->across;
    memset(w->traits + from, 0, (to - from) * sizeof *w->traits);
}

/* Finds out what each batch leaves behind for the next one, which then need not wait for it. */
static void trace_task(void *context, uint32_t worker, uint32_t index) {
    const writing *w = context;
    (void)worker;
    tab_memory_trace(w->s, tab_memory_empty(room_of(w, index + 1U), w->s->size), w->strips[w->batches[index]].from,
                     w->strips[w->batches[index + 1U]].from);
}

static void join_task(void *context, uint32_t worker, uint32_t index) {
    const writing *w = context;
    (void)worker;
    for (uint32_t b = 2; b < w->batch_count; ++b) { /* before the first two there is nothing to add */
        tab_memory_join(w->s, tab_memory_in(room_of(w, b)), tab_memory_in(room_of(w, b - 1U)), index, w->worker_count);
    }
}

/* How a tile's colours are told apart: by 16 even steps, or by how far they are from 0, with 0 a class of its own. */
typedef struct classes {
    uint8_t even[256], near[256];
} classes;

static void fill_classes(classes *c) {
    for (uint32_t v = 0; v < 256U; ++v) {
        const uint32_t far = (v < 128U) ? v : 256U - v;
        const uint32_t bits = (far != 0U) ? 32U - (uint32_t)__builtin_clz(far) : 0U;
        c->even[v] = (uint8_t)(v / 16U);
        c->near[v] = (uint8_t)((v < 128U) ? bits : 16U - bits); /* 0 to 7 from 0 up, 8 to 15 down from it */
    }
}

static tab_token *tokens_of(const strip *s) {
    return (tab_token *)(void *)s->room + AHEAD;
}

static inline void count_traits(uint16_t *n, tab_token t, const uint8_t *green, const uint8_t *others) {
    if (t.length == 0U) {
        n[green[t.value >> 8U & 255U]] += 1U;
        n[16U + others[t.value >> 16U & 255U]] += 1U;
        n[32U + others[t.value & 255U]] += 1U;
    } else if (t.length == TAB_IN_CACHE) {
        n[48] += 1U;
    } else {
        const uint32_t symbol = tab_prefix_of(t.length).symbol;
        n[49U + ((symbol < 14U) ? symbol / 2U : 7U)] += 1U;
        n[57U + tab_prefix_of(t.value).symbol / 6U] += 1U;
    }
}

/* Searches a strip. The memory holds what is before it. False without memory for the tokens. */
static bool find_in(const writing *w, tab_memory memory, void *nodes, strip *s) {
    if (w->tokens == NULL) {
        s->room = malloc(((size_t)(s->to - s->from) + AHEAD) * sizeof(tab_token));
        if (s->room == NULL) {
            return false;
        }
    }
    s->count = tab_find(w->s, memory, nodes, s->from, s->to, tokens_of(s));
    if (w->tokens == NULL) {
        uint8_t *less = realloc(s->room, ((size_t)s->count + AHEAD) * sizeof(tab_token));
        s->room = (less != NULL) ? less : s->room;
    }
    if (w->traits != NULL) {
        clear_tiles(w, s);
        const tab_token *tokens = tokens_of(s);
        place p = place_at(w, s->from, 0);
        classes c;
        fill_classes(&c);
        const uint8_t *green = w->s->is_guessed ? c.near : c.even;
        for (uint32_t t = 0; t < s->count; ++t) {
            count_traits(w->traits[p.tile].of, tokens[t], green, c.near);
            move(w, &p, tab_pixels_of(tokens[t]));
        }
    }
    return true;
}

static void find_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    void *room = room_of(w, index);
    const tab_memory memory = (index == 0U) ? tab_memory_empty(room, w->s->size) : tab_memory_in(room);
    if (index != 0U) {
        tab_memory_begin(w->s, memory);
    }
    bool is_fine = true;
    for (uint32_t k = w->batches[index]; k < w->batches[index + 1U] && is_fine; ++k) {
        is_fine = find_in(w, memory, w->workers[worker].nodes, &w->strips[k]);
    }
    if (!is_fine) {
        atomic_store_explicit(&w->has_failed, true, memory_order_relaxed);
    }
}

static inline void count_token(tab_counts *c, tab_token t) {
    if (t.length == 0U) {
        c->green[t.value >> 8U & 255U] += 1U;
        c->red[t.value >> 16U & 255U] += 1U;
        c->blue[t.value & 255U] += 1U;
        c->alpha[t.value >> 24U] += 1U;
    } else if (t.length == TAB_IN_CACHE) {
        c->green[TAB_FIRST_CACHED + t.value] += 1U;
    } else {
        c->green[TAB_FIRST_LENGTH + tab_prefix_of(t.length).symbol] += 1U;
        c->distance[tab_prefix_of(t.value).symbol] += 1U;
    }
}

static void count_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    tab_counts *c = w->workers[worker].counts;
    const strip *s = &w->strips[index];
    const tab_token *tokens = tokens_of(s);
    if (w->group == NULL) {
        for (uint32_t t = 0; t < s->count; ++t) {
            count_token(c, tokens[t]);
        }
        return;
    }
    place p = place_at(w, s->from, 0);
    for (uint32_t t = 0; t < s->count; ++t) {
        count_token(&c[w->group[p.tile]], tokens[t]);
        move(w, &p, tab_pixels_of(tokens[t]));
    }
}

static inline void add_prices(uint16_t *sums, const uint8_t *prices) {
    for (uint32_t g = 0; g < TAB_PRICED_GROUPS; ++g) {
        sums[g] = (uint16_t)(sums[g] + prices[g]);
    }
}

static inline void add_sums(uint32_t *costs, uint16_t *sums) {
    for (uint32_t g = 0; g < TAB_PRICED_GROUPS; ++g) {
        costs[g] += sums[g];
        sums[g] = 0;
    }
}

static inline __attribute__((always_inline)) void price_strip(writing *w, const strip *s) {
    const uint8_t (*prices)[TAB_PRICED_GROUPS] = w->prices->of;
    const tab_token *tokens = tokens_of(s);
    uint16_t sums[TAB_PRICED_GROUPS] = {0}; /* of the last few tokens, which are all in one tile */
    uint32_t few = 0;
    place p = place_at(w, s->from, 0);
    for (uint32_t t = 0; t < s->count; ++t) {
        const tab_token k = tokens[t];
        const uint32_t tile = p.tile;
        const bool is_left_out = k.length == 0U && w->s->is_noisy && t % 2U != 0U; /* half of so many are enough */
        if (k.length == 0U && !is_left_out) {
            const uint8_t *green = prices[k.value >> 8U & 255U];
            const uint8_t *red = prices[TAB_FIRST_RED + (k.value >> 16U & 255U)];
            const uint8_t *blue = prices[TAB_FIRST_BLUE + (k.value & 255U)];
            const uint8_t *alpha = prices[TAB_FIRST_ALPHA + (k.value >> 24U)];
            for (uint32_t g = 0; g < TAB_PRICED_GROUPS; ++g) {
                sums[g] = (uint16_t)(sums[g] + green[g] + red[g] + blue[g] + alpha[g]);
            }
        } else if (k.length == TAB_IN_CACHE) {
            add_prices(sums, prices[TAB_FIRST_CACHED + k.value]);
        } else if (!is_left_out) {
            add_prices(sums, prices[TAB_FIRST_LENGTH + tab_prefix_of(k.length).symbol]);
            add_prices(sums, prices[TAB_FIRST_DISTANCE + tab_prefix_of(k.value).symbol]);
        }
        move(w, &p, tab_pixels_of(k));
        few += 1U;
        if (p.tile != tile || few == FEW || t + 1U == s->count) {
            add_sums(w->costs[tile], sums);
            few = 0;
        }
    }
}

#if TAB_X86
static TAB_AVX2 void price_strip_quickly(writing *w, const strip *s) {
    price_strip(w, s);
}
#endif

static void price_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    (void)worker;
    clear_tiles(w, &w->strips[index]);
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        price_strip_quickly(w, &w->strips[index]);
        return;
    }
#endif
    price_strip(w, &w->strips[index]);
}

static inline void write_token(tab_bits *b, const tab_codes *k, tab_token t) {
    if (t.length == 0U) {
        const tab_prefix_code g = k->green[t.value >> 8U & 255U];
        const tab_prefix_code r = k->red[t.value >> 16U & 255U];
        const tab_prefix_code l = k->blue[t.value & 255U];
        const tab_prefix_code a = k->alpha[t.value >> 24U];
        const uint32_t two = (uint32_t)g.len + r.len;
        tab_bits_put(b, (uint64_t)g.bits | (uint64_t)r.bits << g.len | (uint64_t)l.bits << two, two + l.len);
        if (a.len != 0U) {
            tab_bits_put(b, a.bits, a.len);
        }
    } else if (t.length == TAB_IN_CACHE) {
        const tab_prefix_code g = k->green[TAB_FIRST_CACHED + t.value];
        tab_bits_put(b, g.bits, g.len);
    } else {
        const tab_prefix l = tab_prefix_of(t.length);
        const tab_prefix d = tab_prefix_of(t.value);
        const tab_prefix_code g = k->green[TAB_FIRST_LENGTH + l.symbol];
        const tab_prefix_code c = k->distance[d.symbol];
        tab_bits_put(b, (uint64_t)g.bits | (uint64_t)l.extra << g.len, g.len + l.extra_bits);
        tab_bits_put(b, (uint64_t)c.bits | (uint64_t)d.extra << c.len, c.len + d.extra_bits);
    }
}

/* No token takes more than 60 bits, and up to 8 bytes are written behind the last one. */
static void write_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    (void)worker;
    strip *s = &w->strips[index];
    const tab_token *tokens = tokens_of(s);
    tab_bits b = {.next = s->room};
    if (w->group == NULL) {
        for (uint32_t t = 0; t < s->count; ++t) {
            write_token(&b, w->codes, tokens[t]);
        }
    } else {
        place p = place_at(w, s->from, 0);
        for (uint32_t t = 0; t < s->count; ++t) {
            write_token(&b, &w->codes[w->group[p.tile]], tokens[t]);
            move(w, &p, tab_pixels_of(tokens[t]));
        }
    }
    s->bits = (uint64_t)(b.next - s->room) * 8U + b.count;
    memset(b.next + (b.count != 0U), 0, 8);
}

/* About how long it takes to search a strip. */
static uint32_t work_in(const writing *w, const strip *s) {
    uint32_t edges = 0;
    for (uint32_t k = s->from / 64U; k < s->to / 64U; ++k) {
        edges += (uint32_t)__builtin_popcountll(~w->s->marks.left[k]);
    }
    return edges + (s->to - s->from) / 16U;
}

/* Divides the strips into a few batches for each thread that take about as long as each other. */
static void divide(writing *w) {
    const uint32_t most = (w->worker_count == 1U) ? 1U : w->worker_count * BATCHES;
    uint64_t rest = 0;
    for (uint32_t s = 0; s < w->strip_count && most > 1U; ++s) {
        rest += work_in(w, &w->strips[s]);
    }
    uint64_t work = 0;
    for (uint32_t s = 0; s < w->strip_count && most > 1U; ++s) {
        if (work * (most - w->batch_count) >= rest && w->batch_count + 1U < most) {
            w->batch_count += 1U;
            w->batches[w->batch_count] = s;
            rest -= work;
            work = 0;
        }
        work += work_in(w, &w->strips[s]);
    }
    w->batch_count += 1U;
    w->batches[w->batch_count] = w->strip_count;
}

static bool open_strips(writing *w, tab_pool *pool) {
    const uint32_t width = w->s->width;
    const uint32_t side = 1U << w->tile_bits;
    const uint32_t pixels = (w->s->size / MOST_STRIPS > STRIP) ? w->s->size / MOST_STRIPS : STRIP;
    const uint32_t rows = (pixels / width / side + 1U) * side;
    w->strip_count = ((w->s->size / w->s->width) + rows - 1U) / rows;
    w->worker_count = tab_pool_threads(pool);
    w->strips = calloc(w->strip_count, sizeof *w->strips);
    w->workers = calloc(w->worker_count, sizeof *w->workers);
    if (w->strips == NULL || w->workers == NULL) {
        return false;
    }
    for (uint32_t s = 0; s < w->strip_count; ++s) {
        w->strips[s].from = s * rows * width;
        w->strips[s].to = ((w->s->size / w->s->width) - s * rows < rows) ? w->s->size : (s + 1U) * rows * width;
    }
    divide(w);
    const size_t traits = w->tiles * sizeof *w->traits;
    const size_t memories = w->batch_count * tab_memory_bytes(w->s->size);
    const size_t nodes = w->worker_count * tab_nodes_bytes();
    const size_t tokens = ((size_t)w->s->size + (size_t)w->strip_count * AHEAD) * sizeof(tab_token);
    uint8_t *room = tab_large_open(traits + memories + nodes + (w->s->is_noisy ? tokens : 0U), &w->memory);
    if (room == NULL) {
        return false;
    }
    w->traits = (w->tiles != 0U) ? (tab_traits *)(void *)room : NULL;
    w->costs = (uint32_t (*)[TAB_PRICED_GROUPS])(void *)room;
    w->memories = room + traits;
    for (uint32_t i = 0; i < w->worker_count; ++i) {
        w->workers[i].nodes = w->memories + memories + i * tab_nodes_bytes();
    }
    w->tokens = w->s->is_noisy ? w->memories + memories + nodes : NULL;
    for (uint32_t s = 0; s < w->strip_count && w->s->is_noisy; ++s) {
        w->strips[s].room = w->tokens + ((size_t)w->strips[s].from + (size_t)s * AHEAD) * sizeof(tab_token);
    }
    if (w->batch_count > 1U) {
        tab_pool_run(pool, w->batch_count - 1U, trace_task, w);
        tab_pool_run(pool, w->worker_count, join_task, w);
    }
    return true;
}

static void close_strips(writing *w) {
    for (uint32_t s = 0; w->strips != NULL && w->tokens == NULL && s < w->strip_count; ++s) {
        free(w->strips[s].room);
    }
    for (uint32_t i = 0; w->workers != NULL && i < w->worker_count; ++i) {
        free(w->workers[i].counts);
    }
    free(w->strips);
    free(w->workers);
    free(w->memory);
}

/* Counts the symbols of each group into the first worker's counts. */
static bool count_all(writing *w, tab_pool *pool, uint32_t groups, uint32_t greens) {
    for (uint32_t i = 0; i < w->worker_count; ++i) {
        w->workers[i].counts = calloc(groups, sizeof *w->workers[i].counts);
        if (w->workers[i].counts == NULL) {
            return false;
        }
    }
    tab_pool_run(pool, w->strip_count, count_task, w);
    for (uint32_t i = 1; i < w->worker_count; ++i) {
        for (uint32_t g = 0; g < groups; ++g) {
            tab_counts_add(&w->workers[0].counts[g], &w->workers[i].counts[g], greens);
        }
    }
    return true;
}

/* Says which group each tile is in. A tile where nothing begins takes the one before it, which costs least. */
static bool write_groups(tab_out *o, const writing *w, uint32_t down) {
    if (!tab_out_reserve(o, 8)) {
        return false;
    }
    tab_bits_put(&o->bits, 1U | (w->tile_bits - 2U) << 1U, 4);
    uint32_t *map = calloc((size_t)w->tiles + 4U, sizeof *map);
    if (map == NULL) {
        return false;
    }
    for (uint32_t t = 0; t < w->tiles; ++t) {
        map[t] = 0xFF000000U | (uint32_t)w->group[t] << 8U;
    }
    const bool is_fine = tab_write_small(o, map, w->across, down);
    free(map);
    return is_fine;
}

typedef struct coding {
    const tab_counts *counts;
    uint32_t greens;
    tab_codes *codes;
    tab_out *outs; /* for each group */
} coding;

static void codes_task(void *context, uint32_t worker, uint32_t index) {
    const coding *c = context;
    (void)worker;
    tab_codes_write(&c->outs[index], &c->counts[index], c->greens, &c->codes[index]);
}

/* Writes the codes of all groups. Null without memory. */
static tab_codes *write_codes(const writing *w, tab_pool *pool, tab_out *o, uint32_t groups, uint32_t greens) {
    coding c = {
        .counts = w->workers[0].counts,
        .greens = greens,
        .codes = malloc(groups * sizeof *c.codes),
        .outs = calloc(groups, sizeof *c.outs),
    };
    bool is_fine = c.codes != NULL && c.outs != NULL;
    if (is_fine) {
        tab_pool_run(pool, groups, codes_task, &c);
        for (uint32_t g = 0; g < groups; ++g) {
            const tab_out *part = &c.outs[g];
            is_fine = is_fine && !part->has_failed;
            if (is_fine) {
                tab_out_append(o, part->start, (uint64_t)(part->bits.next - part->start) * 8U + part->bits.count);
            }
            free(part->start);
        }
    }
    free(c.outs);
    if (!is_fine || o->has_failed) {
        free(c.codes);
        return NULL;
    }
    return c.codes;
}

static bool write_strips(writing *w, tab_pool *pool, tab_out *o, uint32_t groups, uint32_t greens) {
    tab_codes *codes = write_codes(w, pool, o, groups, greens);
    if (codes == NULL) {
        return false;
    }
    w->codes = codes;
    tab_pool_run(pool, w->strip_count, write_task, w);
    free(codes);
    uint64_t bits = 0;
    for (uint32_t s = 0; s < w->strip_count; ++s) {
        bits += w->strips[s].bits;
    }
    if (atomic_load(&w->has_failed) || !tab_out_reserve(o, (size_t)(bits / 8U) + 8U)) {
        return false;
    }
    for (uint32_t s = 0; s < w->strip_count; ++s) {
        tab_out_append(o, w->strips[s].room, w->strips[s].bits);
    }
    return !o->has_failed;
}

static bool sort_again(writing *w, tab_pool *pool, uint32_t groups, uint32_t greens, uint8_t *group) {
    tab_group_prices *prices = calloc(1, sizeof *prices);
    bool is_fine = prices != NULL;
    if (is_fine) {
        tab_groups_price(w->workers[0].counts, groups, greens, prices);
        w->prices = prices;
        tab_pool_run(pool, w->strip_count, price_task, w);
        tab_groups_assign(w->costs, w->tiles, groups, group);
        for (uint32_t i = 0; i < w->worker_count; ++i) {
            free(w->workers[i].counts);
            w->workers[i].counts = NULL;
        }
        is_fine = count_all(w, pool, groups, greens);
    }
    free(prices);
    return is_fine;
}

/* One set of codes for all. */
static bool write_ungrouped(writing *w, tab_pool *pool, tab_out *o, uint32_t greens) {
    return count_all(w, pool, 1, greens) && write_strips(w, pool, o, 1, greens);
}

/* Codes that suit different parts of the picture, or one set of them. */
static bool write_grouped(writing *w, tab_pool *pool, tab_out *o, uint32_t greens) {
    const uint32_t down = ((w->s->size / w->s->width) + (1U << w->tile_bits) - 1U) >> w->tile_bits;
    uint8_t *group = calloc(w->tiles, sizeof *group);
    if (group == NULL) {
        return false;
    }
    uint32_t groups = tab_groups_sort(pool, w->traits, w->tiles, group);
    w->group = (groups > 1U) ? group : NULL;
    bool is_fine = groups > 0U && count_all(w, pool, groups, greens);
    if (is_fine && groups > 1U) {
        uint8_t renamed[TAB_MOST_GROUPS];
        groups = tab_groups_join(pool, w->workers[0].counts, groups, greens, renamed);
        for (uint32_t t = 0; t < w->tiles; ++t) {
            group[t] = (t != 0U && tab_traits_are_empty(&w->traits[t])) ? group[t - 1U] : renamed[group[t]];
        }
        w->group = (groups > 1U) ? group : NULL;
        if (groups > 1U) {
            is_fine = sort_again(w, pool, groups, greens, group);
            if (is_fine) {
                groups = tab_groups_join(pool, w->workers[0].counts, groups, greens, renamed);
            }
            for (uint32_t t = 0; t < w->tiles && is_fine; ++t) {
                group[t] = renamed[group[t]];
            }
            w->group = (groups > 1U) ? group : NULL;
        }
    }
    if (is_fine && groups > 1U) {
        is_fine = write_groups(o, w, down);
    } else if (is_fine) {
        tab_bits_put(&o->bits, 0, 1);
    }
    is_fine = is_fine && write_strips(w, pool, o, groups, greens);
    free(group);
    return is_fine;
}

bool tab_write_picture(tab_pool *pool, tab_out *o, const tab_search *search) {
    writing w = {.s = search, .tile_bits = MOST_TILE_BITS};
    while (w.tile_bits > LEAST_TILE_BITS && search->size >> (2U * w.tile_bits) < LEAST_TILES) {
        w.tile_bits -= 1U;
    }
    const uint32_t side = 1U << w.tile_bits;
    w.across = (search->width + side - 1U) >> w.tile_bits;
    const bool is_tiny = search->size < LEAST_GROUPED;
    w.tiles = is_tiny ? 0U : w.across * ((search->size / search->width + side - 1U) >> w.tile_bits);
    bool is_fine = tab_out_reserve(o, 16) && open_strips(&w, pool);
    if (is_fine) {
        const uint32_t bits = search->cache_bits;
        const uint32_t greens = TAB_FIRST_CACHED + ((bits != 0U) ? 1U << bits : 0U);
        tab_bits_put(&o->bits, (bits != 0U) ? 1U | bits << 1U : 0U, (bits != 0U) ? 5 : 1);
        tab_pool_run(pool, w.batch_count, find_task, &w);
        is_fine = !atomic_load(&w.has_failed);
        if (is_tiny && is_fine) {
            tab_bits_put(&o->bits, 0, 1);
            is_fine = write_ungrouped(&w, pool, o, greens);
        } else if (is_fine) {
            is_fine = write_grouped(&w, pool, o, greens);
        }
    }
    close_strips(&w);
    return is_fine;
}

const tab_token *tab_search_all(const tab_search *search, uint32_t *count, void **memory) {
    const size_t before = tab_memory_bytes(search->size);
    const size_t nodes = tab_nodes_bytes();
    uint8_t *room = tab_large_open(before + nodes + ((size_t)search->size + 1U) * sizeof(tab_token), memory);
    if (room == NULL) {
        return NULL;
    }
    tab_token *tokens = (tab_token *)(void *)(room + before + nodes);
    *count = tab_find(search, tab_memory_empty(room, search->size), (void *)(room + before), 0, search->size, tokens);
    return tokens;
}

bool tab_write_small(tab_out *o, const uint32_t *pixels, uint32_t width, uint32_t height) {
    tab_pool *pool = tab_pool_open(1);
    const uint32_t words = tab_marks_words(width * height);
    uint64_t *marks = malloc((size_t)words * 2U * sizeof *marks);
    bool is_fine = pool != NULL && marks != NULL && tab_out_reserve(o, 8);
    if (is_fine) {
        tab_prices prices;
        tab_prices_guess(&prices, 4, 4, 4, 4);
        const tab_search search = {
            .pixels = pixels,
            .size = width * height,
            .width = width,
            .marks = {.left = marks, .above = marks + words},
            .key_pixels = 4,
            .prices = &prices,
        };
        tab_mark(pool, pixels, width, height, search.marks);
        writing w = {.s = &search, .tile_bits = LEAST_TILE_BITS};
        is_fine = open_strips(&w, pool);
        if (is_fine) {
            tab_bits_put(&o->bits, 0, 1);
            tab_pool_run(pool, w.batch_count, find_task, &w);
            is_fine = !atomic_load(&w.has_failed) && write_ungrouped(&w, pool, o, TAB_FIRST_CACHED);
        }
        close_strips(&w);
    }
    free(marks);
    tab_pool_close(pool);
    return is_fine;
}
