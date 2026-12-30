#include "stream_out.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "groups.h"

enum {
    STRIP = 1 << 18, /* pixels that a thread takes at a time, about */
    MOST_TILES = 12000,
    LEAST_TILE_BITS = 4,
    MOST_TILE_BITS = 7, /* so that a tile's traits count to no more than 16 bits hold */
    CACHED = 1 << TAB_CACHE_BITS,
};

#define IN_CACHE UINT32_MAX

/* A symbol of the stream. */
typedef struct token {
    uint32_t value; /* a pixel, a place in the cache, or the code of a distance */
    uint32_t length; /* 0 for a pixel, IN_CACHE, or the length of a copy */
} token;

typedef struct strip {
    uint32_t from, to;
    token *tokens;
    uint32_t count;
    uint8_t *bytes;
    uint64_t bits;
    /* For each place in the cache the last colour of this strip, where there is one. Only for several threads. */
    uint32_t *colours;
    bool *has_colour;
} strip;

typedef struct worker_state {
    tab_memory memory;
    tab_steps steps;
    uint32_t cache[CACHED];
    uint32_t cached_to; /* the cache is that of the pixels before */
    tab_counts *counts; /* for each group */
} worker_state;

typedef struct writing {
    const tab_image *image;
    const tab_search *s;
    strip *strips;
    uint32_t strip_count;
    worker_state *workers;
    uint32_t worker_count;
    uint32_t tile_bits, across, tiles;
    tab_traits *traits;
    uint8_t *group; /* of each tile, or null for one group */
    const tab_codes *codes;
    _Atomic bool has_failed;
} writing;

static inline uint32_t place_of(uint32_t pixel) {
    return pixel * 0x1e35a7bdU >> (32 - TAB_CACHE_BITS);
}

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

static inline uint32_t pixels_of(token t) {
    return (t.length == 0U || t.length == IN_CACHE) ? 1U : t.length;
}

/* Finds out which colours a strip leaves in the cache, so that the next ones need not wait for it. */
static void colours_task(void *context, uint32_t worker, uint32_t index) {
    const writing *w = context;
    (void)worker;
    strip *s = &w->strips[index];
    for (uint32_t i = s->from; i < s->to;) {
        const uint32_t pixel = w->s->pixels[i];
        const uint32_t slot = place_of(pixel);
        s->colours[slot] = pixel;
        s->has_colour[slot] = true;
        i += 1U;
        i += (i < s->to) ? tab_run_from(w->s->marks.left, i) : 0U;
    }
}

/* Makes the cache what it is before a strip. */
static void ready_cache(const writing *w, worker_state *state, uint32_t index) {
    if (state->cached_to == w->strips[index].from) {
        return;
    }
    memset(state->cache, 0, sizeof state->cache);
    bool known[CACHED] = {false};
    uint32_t left = CACHED;
    for (uint32_t s = index; s-- > 0U && left > 0U;) {
        for (uint32_t slot = 0; slot < CACHED; ++slot) {
            if (!known[slot] && w->strips[s].has_colour[slot]) {
                known[slot] = true;
                state->cache[slot] = w->strips[s].colours[slot];
                left -= 1U;
            }
        }
    }
}

static uint32_t list_cached(const writing *w, worker_state *state, const strip *s, token *out) {
    const uint32_t *pixels = w->s->pixels;
    uint32_t *cache = state->cache;
    uint32_t count = 0;
    uint32_t i = s->from;
    for (uint32_t n = 0; n < state->steps.count; ++n) {
        const tab_step step = state->steps.at[n];
        for (const uint32_t end = i + step.literals; i < end; ++i) {
            const uint32_t slot = place_of(pixels[i]);
            const bool is_there = cache[slot] == pixels[i];
            cache[slot] = pixels[i];
            out[count++] = is_there ? (token){slot, IN_CACHE} : (token){pixels[i], 0};
        }
        if (step.length == 0U) {
            continue;
        }
        out[count++] = (token){tab_distance_code(step.distance, w->s->width), step.length};
        const uint32_t end = i + step.length;
        i = (step.distance < step.length) ? end - step.distance : i; /* what comes before is the same again */
        while (i < end) {
            cache[place_of(pixels[i])] = pixels[i];
            i += 1U;
            i += (i < end) ? tab_run_from(w->s->marks.left, i) : 0U;
        }
        i = end;
    }
    return count;
}

static uint32_t list_plainly(const writing *w, const tab_steps *steps, const strip *s, token *out) {
    const tab_image *image = w->image;
    const uint32_t *pixels = w->s->pixels;
    uint32_t count = 0;
    uint32_t i = s->from;
    for (uint32_t n = 0; n < steps->count; ++n) {
        const tab_step step = steps->at[n];
        const uint32_t end = i + step.literals;
        if (image->replace != NULL) {
            for (; i < end; ++i) {
                out[count++] = (token){image->replace(image->context, pixels[i]), 0};
            }
        } else {
            for (; i < end; ++i) {
                out[count++] = (token){pixels[i], 0};
            }
        }
        if (step.length != 0U) {
            out[count++] = (token){tab_distance_code(step.distance, w->s->width), step.length};
            i += step.length;
        }
    }
    return count;
}

static inline void count_traits(uint16_t *n, token t) {
    if (t.length == 0U) {
        n[t.value >> 12U & 15U] += 1U;
        n[16U + (t.value >> 20U & 15U)] += 1U;
        n[32U + (t.value >> 4U & 15U)] += 1U;
    } else if (t.length == IN_CACHE) {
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
    if (state->steps.at == NULL) {
        state->steps.at = malloc(((size_t)w->strips[0].to + 1U) * sizeof *state->steps.at);
        state->memory.recent = calloc(TAB_RECENT, sizeof *state->memory.recent);
    }
    s->tokens = malloc(((size_t)size + 1U) * sizeof *s->tokens);
    if (state->steps.at == NULL || state->memory.recent == NULL || s->tokens == NULL) {
        atomic_store_explicit(&w->has_failed, true, memory_order_relaxed);
        return;
    }
    tab_find(w->s, &state->memory, s->from, s->to, &state->steps);
    if (w->image->has_cache) {
        ready_cache(w, state, index);
        s->count = list_cached(w, state, s, s->tokens);
        state->cached_to = s->to;
    } else {
        s->count = list_plainly(w, &state->steps, s, s->tokens);
    }
    token *less = realloc(s->tokens, ((size_t)s->count + 1U) * sizeof *less);
    s->tokens = (less != NULL) ? less : s->tokens;
    if (w->traits != NULL) {
        place p = place_at(w, s->from);
        for (uint32_t t = 0; t < s->count; ++t) {
            count_traits(w->traits[tile_of(w, p)].of, s->tokens[t]);
            move(w, &p, pixels_of(s->tokens[t]));
        }
    }
}

static inline void count_token(tab_counts *c, token t) {
    if (t.length == 0U) {
        c->green[t.value >> 8U & 255U] += 1U;
        c->red[t.value >> 16U & 255U] += 1U;
        c->blue[t.value & 255U] += 1U;
        c->alpha[t.value >> 24U] += 1U;
    } else if (t.length == IN_CACHE) {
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
        move(w, &p, pixels_of(s->tokens[t]));
    }
}

static inline void write_token(tab_bits *b, const tab_codes *k, token t) {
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
    } else if (t.length == IN_CACHE) {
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
            move(w, &p, pixels_of(s->tokens[t]));
        }
    }
    s->bits = (uint64_t)(b.next - s->bytes) * 8U + b.count;
    memset(b.next + (b.count != 0U), 0, 8);
    free(s->tokens);
    s->tokens = NULL;
}

static bool open_strips(writing *w, tab_pool *pool) {
    const uint32_t width = w->s->width;
    const uint32_t side = 1U << w->tile_bits;
    const uint32_t rows = (STRIP / width / side + 1U) * side;
    w->strip_count = (w->image->height + rows - 1U) / rows;
    w->worker_count = tab_pool_threads(pool);
    w->strips = calloc(w->strip_count, sizeof *w->strips);
    w->workers = calloc(w->worker_count, sizeof *w->workers);
    if (w->strips == NULL || w->workers == NULL) {
        return false;
    }
    for (uint32_t s = 0; s < w->strip_count; ++s) {
        w->strips[s].from = s * rows * width;
        w->strips[s].to = (w->image->height - s * rows < rows) ? w->s->size : (s + 1U) * rows * width;
    }
    if (w->image->has_cache && w->worker_count > 1U && w->strip_count > 1U) {
        uint32_t *colours = malloc((size_t)w->strip_count * CACHED * sizeof *colours);
        bool *has_colour = calloc((size_t)w->strip_count * CACHED, sizeof *has_colour);
        w->strips[0].colours = colours;
        w->strips[0].has_colour = has_colour;
        if (colours == NULL || has_colour == NULL) {
            return false;
        }
        for (uint32_t s = 1; s < w->strip_count; ++s) {
            w->strips[s].colours = colours + (size_t)s * CACHED;
            w->strips[s].has_colour = has_colour + (size_t)s * CACHED;
        }
        tab_pool_run(pool, w->strip_count, colours_task, w);
    }
    return true;
}

static void close_strips(writing *w) {
    for (uint32_t s = 0; w->strips != NULL && s < w->strip_count; ++s) {
        free(w->strips[s].tokens);
        free(w->strips[s].bytes);
    }
    if (w->strips != NULL && w->strip_count > 0U) {
        free(w->strips[0].colours);
        free(w->strips[0].has_colour);
    }
    for (uint32_t i = 0; w->workers != NULL && i < w->worker_count; ++i) {
        free(w->workers[i].memory.recent);
        free(w->workers[i].steps.at);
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

static bool write_strips(writing *w, tab_pool *pool, tab_out *o, uint32_t groups, uint32_t greens) {
    tab_codes *codes = malloc(groups * sizeof *codes);
    if (codes == NULL) {
        return false;
    }
    for (uint32_t g = 0; g < groups; ++g) {
        tab_codes_write(o, &w->workers[0].counts[g], greens, &codes[g]);
    }
    if (o->has_failed) {
        free(codes);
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

/* Codes that suit different parts of the picture, or one set of them. */
static bool write_grouped(writing *w, tab_pool *pool, tab_out *o, uint32_t greens) {
    const uint32_t down = (w->image->height + (1U << w->tile_bits) - 1U) >> w->tile_bits;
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

bool tab_write_picture(tab_pool *pool, tab_out *o, const tab_image *image) {
    writing w = {.image = image, .s = &image->search, .tile_bits = LEAST_TILE_BITS};
    while (w.tile_bits < MOST_TILE_BITS && image->search.size >> (2U * w.tile_bits) > MOST_TILES) {
        w.tile_bits += 1U;
    }
    const uint32_t side = 1U << w.tile_bits;
    w.across = (image->search.width + side - 1U) >> w.tile_bits;
    w.tiles = w.across * ((image->height + side - 1U) >> w.tile_bits);
    const uint32_t greens = image->has_cache ? TAB_GREENS : TAB_FIRST_CACHED;
    w.traits = calloc(w.tiles, sizeof *w.traits);
    bool is_fine = w.traits != NULL && tab_out_reserve(o, 16) && open_strips(&w, pool);
    if (is_fine) {
        tab_bits_put(&o->bits, image->has_cache ? 1U | (uint32_t)TAB_CACHE_BITS << 1U : 0U, image->has_cache ? 5 : 1);
        tab_pool_run(pool, w.strip_count, find_task, &w);
        is_fine = !atomic_load(&w.has_failed) && write_grouped(&w, pool, o, greens);
    }
    close_strips(&w);
    free(w.traits);
    return is_fine;
}

bool tab_write_small(tab_out *o, const uint32_t *pixels, uint32_t width, uint32_t height) {
    tab_pool *pool = tab_pool_open(1);
    const uint32_t words = tab_marks_words(width * height);
    uint64_t *marks = malloc((size_t)words * 2U * sizeof *marks);
    bool is_fine = pool != NULL && marks != NULL && tab_out_reserve(o, 8);
    if (is_fine) {
        const tab_image image = {
            .search =
                {
                    .pixels = pixels,
                    .size = width * height,
                    .width = width,
                    .marks = {.left = marks, .above = marks + words},
                    .literal_bits = 3,
                    .key_pixels = 4,
                },
            .height = height,
        };
        tab_mark(pool, pixels, width, height, image.search.marks);
        writing w = {.image = &image, .s = &image.search, .tile_bits = LEAST_TILE_BITS};
        is_fine = open_strips(&w, pool);
        if (is_fine) {
            tab_bits_put(&o->bits, 0, 1);
            tab_pool_run(pool, w.strip_count, find_task, &w);
            is_fine = !atomic_load(&w.has_failed) && count_all(&w, pool, 1, TAB_FIRST_CACHED) &&
                      write_strips(&w, pool, o, 1, TAB_FIRST_CACHED);
        }
        close_strips(&w);
    }
    free(marks);
    tab_pool_close(pool);
    return is_fine;
}
