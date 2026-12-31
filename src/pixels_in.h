#ifndef TAB_PIXELS_IN_H
#define TAB_PIXELS_IN_H

#include "codes_in.h"

/* How the pixels of an image are coded, but for the tiles' groups. */
typedef struct tab_stream {
    uint32_t width, height;
    uint32_t cache_bits; /* 0 for none */
    uint32_t tile_bits;
    const uint32_t *tiles; /* the group of each tile, or null for one group */
    tab_groups groups;
} tab_stream;

/* Pixels as they shall stand in memory. */
typedef struct tab_paint {
    bool is_coded; /* as they are coded, with alpha at the top, then red, green and blue: the rest says the same */
    uint32_t bytes; /* of a pixel, 3 or 4 */
    const uint32_t *colours; /* 256 by the green of a pixel, or null */
    bool adds_green; /* to red and blue, when there are no colours to look up */
    uint8_t red_at, green_at, blue_at, alpha_at; /* shifts; alpha is above all bytes when there is none */
    uint32_t always; /* bits that are always set */
} tab_paint;

/* Where pixels go, which follow without gaps. All those that may be copied are still there. */
typedef struct tab_span {
    uint8_t *next;
    const uint8_t *end; /* of the memory, which has room for a copy that goes on behind the last pixel asked for */
    uint32_t done; /* pixels of the picture before next */
} tab_span;

enum {
    TAB_FARTHEST = 1 << 20, /* pixels that a copy may look back */
    TAB_LONGEST = 4096,
};

/*
 * Reads until most pixels are done, or some more in the middle of a copy. The cache is empty at first and has
 * 1 << cache_bits entries; then there are no colours to look up. When alpha is not stored, a pixel with another one
 * than 255 is unfit, as the cache would need it.
 */
tab_result tab_read_pixels(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache, tab_span *span,
                           uint32_t most);

static inline uint32_t tab_paint_of(const tab_paint *p, uint32_t argb) {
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
static inline uint32_t tab_paint_undo(const tab_paint *p, uint32_t stored) {
    const uint32_t green = stored >> p->green_at & 255U;
    const uint32_t less = p->adds_green ? green : 0U;
    const uint32_t red = ((stored >> p->red_at) - less) & 255U;
    const uint32_t blue = ((stored >> p->blue_at) - less) & 255U;
    return ((stored | p->always) & 0xFF000000U) | red << 16U | green << 8U | blue;
}

#endif
