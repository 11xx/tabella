#include "stream_out.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "groups.h"

enum {
    STRIP = 1 << 17, /* pixels that a thread takes at a time, about */
    MOST_STRIPS = 64, /* about; larger pictures have larger ones, as each strip looks at what all before it left */
    LEAST_TILES = 3000, /* or tiles are as small as they can be */
    LEAST_GROUPED = 4096, /* pixels, or all share their codes */
    LEAST_TILE_BITS = 3,
    MOST_TILE_BITS = 7, /* so that a tile's traits count to no more than 16 bits hold */
    CACHED = 1 << TAB_CACHE_BITS,
};

typedef struct strip {
    uint32_t from, to;
    tab_token *tokens;
    uint32_t count;
    uint8_t *bytes;
    uint64_t bits;
} strip;

typedef struct worker_state {
    tab_memory memory;
    tab_counts *counts; /* for each group */
} worker_state;

typedef struct writing {
    const tab_search *s;
    strip *strips;
    uint32_t strip_count;
    tab_trace *traces; /* of each strip but the last, when there are several threads */
    worker_state *workers;
    uint32_t worker_count;
    uint32_t tile_bits, across, tiles;
    tab_traits *traits;
    uint8_t *group; /* of each tile, or null for one group */
    const tab_codes *codes;
    const tab_group_prices *prices;
    uint32_t (*costs)[TAB_PRICED_GROUPS]; /* of each tile in every group */
    _Atomic bool has_failed;
} writing;

/* Where in the picture a token begins. */
typedef struct place {
    uint32_t x;
    uint32_t tile; /* the first one of the row */
    uint32_t y;
} place;

static inline place place_at(const writing *w, uint32_t i) {
    const uint32_t y = i / w->s->width;
    return (place){.x = i % w->s->width, .y = y, .tile = (y >> w->tile_bits) * w->across};
}

static inline uint32_t tile_of(const writing *w, place p) {
    return p.tile + (p.x >> w->tile_bits);
}

static inline void move(const writing *w, place *p, uint32_t pixels) {
    p->x += pixels;
    while (p->x >= w->s->width) {
        p->x -= w->s->width;
        p->y += 1U;
        p->tile = (p->y >> w->tile_bits) * w->across;
    }
}

static void trace_task(void *context, uint32_t worker, uint32_t index) {
    const writing *w = context;
    (void)worker;
    tab_trace_pixels(w->s, w->traces[index], w->strips[index].from, w->strips[index].to);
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

static void find_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    worker_state *state = &w->workers[worker];
    strip *s = &w->strips[index];
    const uint32_t size = s->to - s->from;
    if (atomic_load_explicit(&w->has_failed, memory_order_relaxed)) {
        return; /* a strip may need what the one before it left */
    }
    const bool is_open = state->memory.recent != NULL || tab_memory_open(&state->memory, w->s->size);
    s->tokens = malloc(((size_t)size + 1U) * sizeof *s->tokens);
    if (!is_open || s->tokens == NULL) {
        atomic_store_explicit(&w->has_failed, true, memory_order_relaxed);
        return;
    }
    if (state->memory.end != s->from) {
        tab_memory_join(w->s, &state->memory, w->traces, index, s->from);
    }
    s->count = tab_find(w->s, &state->memory, s->from, s->to, s->tokens);
    tab_token *less = realloc(s->tokens, ((size_t)s->count + 1U) * sizeof *less);
    s->tokens = (less != NULL) ? less : s->tokens;
    if (w->traits != NULL) {
        place p = place_at(w, s->from);
        classes c;
        fill_classes(&c);
        const uint8_t *green = w->s->is_guessed ? c.near : c.even;
        for (uint32_t t = 0; t < s->count; ++t) {
            count_traits(w->traits[tile_of(w, p)].of, s->tokens[t], green, c.near);
            move(w, &p, tab_pixels_of(s->tokens[t]));
        }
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
    if (w->group == NULL) {
        for (uint32_t t = 0; t < s->count; ++t) {
            count_token(c, s->tokens[t]);
        }
        return;
    }
    place p = place_at(w, s->from);
    for (uint32_t t = 0; t < s->count; ++t) {
        count_token(&c[w->group[tile_of(w, p)]], s->tokens[t]);
        move(w, &p, tab_pixels_of(s->tokens[t]));
    }
}

static inline void add_prices(uint32_t *sum, const uint8_t *prices) {
    for (uint32_t g = 0; g < TAB_PRICED_GROUPS; ++g) {
        sum[g] += prices[g];
    }
}

static inline __attribute__((always_inline)) void price_strip(writing *w, const strip *s) {
    const uint8_t (*prices)[TAB_PRICED_GROUPS] = w->prices->of;
    place p = place_at(w, s->from);
    for (uint32_t t = 0; t < s->count; ++t) {
        const tab_token k = s->tokens[t];
        uint32_t *sum = w->costs[tile_of(w, p)];
        if (k.length == 0U) {
            add_prices(sum, prices[k.value >> 8U & 255U]);
            add_prices(sum, prices[TAB_FIRST_RED + (k.value >> 16U & 255U)]);
            add_prices(sum, prices[TAB_FIRST_BLUE + (k.value & 255U)]);
            add_prices(sum, prices[TAB_FIRST_ALPHA + (k.value >> 24U)]);
        } else if (k.length == TAB_IN_CACHE) {
            add_prices(sum, prices[TAB_FIRST_CACHED + k.value]);
        } else {
            add_prices(sum, prices[TAB_FIRST_LENGTH + tab_prefix_of(k.length).symbol]);
            add_prices(sum, prices[TAB_FIRST_DISTANCE + tab_prefix_of(k.value).symbol]);
        }
        move(w, &p, tab_pixels_of(k));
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

static void write_task(void *context, uint32_t worker, uint32_t index) {
    writing *w = context;
    (void)worker;
    strip *s = &w->strips[index];
    /* No token takes more than 60 bits. */
    s->bytes = malloc(((size_t)s->count + 2U) * 8U);
    if (s->bytes == NULL) {
        atomic_store_explicit(&w->has_failed, true, memory_order_relaxed);
        return;
    }
    tab_bits b = {.next = s->bytes};
    if (w->group == NULL) {
        for (uint32_t t = 0; t < s->count; ++t) {
            write_token(&b, w->codes, s->tokens[t]);
        }
    } else {
        place p = place_at(w, s->from);
        for (uint32_t t = 0; t < s->count; ++t) {
            write_token(&b, &w->codes[w->group[tile_of(w, p)]], s->tokens[t]);
            move(w, &p, tab_pixels_of(s->tokens[t]));
        }
    }
    s->bits = (uint64_t)(b.next - s->bytes) * 8U + b.count;
    memset(b.next + (b.count != 0U), 0, 8);
    free(s->tokens);
    s->tokens = NULL;
}

/* Finds out what each strip leaves behind, so that the next ones need not wait for it. */
static bool trace_strips(writing *w, tab_pool *pool) {
    const uint32_t count = w->strip_count - 1U;
    const size_t slots = (size_t)2 << tab_slot_bits(w->s->size);
    w->traces = calloc(count, sizeof *w->traces);
    if (w->traces == NULL) {
        return false;
    }
    w->traces[0].recent = calloc(count * slots, sizeof *w->traces[0].recent);
    w->traces[0].last = calloc((size_t)count * CACHED, sizeof *w->traces[0].last);
    if (w->traces[0].recent == NULL || w->traces[0].last == NULL) {
        return false;
    }
    for (uint32_t t = 1; t < count; ++t) {
        w->traces[t].recent = w->traces[0].recent + t * slots;
        w->traces[t].last = w->traces[0].last + (size_t)t * CACHED;
    }
    tab_pool_run(pool, count, trace_task, w);
    return true;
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
    return w->worker_count == 1U || w->strip_count == 1U || trace_strips(w, pool);
}

static void close_strips(writing *w) {
    for (uint32_t s = 0; w->strips != NULL && s < w->strip_count; ++s) {
        free(w->strips[s].tokens);
        free(w->strips[s].bytes);
    }
    if (w->traces != NULL) {
        free(w->traces[0].recent);
        free(w->traces[0].last);
        free(w->traces);
    }
    for (uint32_t i = 0; w->workers != NULL && i < w->worker_count; ++i) {
        tab_memory_close(&w->workers[i].memory);
        free(w->workers[i].counts);
    }
    free(w->strips);
    free(w->workers);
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
        tab_out_append(o, w->strips[s].bytes, w->strips[s].bits);
    }
    return !o->has_failed;
}

static bool sort_again(writing *w, tab_pool *pool, uint32_t groups, uint32_t greens, uint8_t *group) {
    tab_group_prices *prices = calloc(1, sizeof *prices);
    w->costs = calloc(w->tiles, sizeof *w->costs);
    bool is_fine = prices != NULL && w->costs != NULL;
    if (is_fine) {
        tab_groups_price(w->workers[0].counts, groups, greens, prices);
        w->prices = prices;
        tab_pool_run(pool, w->strip_count, price_task, w);
        is_fine = tab_groups_assign((const uint32_t (*)[TAB_PRICED_GROUPS])w->costs, w->tiles, groups, group);
        for (uint32_t i = 0; i < w->worker_count; ++i) {
            free(w->workers[i].counts);
            w->workers[i].counts = NULL;
        }
        is_fine = is_fine && count_all(w, pool, groups, greens);
    }
    free(prices);
    free(w->costs);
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
    w.tiles = w.across * ((search->size / search->width + side - 1U) >> w.tile_bits);
    const bool is_tiny = search->size < LEAST_GROUPED;
    w.traits = is_tiny ? NULL : calloc(w.tiles, sizeof *w.traits);
    bool is_fine = (is_tiny || w.traits != NULL) && tab_out_reserve(o, 16) && open_strips(&w, pool);
    if (is_fine) {
        const uint32_t bits = search->cache_bits;
        const uint32_t greens = TAB_FIRST_CACHED + ((bits != 0U) ? 1U << bits : 0U);
        tab_bits_put(&o->bits, (bits != 0U) ? 1U | bits << 1U : 0U, (bits != 0U) ? 5 : 1);
        tab_pool_run(pool, w.strip_count, find_task, &w);
        is_fine = !atomic_load(&w.has_failed);
        if (is_tiny && is_fine) {
            tab_bits_put(&o->bits, 0, 1);
            is_fine = write_ungrouped(&w, pool, o, greens);
        } else if (is_fine) {
            is_fine = write_grouped(&w, pool, o, greens);
        }
    }
    close_strips(&w);
    free(w.traits);
    return is_fine;
}

bool tab_learn(const tab_search *search, uint32_t times, tab_look *looks, uint32_t count) {
    tab_memory memory = {0};
    tab_token *tokens = malloc(((size_t)search->size + 1U) * sizeof *tokens);
    bool is_fine = tokens != NULL && tab_memory_open(&memory, search->size);
    if (is_fine) {
        const uint32_t found = tab_find(search, &memory, 0, search->size, tokens);
        for (uint32_t k = 0; k < count; ++k) {
            is_fine =
                is_fine && tab_look_learn(&looks[k], search->pixels, search->size, search->marks, tokens, found, times);
        }
    }
    tab_memory_close(&memory);
    free(tokens);
    return is_fine;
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
            tab_pool_run(pool, w.strip_count, find_task, &w);
            is_fine = !atomic_load(&w.has_failed) && write_ungrouped(&w, pool, o, TAB_FIRST_CACHED);
        }
        close_strips(&w);
    }
    free(marks);
    tab_pool_close(pool);
    return is_fine;
}
