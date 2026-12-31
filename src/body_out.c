#include "body_out.h"

#include <stdlib.h>
#include <string.h>

#include "guess.h"
#include "palette.h"
#include "stream_out.h"

enum {
    BAND = 64, /* rows that a thread takes at a time */
    LEAST_GUESSED = 3, /* percent of tiles; fewer do not pay for the extra pass over all pixels when reading */
    NOISY = 20, /* percent of tiles that are guessed */
    /* Two degrees of eagerness to guess; what guesses may cost is weighed by them, and 8 means as much as without. */
    LEAST_EAGER = 8,
    MOST_EAGER = 32,
    PHOTO = 75, /* percent of tiles that are guessed, from which on copies are very rare */
    CLEAR = 90, /* percent of tiles that are best guessed, from which on nothing else is tried */
    CLOSE = 5, /* percent of tiles by which the degrees of eagerness have to differ in a small picture */
};

/* What is done to pixels before they are written. */
typedef enum change {
    AS_THEY_ARE = 0,
    LESS_GREEN, /* green is taken from red and blue */
    INDEXED, /* a pixel is written as its place in the palette */
    PACKED, /* several such places stand in one pixel */
    GUESSED,
} change;

enum {
    CHANGES = GUESSED + 1,
};

typedef struct way {
    change change;
    uint32_t eagerness; /* to guess */
    bool is_open; /* it is possible, and look says what it costs */
    tab_look look;
} way;

enum {
    WAYS = CHANGES + 1, /* guesses with two degrees of eagerness */
};

/* A picture or a sample of one, and what is known about it. */
typedef struct subject {
    const tab_view *v;
    const tab_palette *colours; /* or null when there are too many */
    tab_guesses guesses;
    uint32_t times; /* how many times larger the picture is */
    way ways[WAYS];
    _Atomic bool has_failed;
} subject;

static inline uint32_t less_green(uint32_t p) {
    const uint32_t green = p >> 8U & 255U;
    const uint32_t odd = 0x00FF00FFU;
    return (p & ~odd) | (((p | ~odd) - (green << 16U | green)) & odd);
}

static uint32_t replace_green(const void *context, uint32_t pixel) {
    (void)context;
    return less_green(pixel);
}

typedef struct changing {
    const tab_view *from;
    tab_view *to;
    const tab_palette *colours;
    uint32_t bits; /* how many pixels stand in one, as a power of two */
} changing;

static uint32_t band_end(uint32_t index, uint32_t height) {
    return (height - index * BAND < BAND) ? height : (index + 1U) * BAND;
}

static void green_task(void *context, uint32_t worker, uint32_t index) {
    const changing *c = context;
    (void)worker;
    const size_t end = (size_t)band_end(index, c->from->height) * c->from->width;
    for (size_t i = (size_t)index * BAND * c->from->width; i < end; ++i) {
        c->to->pixels[i] = less_green(c->from->pixels[i]);
    }
}

static void index_task(void *context, uint32_t worker, uint32_t index) {
    const changing *c = context;
    (void)worker;
    for (uint32_t y = index * BAND; y < band_end(index, c->from->height); ++y) {
        tab_palette_row(c->colours, c->bits, c->from->pixels + (size_t)y * c->from->width, c->from->width,
                        c->to->pixels + (size_t)y * c->to->width);
    }
}

/* Writes how a picture is guessed. */
static bool write_guesses(tab_out *o, const tab_guesses *g, uint32_t eagerness) {
    const uint32_t tiles = g->across * g->down;
    const uint32_t crosses = g->cross_across * g->cross_down;
    uint32_t *map = calloc((size_t)((tiles > crosses) ? tiles : crosses) + 4U, sizeof *map);
    if (map == NULL || !tab_out_reserve(o, 8)) {
        free(map);
        return false;
    }
    for (uint32_t t = 0; t < tiles; ++t) {
        map[t] = 0xFF000000U | tab_guess_mode(g, t, eagerness) << 8U;
    }
    tab_bits_put(&o->bits, 1U | (g->bits - 2U) << 3U, 6);
    bool is_fine = tab_write_small(o, map, g->across, g->down) && tab_out_reserve(o, 8);
    if (is_fine) {
        for (uint32_t t = 0; t < crosses; ++t) {
            const tab_cross c = g->cross[t];
            map[t] = 0xFF000000U | (uint32_t)(uint8_t)c.red_to_blue << 16U | (uint32_t)(uint8_t)c.green_to_blue << 8U |
                     (uint8_t)c.green_to_red;
        }
        tab_bits_put(&o->bits, 1U | 1U << 1U | (g->cross_bits - 2U) << 3U, 6);
        is_fine = tab_write_small(o, map, g->cross_across, g->cross_down);
    }
    free(map);
    return is_fine;
}

/* Changes a picture and writes how. to stays empty when the pixels themselves need no change. */
static bool change_picture(tab_pool *pool, tab_out *o, subject *s, const way *w, tab_view *to) {
    const tab_view *v = s->v;
    changing c = {.from = v, .to = to, .colours = s->colours};
    const uint32_t bands = (v->height + BAND - 1U) / BAND;
    *to = (tab_view){0};
    if (!tab_out_reserve(o, 8)) {
        return false;
    }
    switch (w->change) {
    case AS_THEY_ARE:
        return true;
    case LESS_GREEN:
        if (!tab_view_open(to, v->width, v->height)) {
            return false;
        }
        tab_bits_put(&o->bits, 1U | 2U << 1U, 3);
        tab_pool_run(pool, bands, green_task, &c);
        break;
    case INDEXED:
    case PACKED:
        c.bits = (w->change == PACKED) ? tab_palette_pack_bits(s->colours) : 0U;
        if (!tab_palette_write(o, s->colours, w->change == PACKED) ||
            !tab_view_open(to, (v->width + (1U << c.bits) - 1U) >> c.bits, v->height)) {
            return false;
        }
        tab_pool_run(pool, bands, index_task, &c);
        break;
    case GUESSED: {
        tab_guesses g = s->guesses; /* others may guess in another way at the same time */
        const bool is_fine = tab_view_open(to, v->width, v->height) &&
                             tab_guess(pool, v->pixels, v->width, v->height, &g, w->eagerness, to->pixels) &&
                             write_guesses(o, &g, w->eagerness);
        free(g.cross);
        if (!is_fine) {
            return false;
        }
        break;
    }
    }
    return tab_view_mark(to, pool);
}

/* How copies are looked for in a picture that has been changed. */
static tab_search search_in(const tab_view *v, const subject *s, const way *w, const tab_prices *prices) {
    const uint32_t share = (w->change == GUESSED) ? tab_guesses_share(&s->guesses, w->eagerness) : 0U;
    const bool has_palette = w->change == INDEXED || w->change == PACKED;
    return (tab_search){
        .pixels = v->pixels,
        .size = v->size,
        .width = v->width,
        .marks = v->marks,
        .key_pixels = (w->change == GUESSED || has_palette) ? 4 : 2,
        .is_noisy = share >= NOISY,
        .is_photo = share >= PHOTO,
        .is_guessed = w->change == GUESSED,
        .prices = prices,
    };
}

static uint64_t bits_in(const tab_out *o) {
    return (uint64_t)(o->bits.next - o->start) * 8U + o->bits.count;
}

/* Finds out what the ways cost that change nothing about which pixels are the same, with one search for all. */
static bool learn_unchanged(subject *s) {
    const uint32_t count = (s->colours != NULL) ? 3 : 2;
    const uint32_t most_cache = tab_most_cache_bits(s->v->size);
    tab_look looks[3] = {
        [AS_THEY_ARE] = {.most_cache = most_cache},
        [LESS_GREEN] = {.most_cache = most_cache, .replace = replace_green},
        [INDEXED] = {.replace = tab_palette_index, .context = s->colours},
    };
    tab_out o = {0}; /* for the palette */
    tab_prices usual;
    tab_prices_guess(&usual, (s->colours != NULL) ? 8 : 18, 8, 5, 5);
    tab_search search = search_in(s->v, s, &s->ways[(s->colours != NULL) ? INDEXED : LESS_GREEN], &usual);
    search.cache_bits = most_cache;
    const bool is_fine = tab_out_reserve(&o, 8) && tab_learn(&search, s->times, looks, count) &&
                         (s->colours == NULL || tab_palette_write(&o, s->colours, false));
    looks[INDEXED].bits += (double)bits_in(&o);
    free(o.start);
    for (uint32_t k = 0; k < count; ++k) {
        s->ways[k].look = looks[k];
    }
    return is_fine;
}

/* Finds out what a way costs that makes other pixels. */
static bool learn_changed(tab_pool *pool, subject *s, way *w) {
    tab_out o = {0};
    tab_view to = {0};
    bool is_fine = tab_out_reserve(&o, 8) && change_picture(pool, &o, s, w, &to);
    if (is_fine) {
        tab_prices usual;
        w->look = (tab_look){.most_cache = (w->change == GUESSED) ? tab_most_cache_bits(to.size) : 0U};
        if (w->change == GUESSED) {
            tab_prices_guess(&usual, 15, 6, 7, 5);
        } else {
            tab_prices_guess(&usual, 5, 5, 5, 5);
        }
        tab_search search = search_in(&to, s, w, &usual);
        search.has_runs_only = search.is_noisy; /* else copies hide how much the pixels between them have in common */
        search.cache_bits = w->look.most_cache;
        is_fine = tab_learn(&search, s->times, &w->look, 1);
        w->look.bits += (double)bits_in(&o);
    }
    tab_view_close(&to);
    free(o.start);
    return is_fine;
}

static void learn_task(void *context, uint32_t worker, uint32_t index) {
    subject *s = context;
    (void)worker;
    way *w = &s->ways[index];
    if (!w->is_open || w->change == LESS_GREEN || w->change == INDEXED) {
        return; /* AS_THEY_ARE finds out about these two as well */
    }
    tab_pool *pool = tab_pool_open(1);
    if (pool == NULL || !((w->change == AS_THEY_ARE) ? learn_unchanged(s) : learn_changed(pool, s, w))) {
        s->has_failed = true;
    }
    tab_pool_close(pool);
}

/* Finds out what each way costs that may be the best one. */
static bool learn_ways(tab_pool *pool, subject *s) {
    const tab_view *v = s->v;
    if (!tab_guesses_choose(pool, v->pixels, v->width, v->height, v->marks, MOST_EAGER, &s->guesses)) {
        return false;
    }
    for (uint32_t k = 0; k < WAYS; ++k) {
        s->ways[k].change = (k < CHANGES) ? (change)k : GUESSED;
    }
    const uint32_t least = tab_guesses_share(&s->guesses, LEAST_EAGER);
    const uint32_t most = tab_guesses_share(&s->guesses, MOST_EAGER);
    const uint32_t apart = (s->times == 1U) ? CLOSE : 0U;
    const bool is_clear = s->colours == NULL && least >= CLEAR;
    s->ways[AS_THEY_ARE].is_open = !is_clear;
    s->ways[LESS_GREEN].is_open = !is_clear;
    s->ways[INDEXED].is_open = s->colours != NULL;
    s->ways[PACKED].is_open = s->colours != NULL && s->colours->count <= TAB_PACKED_COLOURS;
    s->ways[GUESSED].eagerness = LEAST_EAGER;
    s->ways[GUESSED].is_open = !is_clear && least >= LEAST_GUESSED && least + apart < most;
    s->ways[GUESSED + 1].eagerness = MOST_EAGER;
    s->ways[GUESSED + 1].is_open = most >= LEAST_GUESSED;
    tab_pool_run(pool, WAYS, learn_task, s);
    return !s->has_failed;
}

static bool write_way(tab_pool *pool, tab_out *o, subject *s, const way *w) {
    tab_view to = {0};
    bool is_fine = change_picture(pool, o, s, w, &to) && tab_out_reserve(o, 8);
    if (is_fine) {
        tab_bits_put(&o->bits, 0, 1);
        tab_search search = search_in((to.pixels != NULL) ? &to : s->v, s, w, &w->look.prices);
        search.cache_bits = w->look.cache_bits;
        is_fine = tab_write_picture(pool, o, &search);
    }
    tab_view_close(&to);
    return is_fine;
}

/* Writes a picture in the way that costs least, as far as it or a sample of it says. */
static bool write_best(tab_pool *pool, tab_out *o, subject *s, subject *sample) {
    const bool is_small = sample->v->pixels == NULL;
    subject *seen = is_small ? s : sample;
    if (!learn_ways(pool, seen)) {
        return false;
    }
    const way *best = NULL;
    for (uint32_t k = 0; k < WAYS; ++k) {
        const way *w = &seen->ways[k];
        if (w->is_open && (best == NULL || w->look.bits < best->look.bits)) {
            best = w;
        }
    }
    const tab_view *v = s->v;
    if (!is_small && best->change == GUESSED &&
        !tab_guesses_choose(pool, v->pixels, v->width, v->height, v->marks, best->eagerness, &s->guesses)) {
        return false;
    }
    return write_way(pool, o, s, best);
}

bool tab_write_body(tab_pool *pool, tab_out *o, tab_view *v) {
    tab_palette *colours = calloc(1, sizeof *colours);
    subject *subjects = calloc(2, sizeof *subjects);
    tab_view sample = {0};
    bool is_fine = colours != NULL && subjects != NULL && tab_view_mark(v, pool) && tab_view_sample(v, pool, &sample);
    if (is_fine) {
        const bool has_palette = tab_palette_fill(colours, v->pixels, v->marks, v->size);
        for (uint32_t k = 0; k < 2U; ++k) {
            subjects[k].v = (k == 0U) ? v : &sample;
            subjects[k].colours = has_palette ? colours : NULL;
        }
        subjects[0].times = 1;
        subjects[1].times = (sample.size != 0U) ? v->size / sample.size : 0U;
        is_fine = write_best(pool, o, &subjects[0], &subjects[1]);
        tab_guesses_close(&subjects[0].guesses);
        tab_guesses_close(&subjects[1].guesses);
    }
    tab_view_close(&sample);
    free(subjects);
    free(colours);
    return is_fine;
}
