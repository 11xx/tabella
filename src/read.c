#include "webptrial.h"

#include <stdlib.h>
#include <string.h>

#include "pixels_in.h"
#include "restore.h"

enum {
    HEADER = 5, /* bytes at the start of the pixels' chunk */
    SIGNATURE = 0x2F,
    BAND = 16, /* rows that are read before they are restored, while they are still at hand */
    SPARE = 16, /* pixels behind those of a row */
};

#define USUAL_MEMORY (UINT64_C(256) << 20U)

typedef struct chunks {
    const uint8_t *pixels; /* the content of the chunk VP8L */
    size_t size; /* what the file has of it */
    bool is_whole;
    bool has_profile;
    bool is_other; /* lossy or moving */
} chunks;

static uint32_t number_at(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8U | (uint32_t)p[2] << 16U | (uint32_t)p[3] << 24U;
}

static webptrial_status find_pixels(const uint8_t *file, size_t size, chunks *out) {
    *out = (chunks){0};
    const size_t head = (size < 12U) ? size : 12U;
    if (memcmp(file, "RIFF", (head < 4U) ? head : 4U) != 0 || (head > 8U && memcmp(file + 8, "WEBP", head - 8U) != 0)) {
        return WEBPTRIAL_NOT_WEBP;
    }
    if (size < 12U) {
        return WEBPTRIAL_CUT_OFF;
    }
    for (size_t at = 12; size - at >= 8U;) {
        const uint8_t *chunk = file + at;
        const uint32_t length = number_at(chunk + 4);
        const size_t there = size - at - 8U;
        if (memcmp(chunk, "VP8L", 4) == 0) {
            out->pixels = chunk + 8;
            out->is_whole = there >= length;
            out->size = out->is_whole ? length : there;
            return WEBPTRIAL_OK;
        }
        if (memcmp(chunk, "VP8 ", 4) == 0 || memcmp(chunk, "ANIM", 4) == 0 || memcmp(chunk, "ANMF", 4) == 0 ||
            memcmp(chunk, "ALPH", 4) == 0) {
            out->is_other = true;
            return WEBPTRIAL_UNSUPPORTED;
        }
        out->has_profile = out->has_profile || memcmp(chunk, "ICCP", 4) == 0;
        const uint64_t step = 8U + (uint64_t)length + (length & 1U);
        if (step > size - at) {
            return WEBPTRIAL_CUT_OFF;
        }
        at += (size_t)step;
    }
    return WEBPTRIAL_CUT_OFF;
}

/* The size of a picture that this library leaves to others, as far as its header is there. */
static bool find_other_size(const uint8_t *file, size_t size, webptrial_info *info) {
    if (size >= 30U && memcmp(file + 12, "VP8X", 4) == 0) {
        info->width = (number_at(file + 24) & 0xFFFFFFU) + 1U;
        info->height = (number_at(file + 26) >> 8U) + 1U;
        info->has_alpha = (file[20] & 0x10U) != 0U;
        return true;
    }
    if (size >= 30U && memcmp(file + 12, "VP8 ", 4) == 0 && file[23] == 0x9DU && file[24] == 1U && file[25] == 0x2AU) {
        info->width = number_at(file + 26) & 0x3FFFU;
        info->height = number_at(file + 26) >> 16U & 0x3FFFU;
        return true;
    }
    return false;
}

webptrial_status webptrial_read_info(const uint8_t *file, size_t size, webptrial_info *info) {
    if (file == NULL || info == NULL) {
        return WEBPTRIAL_BAD_ARGUMENT;
    }
    chunks c;
    const webptrial_status status = find_pixels(file, size, &c);
    webptrial_info found = {.has_profile = c.has_profile};
    if (status == WEBPTRIAL_UNSUPPORTED && find_other_size(file, size, &found)) {
        *info = found;
        return WEBPTRIAL_OK;
    }
    if (status != WEBPTRIAL_OK) {
        return status;
    }
    if (c.size < HEADER) {
        return c.is_whole ? WEBPTRIAL_DAMAGED : WEBPTRIAL_CUT_OFF;
    }
    const uint32_t bits = number_at(c.pixels + 1);
    if (c.pixels[0] != SIGNATURE || bits >> 29U != 0U) {
        return WEBPTRIAL_DAMAGED;
    }
    found.width = (bits & 0x3FFFU) + 1U;
    found.height = (bits >> 14U & 0x3FFFU) + 1U;
    found.has_alpha = (bits >> 28U & 1U) != 0U;
    found.can_read = true;
    *info = found;
    return WEBPTRIAL_OK;
}

typedef struct reader {
    wt_in in;
    size_t memory; /* that may still be taken */
    wt_changes changes;
    uint32_t cache[1 << WT_MOST_CACHE_BITS];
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
static wt_result read_cache_bits(reader *r, uint32_t *bits) {
    *bits = 0;
    if (wt_in_take(&r->in, 1) != 0U) {
        *bits = wt_in_take(&r->in, 4);
        if (*bits == 0U || *bits > WT_MOST_CACHE_BITS) {
            return WT_BROKEN;
        }
    }
    return WT_FINE;
}

/* Reads one of the small images that say something about the picture. */
static wt_result read_small(reader *r, uint32_t width, uint32_t height, uint32_t **out) {
    wt_stream s = {.width = width, .height = height, .groups = {.most = r->memory}};
    wt_result result = read_cache_bits(r, &s.cache_bits);
    if (result == WT_FINE) {
        result = wt_groups_read(&s.groups, &r->in, 1, s.cache_bits, width * height);
    }
    if (result == WT_FINE) {
        *out = take_words(r, (size_t)width * height);
        result = (*out != NULL) ? WT_FINE : WT_FULL;
    }
    if (result == WT_FINE) {
        memset(r->cache, 0, sizeof r->cache);
        uint32_t done = 0;
        result = wt_read_pixels(&r->in, &s, r->cache, &done, width * height, *out);
    }
    wt_groups_free(&s.groups);
    return result;
}

static uint32_t plus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a & odd) + (b & odd)) & odd) | (((a & ~odd) + (b & ~odd)) & ~odd);
}

static wt_result read_colours(reader *r, wt_change *c, uint32_t *width) {
    const uint32_t count = wt_in_take(&r->in, 8) + 1U;
    uint32_t *deltas = NULL;
    const wt_result result = read_small(r, count, 1, &deltas);
    if (result == WT_FINE) {
        c->data = calloc(256, sizeof *c->data);
        for (uint32_t i = 0; c->data != NULL && i < count; ++i) {
            c->data[i] = plus(deltas[i], (i != 0U) ? c->data[i - 1U] : 0U);
        }
    }
    free(deltas);
    c->bits = (count <= 2U) ? 3U : (count <= 4U) ? 2U : (count <= 16U) ? 1U : 0U;
    *width = tiles_of(*width, c->bits);
    return (result == WT_FINE && c->data == NULL) ? WT_FULL : result;
}

static wt_result read_changes(reader *r, uint32_t *width, uint32_t height) {
    wt_changes *all = &r->changes;
    uint32_t seen = 0;
    while (wt_in_take(&r->in, 1) != 0U) {
        const uint32_t kind = wt_in_take(&r->in, 2);
        if ((seen >> kind & 1U) != 0U || wt_in_is_over(&r->in)) {
            return WT_BROKEN;
        }
        seen |= 1U << kind;
        wt_change *c = &all->at[all->count++];
        *c = (wt_change){.kind = (wt_change_kind)kind, .width = *width};
        wt_result result = WT_FINE;
        if (kind == WT_COLOURS) {
            result = read_colours(r, c, width);
        } else if (kind != WT_GREEN) {
            c->bits = wt_in_take(&r->in, 3) + 2U;
            result = read_small(r, tiles_of(*width, c->bits), tiles_of(height, c->bits), &c->data);
        }
        if (result != WT_FINE) {
            return result;
        }
        if (kind == WT_GUESS) {
            all->above = take_words(r, (size_t)*width + 1U);
            if (all->above == NULL) {
                return WT_FULL;
            }
        }
    }
    return WT_FINE;
}

/* How the pixels themselves are coded. */
static wt_result read_stream(reader *r, wt_stream *s, uint32_t **tiles) {
    wt_result result = read_cache_bits(r, &s->cache_bits);
    uint32_t groups = 1;
    if (result == WT_FINE && wt_in_take(&r->in, 1) != 0U) {
        s->tile_bits = wt_in_take(&r->in, 3) + 2U;
        const uint32_t across = tiles_of(s->width, s->tile_bits);
        const uint32_t down = tiles_of(s->height, s->tile_bits);
        result = read_small(r, across, down, tiles);
        for (uint32_t t = 0; result == WT_FINE && t < across * down; ++t) {
            const uint32_t group = (*tiles)[t] >> 8U & 0xFFFFU;
            (*tiles)[t] = group;
            groups = (group >= groups) ? group + 1U : groups;
        }
        s->tiles = (groups > 1U) ? *tiles : NULL;
    }
    if (result == WT_FINE) {
        s->groups.most = r->memory;
        result = wt_groups_read(&s->groups, &r->in, groups, s->cache_bits, s->width * s->height);
    }
    return result;
}

typedef struct target {
    uint8_t *pixels;
    size_t stride;
    uint32_t width, height;
    uint32_t bytes;
    bool is_blue_first;
    bool is_opaque;
} target;

/* Whether no code has another alpha than 255. */
static bool is_solid(const wt_groups *g) {
    for (uint32_t i = 0; i < g->count; ++i) {
        const wt_table t = g->at[i].alpha;
        if (t.mask != 0U || g->entries[t.first] >> 16U != 255U) {
            return false;
        }
    }
    return true;
}

/*
 * Whether each pixel can be stored for good as soon as it is read, so that copies are made among stored ones. A cache
 * needs coded pixels, which have to follow from the stored ones.
 */
static bool is_direct(const reader *r, const wt_stream *s, const target *t) {
    const wt_changes *c = &r->changes;
    if (c->count > 1U || (c->count == 1U && c->at[0].kind != WT_GREEN &&
                          (c->at[0].kind != WT_COLOURS || c->at[0].bits != 0U || s->cache_bits != 0U))) {
        return false;
    }
    return s->cache_bits == 0U || !t->is_opaque || is_solid(&s->groups);
}

static wt_result read_directly(reader *r, const wt_stream *s, const target *t) {
    wt_paint paint = {
        .bytes = t->bytes,
        .adds_green = r->changes.count == 1U,
        .red_at = t->is_blue_first ? 16 : 0,
        .green_at = 8,
        .blue_at = t->is_blue_first ? 0 : 16,
        .alpha_at = t->is_opaque ? 32 : 24,
        .always = t->is_opaque ? 0xFF000000U : 0U,
    };
    memset(r->cache, 0, sizeof r->cache);
    uint32_t colours[256];
    if (r->changes.count == 1U && r->changes.at[0].kind == WT_COLOURS) {
        paint.adds_green = false;
        for (uint32_t i = 0; i < 256U; ++i) {
            colours[i] = wt_paint_of(&paint, r->changes.at[0].data[i]);
        }
        paint.colours = colours;
    }
    const size_t row = (size_t)t->width * t->bytes;
    if (t->stride == row) {
        return wt_read_painted(&r->in, s, &paint, r->cache, t->pixels);
    }
    if (row * t->height > r->memory) {
        return WT_FULL;
    }
    uint8_t *whole = malloc(row * t->height);
    if (whole == NULL) {
        return WT_FULL;
    }
    const wt_result result = wt_read_painted(&r->in, s, &paint, r->cache, whole);
    for (uint32_t y = 0; result == WT_FINE && y < t->height; ++y) {
        memcpy(t->pixels + y * t->stride, whole + y * row, row);
    }
    free(whole);
    return result;
}

static wt_result read_and_restore(reader *r, const wt_stream *s, const target *t) {
    uint32_t *coded = take_words(r, (size_t)s->width * s->height);
    uint32_t *row = take_words(r, (size_t)t->width + SPARE);
    wt_result result = (coded != NULL && row != NULL) ? WT_FINE : WT_FULL;
    memset(r->cache, 0, sizeof r->cache);
    uint32_t done = 0;
    for (uint32_t y = 0; result == WT_FINE && y < s->height;) {
        const uint32_t end = (s->height - y < BAND) ? s->height : y + BAND;
        if (done < end * s->width) {
            result = wt_read_pixels(&r->in, s, r->cache, &done, end * s->width, coded);
        }
        for (; result == WT_FINE && y < end; ++y) {
            memcpy(row, coded + (size_t)y * s->width, (size_t)s->width * sizeof *row);
            wt_restore_row(&r->changes, y, row);
            wt_store_row(row, t->width, t->bytes, t->is_blue_first, t->is_opaque, t->pixels + y * t->stride);
        }
    }
    free(row);
    free(coded);
    return result;
}

static webptrial_status read_picture(const chunks *c, const webptrial_info *info, const webptrial_options *options,
                                     const target *t) {
    reader *r = malloc(sizeof *r);
    if (r == NULL) {
        return WEBPTRIAL_NO_MEMORY;
    }
    const uint64_t usual = USUAL_MEMORY + (uint64_t)info->width * info->height * 16U;
    const size_t memory = (options != NULL) ? options->memory : 0U;
    r->memory = (memory != 0U) ? memory : (usual < SIZE_MAX) ? (size_t)usual : SIZE_MAX;
    r->in = (wt_in){.next = c->pixels + HEADER, .end = c->pixels + c->size};
    r->changes = (wt_changes){0};
    wt_stream s = {.width = info->width, .height = info->height};
    uint32_t *tiles = NULL;
    wt_result result = read_changes(r, &s.width, info->height);
    if (result == WT_FINE) {
        result = read_stream(r, &s, &tiles);
    }
    if (result == WT_FINE) {
        result = is_direct(r, &s, t) ? read_directly(r, &s, t) : read_and_restore(r, &s, t);
    }
    const bool is_over = wt_in_is_over(&r->in);
    wt_groups_free(&s.groups);
    free(tiles);
    for (uint32_t i = 0; i < r->changes.count; ++i) {
        free(r->changes.at[i].data);
    }
    free(r->changes.above);
    free(r);
    switch (result) {
    case WT_FINE:
        return WEBPTRIAL_OK;
    case WT_FULL:
        return (memory != 0U) ? WEBPTRIAL_TOO_LARGE : WEBPTRIAL_NO_MEMORY;
    case WT_BROKEN:
        break;
    }
    (void)is_over;
    return c->is_whole ? WEBPTRIAL_DAMAGED : WEBPTRIAL_CUT_OFF;
}

static bool describe(webptrial_layout layout, target *t) {
    if ((unsigned)layout > WEBPTRIAL_BGR) {
        return false;
    }
    t->bytes = (layout == WEBPTRIAL_RGB || layout == WEBPTRIAL_BGR) ? 3U : 4U;
    t->is_blue_first = layout >= WEBPTRIAL_BGRA;
    t->is_opaque = layout != WEBPTRIAL_RGBA && layout != WEBPTRIAL_BGRA;
    return true;
}

webptrial_status webptrial_read(const uint8_t *file, size_t size, const webptrial_options *options,
                                webptrial_layout layout, uint8_t *pixels, size_t stride) {
    target t = {.pixels = pixels, .stride = stride};
    if (file == NULL || pixels == NULL || !describe(layout, &t)) {
        return WEBPTRIAL_BAD_ARGUMENT;
    }
    webptrial_info info;
    chunks c;
    webptrial_status status = webptrial_read_info(file, size, &info);
    if (status == WEBPTRIAL_OK) {
        status = find_pixels(file, size, &c);
    }
    if (status != WEBPTRIAL_OK) {
        return status;
    }
    t.width = info.width;
    t.height = info.height;
    if (stride < (size_t)t.width * t.bytes) {
        return WEBPTRIAL_BAD_ARGUMENT;
    }
    return read_picture(&c, &info, options, &t);
}

webptrial_status webptrial_read_new(const uint8_t *file, size_t size, const webptrial_options *options,
                                    webptrial_layout layout, uint8_t **pixels, webptrial_info *info) {
    target t = {0};
    if (file == NULL || pixels == NULL || !describe(layout, &t)) {
        return WEBPTRIAL_BAD_ARGUMENT;
    }
    webptrial_info found;
    webptrial_status status = webptrial_read_info(file, size, &found);
    if (status != WEBPTRIAL_OK) {
        return status;
    }
    if (!found.can_read) {
        return WEBPTRIAL_UNSUPPORTED;
    }
    const size_t stride = (size_t)found.width * t.bytes;
    uint8_t *made = malloc(stride * found.height);
    if (made == NULL) {
        return WEBPTRIAL_NO_MEMORY;
    }
    status = webptrial_read(file, size, options, layout, made, stride);
    if (status != WEBPTRIAL_OK) {
        free(made);
        return status;
    }
    *pixels = made;
    if (info != NULL) {
        *info = found;
    }
    return WEBPTRIAL_OK;
}

void webptrial_free(void *memory) {
    free(memory);
}

const char *webptrial_status_text(webptrial_status status) {
    switch (status) {
    case WEBPTRIAL_OK:
        return "it worked";
    case WEBPTRIAL_NO_MEMORY:
        return "there is not enough memory";
    case WEBPTRIAL_BAD_ARGUMENT:
        return "an argument makes no sense";
    case WEBPTRIAL_TOO_LARGE:
        return "it is larger than the format or a limit allows";
    case WEBPTRIAL_NOT_WEBP:
        return "this is not a WebP file";
    case WEBPTRIAL_CUT_OFF:
        return "the file ends too early";
    case WEBPTRIAL_DAMAGED:
        return "the file is damaged";
    case WEBPTRIAL_UNSUPPORTED:
        return "the file is lossy or moves, which this library does not read";
    }
    return "unknown";
}
