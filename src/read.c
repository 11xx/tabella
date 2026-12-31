#include "tabella.h"

#include <stdlib.h>
#include <string.h>

#include "pixels_in.h"
#include "read.h"
#include "restore.h"

enum {
    HEADER = 5, /* bytes at the start of the pixels' chunk */
    MOST_SIDE = TABELLA_MOST_SIDE + 1, /* readers can go one further than writers */
    BAND_PIXELS = 1 << 14, /* that are read before they are restored, while they are still at hand */
    WINDOW = 2 * TAB_FARTHEST, /* coded pixels that are kept of a large picture */
    SPARE = 16, /* pixels behind those of a row */
};

#define USUAL_MEMORY (UINT64_C(256) << 20U)

bool tab_canvas_is_usual(const tab_container *c) {
    return c->width <= MOST_SIDE && c->height <= MOST_SIDE;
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
        info->can_read = info->can_read && !f.coded.is_lossy;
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
        .can_read = !c.still.is_lossy && tab_canvas_is_usual(&c),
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
} reader;

static uint32_t *take_words(reader *r, size_t count) {
    if (count > r->memory / 4U) {
        return NULL;
    }
    uint32_t *words = malloc(count * 4U);
    if (words != NULL) {
        r->memory -= count * 4U;
    }
    return words;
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

static const tab_paint as_coded = {.is_coded = true, .bytes = 4, .red_at = 16, .green_at = 8, .alpha_at = 24};

/* Reads one of the small images that say something about the picture. */
static tab_result read_small(reader *r, uint32_t width, uint32_t height, uint32_t **out) {
    tab_stream s = {.width = width, .height = height, .groups = {.most = r->memory}};
    tab_result result = read_cache_bits(r, &s.cache_bits);
    if (result == TAB_FINE) {
        result = tab_groups_read(&s.groups, &r->in, 1, NULL, 1, s.cache_bits);
    }
    if (result == TAB_FINE) {
        *out = take_words(r, (size_t)width * height);
        result = (*out != NULL) ? TAB_FINE : TAB_FULL;
    }
    if (result == TAB_FINE) {
        memset(r->cache, 0, sizeof r->cache);
        tab_span span = {.next = (uint8_t *)*out, .end = (uint8_t *)(*out + (size_t)width * height)};
        result = tab_read_pixels(&r->in, &s, &as_coded, r->cache, &span, width * height);
    }
    tab_groups_free(&s.groups);
    return result;
}

static uint32_t plus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a & odd) + (b & odd)) & odd) | (((a & ~odd) + (b & ~odd)) & ~odd);
}

static tab_result read_colours(reader *r, tab_change *c, uint32_t *width) {
    const uint32_t count = tab_in_take(&r->in, 8) + 1U;
    uint32_t *deltas = NULL;
    const tab_result result = read_small(r, count, 1, &deltas);
    if (result == TAB_FINE) {
        c->data = calloc(256, sizeof *c->data);
        for (uint32_t i = 0; c->data != NULL && i < count; ++i) {
            c->data[i] = plus(deltas[i], (i != 0U) ? c->data[i - 1U] : 0U);
        }
    }
    free(deltas);
    c->bits = (count <= 2U) ? 3U : (count <= 4U) ? 2U : (count <= 16U) ? 1U : 0U;
    *width = tiles_of(*width, c->bits);
    return (result == TAB_FINE && c->data == NULL) ? TAB_FULL : result;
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
        if (result != TAB_FINE) {
            return result;
        }
        if (kind == TAB_GUESS) {
            all->above = take_words(r, (size_t)*width + 1U);
            if (all->above == NULL) {
                return TAB_FULL;
            }
        }
    }
    return TAB_FINE;
}

/* Gives each group that a tile uses a place, in the order in which they are met. A file may list others as well. */
static uint32_t *place_groups(uint32_t *tiles, uint32_t count, uint32_t *listed, uint32_t *used) {
    for (uint32_t t = 0; t < count; ++t) {
        tiles[t] = tiles[t] >> 8U & 0xFFFFU;
        *listed = (tiles[t] >= *listed) ? tiles[t] + 1U : *listed;
    }
    uint32_t *places = malloc(*listed * sizeof *places);
    if (places == NULL) {
        return NULL;
    }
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
    return places;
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
            places = place_groups(*tiles, across * down, &listed, &used);
            result = (places != NULL) ? TAB_FINE : TAB_FULL;
        }
        s->tiles = (used > 1U) ? *tiles : NULL;
    }
    if (result == TAB_FINE) {
        s->groups.most = r->memory;
        result = tab_groups_read(&s->groups, &r->in, listed, places, used, s->cache_bits);
        r->memory = s->groups.most;
    }
    free(places);
    return result;
}


/*
 * Whether pixels can be stored for good as soon as they are read, so that copies are made among stored ones. A cache
 * needs coded pixels, which have to follow from the stored ones; if alpha is lost, it has to be 255.
 */
static bool is_direct(const reader *r, const tab_stream *s, const tab_target *t) {
    const tab_changes *c = &r->changes;
    if (c->count > 1U || (c->count == 1U && c->at[0].kind != TAB_GREEN &&
                          (c->at[0].kind != TAB_COLOURS || c->at[0].bits != 0U || s->cache_bits != 0U))) {
        return false;
    }
    for (uint32_t i = 0; s->cache_bits != 0U && t->is_opaque && i < s->groups.count; ++i) {
        if (!s->groups.at[i].has_one_alpha) {
            return false;
        }
    }
    return true;
}

static tab_result read_whole(reader *r, const tab_stream *s, const tab_paint *paint, uint8_t *out) {
    const uint32_t size = s->width * s->height;
    tab_span span = {.next = out, .end = out + (size_t)size * paint->bytes};
    return tab_read_pixels(&r->in, s, paint, r->cache, &span, size);
}

static tab_result read_directly(reader *r, const tab_stream *s, const tab_target *t) {
    tab_paint paint = {
        .bytes = t->bytes,
        .adds_green = r->changes.count == 1U,
        .red_at = t->is_blue_first ? 16 : 0,
        .green_at = 8,
        .blue_at = t->is_blue_first ? 0 : 16,
        .alpha_at = t->is_opaque ? 32 : 24,
        .always = t->is_opaque ? 0xFF000000U : 0U,
    };
    uint32_t colours[256];
    if (r->changes.count == 1U && r->changes.at[0].kind == TAB_COLOURS) {
        paint.adds_green = false;
        for (uint32_t i = 0; i < 256U; ++i) {
            colours[i] = tab_paint_of(&paint, r->changes.at[0].data[i]);
        }
        paint.colours = colours;
    }
    const size_t row = (size_t)t->width * t->bytes;
    if (t->stride == row) {
        return read_whole(r, s, &paint, t->pixels);
    }
    if (row * t->height > r->memory) {
        return TAB_FULL;
    }
    uint8_t *whole = malloc(row * t->height);
    if (whole == NULL) {
        return TAB_FULL;
    }
    const tab_result result = read_whole(r, s, &paint, whole);
    for (uint32_t y = 0; result == TAB_FINE && y < t->height; ++y) {
        memcpy(t->pixels + y * t->stride, whole + y * row, row);
    }
    free(whole);
    return result;
}

/* Makes room for more pixels behind those that can still be copied. */
static void slide(tab_span *span, uint32_t *window, const uint32_t **row) {
    const uint32_t *next = (const uint32_t *)(const void *)span->next;
    const uint32_t *from = next - TAB_FARTHEST;
    if (*row < next && *row < from) {
        from = *row;
    }
    const size_t kept = (size_t)(next - from);
    memmove(window, from, kept * sizeof *window);
    *row = window + (*row - from);
    span->next = (uint8_t *)(window + kept);
}

/* Restores rows soon after they are read. Of the coded pixels only those are kept that may still be copied. */
static tab_result read_and_restore(reader *r, const tab_stream *s, const tab_target *t) {
    const size_t size = (size_t)s->width * s->height;
    const uint32_t band = (s->width < BAND_PIXELS) ? BAND_PIXELS / s->width : 1U;
    const size_t step = (size_t)band * s->width + TAB_LONGEST + SPARE;
    const size_t room = (size < WINDOW) ? size : WINDOW;
    uint32_t *window = take_words(r, room);
    uint32_t *row = take_words(r, (size_t)t->width + SPARE);
    tab_result result = (window != NULL && row != NULL) ? TAB_FINE : TAB_FULL;
    tab_span span = {.next = (uint8_t *)window, .end = (uint8_t *)window + room * sizeof *window};
    const uint32_t *coded = window;
    for (uint32_t y = 0; result == TAB_FINE && y < s->height;) {
        const uint32_t end = (s->height - y < band) ? s->height : y + band;
        if (span.done < size && (size_t)(span.end - span.next) / sizeof *window < step && room < size) {
            slide(&span, window, &coded);
        }
        if (span.done < end * s->width) {
            result = tab_read_pixels(&r->in, s, &as_coded, r->cache, &span, end * s->width);
        }
        for (; result == TAB_FINE && y < end; ++y, coded += s->width) {
            memcpy(row, coded, (size_t)s->width * sizeof *row);
            tab_restore_row(&r->changes, y, row);
            tab_store_row(row, t->width, t->bytes, t->is_blue_first, t->is_opaque, t->pixels + y * t->stride);
        }
    }
    free(row);
    free(window);
    return result;
}

static tab_result read_pixels(reader *r, const tab_stream *s, const tab_target *t) {
    const tab_in begin = r->in;
    memset(r->cache, 0, sizeof r->cache);
    if (is_direct(r, s, t)) {
        const tab_result result = read_directly(r, s, t);
        if (result != TAB_UNFIT) {
            return result;
        }
        r->in = begin;
        memset(r->cache, 0, sizeof r->cache);
    }
    return read_and_restore(r, s, t);
}

tabella_status tab_read_coded(const tab_coded *c, const tabella_options *options, const tab_target *t) {
    if (c->is_lossy) {
        return TABELLA_UNSUPPORTED;
    }
    reader *r = malloc(sizeof *r);
    if (r == NULL) {
        return TABELLA_NO_MEMORY;
    }
    const uint64_t usual = USUAL_MEMORY + (uint64_t)c->width * c->height * 16U;
    const size_t memory = (options != NULL) ? options->memory : 0U;
    r->memory = (memory != 0U) ? memory : (usual < SIZE_MAX) ? (size_t)usual : SIZE_MAX;
    r->in = (tab_in){.next = c->pixels.at + HEADER, .end = c->pixels.at + c->pixels.size};
    r->changes = (tab_changes){0};
    tab_stream s = {.width = c->width, .height = c->height};
    uint32_t *tiles = NULL;
    tab_result result = read_changes(r, &s.width, c->height);
    if (result == TAB_FINE) {
        result = read_stream(r, &s, &tiles);
    }
    if (result == TAB_FINE) {
        result = read_pixels(r, &s, t);
    }
    const bool is_over = tab_in_is_over(&r->in);
    tab_groups_free(&s.groups);
    free(tiles);
    for (uint32_t i = 0; i < r->changes.count; ++i) {
        free(r->changes.at[i].data);
    }
    free(r->changes.above);
    free(r);
    switch (result) {
    case TAB_FINE:
        return TABELLA_OK;
    case TAB_FULL:
        return (memory != 0U) ? TABELLA_TOO_LARGE : TABELLA_NO_MEMORY;
    case TAB_BROKEN:
    case TAB_UNFIT:
        break;
    }
    (void)is_over;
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
static tabella_status read_first_frame(tab_container *c, const tabella_options *options, tab_target *t) {
    tab_frame f;
    const tabella_status status = tab_container_next(c, &f);
    if (status != TABELLA_OK || f.coded.pixels.at == NULL) {
        return (status != TABELLA_OK) ? status : TABELLA_DAMAGED;
    }
    if (!tab_canvas_is_usual(c)) {
        return TABELLA_TOO_LARGE;
    }
    uint32_t *nothing = calloc(c->width, sizeof *nothing);
    if (nothing == NULL) {
        return TABELLA_NO_MEMORY;
    }
    for (uint32_t y = 0; y < c->height; ++y) {
        tab_store_row(nothing, c->width, t->bytes, t->is_blue_first, t->is_opaque, t->pixels + y * t->stride);
    }
    free(nothing);
    t->pixels += f.top * t->stride + (size_t)f.left * t->bytes;
    t->width = f.coded.width;
    t->height = f.coded.height;
    return tab_read_coded(&f.coded, options, t);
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
    if (c.is_animation) {
        return read_first_frame(&c, options, &t);
    }
    t.width = c.width;
    t.height = c.height;
    return tab_read_coded(&c.still, options, &t);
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
    if (found.width > MOST_SIDE || found.height > MOST_SIDE) {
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
        return "it is larger than the format or a limit allows";
    case TABELLA_NOT_WEBP:
        return "this is not a WebP file";
    case TABELLA_CUT_OFF:
        return "the file ends too early";
    case TABELLA_DAMAGED:
        return "the file is damaged";
    case TABELLA_UNSUPPORTED:
        return "the file is lossy, which this library does not read";
    }
    return "unknown";
}
