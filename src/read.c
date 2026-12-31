#include "tabella.h"

#include <stdlib.h>
#include <string.h>

#include "lossy_read.h"
#include "read.h"
#include "rows_in.h"

enum {
    HEADER = 5, /* bytes at the start of the pixels' chunk */
};

#define USUAL_MEMORY (UINT64_C(256) << 20U)
#define USUAL_PIXEL UINT64_C(16)

bool tab_canvas_is_usual(const tab_container *c) {
    return c->width <= TABELLA_MOST_SIDE_READ && c->height <= TABELLA_MOST_SIDE_READ;
}

size_t tab_memory_limit(const tabella_options *options, const tab_container *c, uint32_t more) {
    if (options != NULL && options->memory != 0U) {
        return options->memory;
    }
    const uint64_t usual = USUAL_MEMORY + (uint64_t)c->width * c->height * (USUAL_PIXEL + more);
    return (usual < SIZE_MAX) ? (size_t)usual : SIZE_MAX;
}

/* Fills in what an animation says about its frames, as far as the file goes. */
static void look_at_frames(tab_container *c, tabella_info *info) {
    info->is_animation = true;
    info->loops = c->loops;
    for (uint32_t i = 0; i < 4U; ++i) {
        info->background[i] = (uint8_t)(c->background >> ((i < 3U) ? 16U - 8U * i : 24U));
    }
    tab_frame f;
    info->frames = 0;
    while (tab_container_next(c, &f) == TABELLA_OK && f.coded.pixels.at != NULL) {
        info->frames += 1U;
        info->is_lossy = info->is_lossy || f.coded.is_lossy;
    }
}

tabella_status tabella_read_info(const uint8_t *file, size_t size, tabella_info *info) {
    if (file == NULL || info == NULL) {
        return TABELLA_BAD_ARGUMENT;
    }
    tab_container c;
    const tabella_status status = tab_container_open(file, size, &c);
    if (status != TABELLA_OK) {
        return status;
    }
    *info = (tabella_info){
        .width = c.width,
        .height = c.height,
        .has_alpha = c.has_alpha,
        .has_profile = c.profile.size != 0U,
        .is_lossy = c.still.is_lossy,
        .can_read = tab_canvas_is_usual(&c),
        .frames = 1,
    };
    if (c.is_animation) {
        look_at_frames(&c, info);
    }
    return TABELLA_OK;
}

typedef struct reader {
    tab_in in;
    size_t memory; /* that may still be taken */
    tab_changes changes;
    uint32_t cache[1 << TAB_MOST_CACHE_BITS];
    uint8_t tail[TAB_TAIL];
} reader;

static tab_result take_words(reader *r, size_t count, uint32_t **words) {
    if (count > r->memory / 4U) {
        return TAB_FULL;
    }
    *words = malloc(count * 4U);
    if (*words == NULL) {
        return TAB_NO_MEMORY;
    }
    r->memory -= count * 4U;
    return TAB_FINE;
}

static uint32_t tiles_of(uint32_t side, uint32_t bits) {
    return (side + (1U << bits) - 1U) >> bits;
}

/* The bits of the colour cache, 0 for none. */
static tab_result read_cache_bits(reader *r, uint32_t *bits) {
    *bits = 0;
    if (tab_in_take(&r->in, 1) != 0U) {
        *bits = tab_in_take(&r->in, 4);
        if (*bits == 0U || *bits > TAB_MOST_CACHE_BITS) {
            return TAB_BROKEN;
        }
    }
    return TAB_FINE;
}

/* Reads one of the small images that say something about the picture. Its codes take memory only until it is done. */
static tab_result read_small(reader *r, uint32_t width, uint32_t height, uint32_t **out) {
    tab_stream s = {.width = width, .height = height, .groups = {.most = r->memory}};
    tab_result result = read_cache_bits(r, &s.cache_bits);
    if (result == TAB_FINE) {
        result = tab_groups_read(&s.groups, &r->in, 1, NULL, 1, s.cache_bits);
    }
    const size_t lent = r->memory - s.groups.most;
    r->memory -= lent;
    if (result == TAB_FINE) {
        result = take_words(r, (size_t)width * height, out);
    }
    if (result == TAB_FINE) {
        memset(r->cache, 0, sizeof r->cache);
        tab_span span = {.next = (uint8_t *)*out, .end = (uint8_t *)(*out + (size_t)width * height)};
        result = tab_read_pixels(&r->in, &s, &tab_as_coded, r->cache, &span, width * height);
    }
    tab_groups_free(&s.groups);
    r->memory += lent;
    return result;
}

static uint32_t plus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a & odd) + (b & odd)) & odd) | (((a & ~odd) + (b & ~odd)) & ~odd);
}

static tab_result read_colours(reader *r, tab_change *c, uint32_t *width) {
    const uint32_t count = tab_in_take(&r->in, 8) + 1U;
    uint32_t *deltas = NULL;
    tab_result result = read_small(r, count, 1, &deltas);
    if (result == TAB_FINE) {
        result = take_words(r, 256, &c->data);
    }
    for (uint32_t i = 0; result == TAB_FINE && i < 256U; ++i) {
        c->data[i] = (i < count) ? plus(deltas[i], (i != 0U) ? c->data[i - 1U] : 0U) : 0U;
    }
    free(deltas);
    c->bits = (count <= 2U) ? 3U : (count <= 4U) ? 2U : (count <= 16U) ? 1U : 0U;
    *width = tiles_of(*width, c->bits);
    return result;
}

static tab_result read_changes(reader *r, uint32_t *width, uint32_t height) {
    tab_changes *all = &r->changes;
    uint32_t seen = 0;
    while (tab_in_take(&r->in, 1) != 0U) {
        const uint32_t kind = tab_in_take(&r->in, 2);
        if ((seen >> kind & 1U) != 0U || tab_in_is_over(&r->in)) {
            return TAB_BROKEN;
        }
        seen |= 1U << kind;
        tab_change *c = &all->at[all->count++];
        *c = (tab_change){.kind = (tab_change_kind)kind, .width = *width};
        tab_result result = TAB_FINE;
        if (kind == TAB_COLOURS) {
            result = read_colours(r, c, width);
        } else if (kind != TAB_GREEN) {
            c->bits = tab_in_take(&r->in, 3) + 2U;
            result = read_small(r, tiles_of(*width, c->bits), tiles_of(height, c->bits), &c->data);
        }
        if (result == TAB_FINE && kind == TAB_GUESS) {
            result = take_words(r, (size_t)*width + 1U, &all->above);
        }
        if (result != TAB_FINE) {
            return result;
        }
    }
    return TAB_FINE;
}

/* Gives each group that a tile uses a place, in the order in which they are met. A file may list others as well. */
static tab_result place_groups(reader *r, uint32_t *tiles, uint32_t count, uint32_t *listed, uint32_t *used,
                               uint32_t **out) {
    for (uint32_t t = 0; t < count; ++t) {
        tiles[t] = tiles[t] >> 8U & 0xFFFFU;
        *listed = (tiles[t] >= *listed) ? tiles[t] + 1U : *listed;
    }
    const tab_result result = take_words(r, *listed, out);
    if (result != TAB_FINE) {
        return result;
    }
    uint32_t *places = *out;
    for (uint32_t g = 0; g < *listed; ++g) {
        places[g] = UINT32_MAX;
    }
    *used = 0;
    for (uint32_t t = 0; t < count; ++t) {
        uint32_t *place = &places[tiles[t]];
        if (*place == UINT32_MAX) {
            *place = (*used)++;
        }
        tiles[t] = *place;
    }
    return TAB_FINE;
}

/* How the pixels themselves are coded. */
static tab_result read_stream(reader *r, tab_stream *s, uint32_t **tiles) {
    tab_result result = read_cache_bits(r, &s->cache_bits);
    uint32_t listed = 1;
    uint32_t used = 1;
    uint32_t *places = NULL;
    if (result == TAB_FINE && tab_in_take(&r->in, 1) != 0U) {
        s->tile_bits = tab_in_take(&r->in, 3) + 2U;
        const uint32_t across = tiles_of(s->width, s->tile_bits);
        const uint32_t down = tiles_of(s->height, s->tile_bits);
        result = read_small(r, across, down, tiles);
        if (result == TAB_FINE) {
            result = place_groups(r, *tiles, across * down, &listed, &used, &places);
        }
        s->tiles = (used > 1U) ? *tiles : NULL;
    }
    if (result == TAB_FINE) {
        s->groups.most = r->memory;
        result = tab_groups_read(&s->groups, &r->in, listed, places, used, s->cache_bits);
        r->memory = s->groups.most;
    }
    r->memory += (places != NULL) ? listed * sizeof *places : 0U;
    free(places);
    return result;
}

/* Reads all behind the header of a lossless picture. */
static tab_result read_lossless(const uint8_t *data, size_t size, uint32_t threads, size_t memory,
                                const tab_target *t) {
    if (memory < sizeof(reader)) {
        return TAB_FULL;
    }
    reader *r = malloc(sizeof *r);
    if (r == NULL) {
        return TAB_NO_MEMORY;
    }
    r->memory = memory - sizeof *r;
    r->in = (tab_in){.next = data, .end = data + size, .tail = r->tail};
    r->changes = (tab_changes){0};
    tab_stream s = {.width = t->width, .height = t->height};
    uint32_t *tiles = NULL;
    tab_result result = read_changes(r, &s.width, t->height);
    if (result == TAB_FINE) {
        result = read_stream(r, &s, &tiles);
    }
    if (result == TAB_FINE) {
        tab_rows rows = {
            .in = r->in,
            .stream = &s,
            .changes = &r->changes,
            .target = t,
            .cache = r->cache,
            .memory = r->memory,
            .threads = threads,
        };
        result = tab_read_rows(&rows);
    }
    tab_groups_free(&s.groups);
    free(tiles);
    for (uint32_t i = 0; i < r->changes.count; ++i) {
        free(r->changes.at[i].data);
    }
    free(r->changes.above);
    free(r);
    return result;
}

tab_result tab_read_greens(const uint8_t *data, size_t size, uint32_t width, uint32_t height, size_t memory,
                           uint8_t *out) {
    const tab_target t = {.pixels = out, .stride = width, .width = width, .height = height, .bytes = 1};
    return read_lossless(data, size, 1, memory, &t);
}

tabella_status tab_read_coded(const tab_coded *c, uint32_t threads, size_t memory, const tab_target *t) {
    if (c->is_lossy && !c->is_whole) {
        return TABELLA_CUT_OFF;
    }
    const tab_result result = c->is_lossy ? tab_lossy_read(c, t, threads, memory)
                                          : read_lossless(c->pixels.at + HEADER, c->pixels.size - HEADER,
                                                          (threads != 0U) ? threads : 2U, memory, t);
    switch (result) {
    case TAB_FINE:
        return TABELLA_OK;
    case TAB_FULL:
        return TABELLA_TOO_LARGE;
    case TAB_NO_MEMORY:
        return TABELLA_NO_MEMORY;
    case TAB_BROKEN:
    case TAB_UNFIT:
        break;
    }
    return c->is_whole ? TABELLA_DAMAGED : TABELLA_CUT_OFF;
}

bool tab_target_describe(tabella_layout layout, tab_target *t) {
    if ((unsigned)layout > TABELLA_BGR) {
        return false;
    }
    t->bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    t->is_blue_first = layout >= TABELLA_BGRA;
    t->is_opaque = layout != TABELLA_RGBA && layout != TABELLA_BGRA;
    return true;
}

/* What an animation shows first: its first frame, and nothing around it. */
static tabella_status read_first_frame(tab_container *c, uint32_t threads, size_t memory, tab_target *t) {
    tab_frame f;
    const tabella_status status = tab_container_next(c, &f);
    if (status != TABELLA_OK || f.coded.pixels.at == NULL) {
        return (status != TABELLA_OK) ? status : TABELLA_DAMAGED;
    }
    if (!tab_canvas_is_usual(c)) {
        return TABELLA_TOO_LARGE;
    }
    static const uint32_t nothing[256];
    for (uint32_t y = 0; y < c->height; ++y) {
        for (uint32_t x = 0; x < c->width; x += 256U) {
            tab_store_row(nothing, (c->width - x < 256U) ? c->width - x : 256U, t->bytes, t->is_blue_first,
                          t->is_opaque, t->pixels + y * t->stride + (size_t)x * t->bytes);
        }
    }
    t->pixels += f.top * t->stride + (size_t)f.left * t->bytes;
    t->width = f.coded.width;
    t->height = f.coded.height;
    return tab_read_coded(&f.coded, threads, memory, t);
}

tabella_status tabella_read(const uint8_t *file, size_t size, const tabella_options *options, tabella_layout layout,
                            uint8_t *pixels, size_t stride) {
    tab_target t = {.pixels = pixels, .stride = stride};
    if (file == NULL || pixels == NULL || !tab_target_describe(layout, &t)) {
        return TABELLA_BAD_ARGUMENT;
    }
    tab_container c;
    const tabella_status status = tab_container_open(file, size, &c);
    if (status != TABELLA_OK) {
        return status;
    }
    if (stride < (size_t)c.width * t.bytes) {
        return TABELLA_BAD_ARGUMENT;
    }
    const uint32_t threads = (options != NULL) ? options->threads : 0U;
    const size_t memory = tab_memory_limit(options, &c, 0);
    if (c.is_animation) {
        return read_first_frame(&c, threads, memory, &t);
    }
    t.width = c.width;
    t.height = c.height;
    return tab_read_coded(&c.still, threads, memory, &t);
}

tabella_status tabella_read_new(const uint8_t *file, size_t size, const tabella_options *options, tabella_layout layout,
                                uint8_t **pixels, tabella_info *info) {
    tab_target t = {0};
    if (file == NULL || pixels == NULL || !tab_target_describe(layout, &t)) {
        return TABELLA_BAD_ARGUMENT;
    }
    tabella_info found;
    tabella_status status = tabella_read_info(file, size, &found);
    if (status != TABELLA_OK) {
        return status;
    }
    if (found.width > TABELLA_MOST_SIDE_READ || found.height > TABELLA_MOST_SIDE_READ) {
        return TABELLA_TOO_LARGE;
    }
    const size_t stride = (size_t)found.width * t.bytes;
    uint8_t *made = malloc(stride * found.height);
    if (made == NULL) {
        return TABELLA_NO_MEMORY;
    }
    status = tabella_read(file, size, options, layout, made, stride);
    if (status != TABELLA_OK) {
        free(made);
        return status;
    }
    *pixels = made;
    if (info != NULL) {
        *info = found;
    }
    return TABELLA_OK;
}

void tabella_free(void *memory) {
    free(memory);
}

const char *tabella_status_text(tabella_status status) {
    switch (status) {
    case TABELLA_OK:
        return "it worked";
    case TABELLA_NO_MEMORY:
        return "there is not enough memory";
    case TABELLA_BAD_ARGUMENT:
        return "an argument makes no sense";
    case TABELLA_TOO_LARGE:
        return "it is larger than the format, the library or a limit of memory allows";
    case TABELLA_NOT_WEBP:
        return "this is not a WebP file";
    case TABELLA_CUT_OFF:
        return "the file ends too early";
    case TABELLA_DAMAGED:
        return "the file is damaged";
    }
    return "unknown";
}
