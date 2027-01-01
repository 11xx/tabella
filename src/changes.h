#ifndef TAB_CHANGES_H
#define TAB_CHANGES_H

#include <stdbool.h>

#include "pool.h"
#include "tabella.h"

/* What a frame of an animation has to bring, so that a canvas shows the next picture. */
typedef struct tab_change_box {
    tabella_rectangle box; /* begins at even places; without a width if nothing changes */
    bool has_holes; /* some new pixels are not opaque, so that they cannot be laid over old ones */
} tab_change_box;

/* Compares two pictures of the same size. Pixels lie here as bytes of blue, green, red and alpha on all machines. */
tab_change_box tab_find_changes(tab_pool *pool, const uint32_t *now, const uint32_t *before, uint32_t width,
                                uint32_t height);

/* Whether a pixel is fully transparent and has a colour all the same, which is lost when another is laid over it. */
bool tab_is_hidden(uint32_t pixel);

/*
 * Copies what a box shows, with transparent pixels in place of those that do not change. False where one of these is
 * hidden, so that the part cannot be laid over the picture before.
 */
bool tab_cut_out(const uint32_t *now, const uint32_t *before, uint32_t width, tabella_rectangle box, uint32_t *part);

/* How many pixels equal neither the one to the left nor the one above, which is about what a frame costs. */
uint64_t tab_count_edges(const uint32_t *pixels, uint32_t stride, uint32_t width, uint32_t height);

#endif
