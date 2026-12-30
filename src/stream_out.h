#ifndef TAB_STREAM_OUT_H
#define TAB_STREAM_OUT_H

#include "codes_out.h"
#include "find.h"

/* Pixels as they are coded: alpha at the top, then red, green and blue. */
typedef struct tab_image {
    tab_search search;
    uint32_t height;
    /* By what a pixel is replaced when it is written, or null. Copies are found among those in search all the same. */
    uint32_t (*replace)(const void *context, uint32_t pixel);
    const void *context;
    bool has_cache; /* recent colours are kept, and written by their place */
} tab_image;

/* Writes how the picture itself is coded, its codes and its pixels. False without memory. */
bool tab_write_picture(tab_pool *pool, tab_out *o, const tab_image *image);

/* Writes one of the small images that say something about the picture, from pixels with four more behind them. */
bool tab_write_small(tab_out *o, const uint32_t *pixels, uint32_t width, uint32_t height);

#endif
