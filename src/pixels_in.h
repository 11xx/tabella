#ifndef WT_PIXELS_IN_H
#define WT_PIXELS_IN_H

#include "codes_in.h"

/* How the pixels of an image are coded, but for the tiles' groups. */
typedef struct wt_stream {
    uint32_t width, height;
    uint32_t cache_bits; /* 0 for none */
    uint32_t tile_bits;
    const uint32_t *tiles; /* the group of each tile, or null for one group */
    wt_groups groups;
} wt_stream;

/*
 * Reads pixels as they are coded, with alpha at the top, then red, green and blue. *done is how many are there; it stops
 * at the first one of a row behind most, or in the middle of a copy. The cache has 1 << cache_bits entries.
 */
wt_result wt_read_pixels(wt_in *in, const wt_stream *s, uint32_t *cache, uint32_t *done, uint32_t most, uint32_t *out);

/* Colours as they shall stand in memory, for pixels that need nothing else. */
typedef struct wt_paint {
    uint32_t bytes; /* of a pixel, 3 or 4 */
    const uint32_t *colours; /* 256 by the green of a pixel, or null */
    bool adds_green; /* to red and blue, when there are no colours to look up */
    uint8_t red_at, green_at, blue_at, alpha_at; /* shifts; alpha is above all bytes when there is none */
    uint32_t always; /* bits that are always set */
} wt_paint;

/*
 * Reads a whole image into rows that follow without gaps. With a cache there are no colours to look up, and alpha is
 * stored or 255 everywhere. The cache is empty, and has room as above.
 */
wt_result wt_read_painted(wt_in *in, const wt_stream *s, const wt_paint *paint, uint32_t *cache, uint8_t *out);

static inline uint32_t wt_paint_of(const wt_paint *p, uint32_t argb) {
    const uint32_t green = argb >> 8U & 255U;
    if (p->colours != NULL) {
        return p->colours[green];
    }
    const uint32_t more = p->adds_green ? green : 0U;
    const uint32_t red = ((argb >> 16U) + more) & 255U;
    const uint32_t blue = (argb + more) & 255U;
    return (uint32_t)((uint64_t)(argb >> 24U) << p->alpha_at) | red << p->red_at | green << p->green_at |
           blue << p->blue_at | p->always;
}

/* The coded pixel that a stored one came from, without colours to look up. */
static inline uint32_t wt_paint_undo(const wt_paint *p, uint32_t stored) {
    const uint32_t green = stored >> p->green_at & 255U;
    const uint32_t less = p->adds_green ? green : 0U;
    const uint32_t red = ((stored >> p->red_at) - less) & 255U;
    const uint32_t blue = ((stored >> p->blue_at) - less) & 255U;
    return ((stored | p->always) & 0xFF000000U) | red << 16U | green << 8U | blue;
}

#endif
