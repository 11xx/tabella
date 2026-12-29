#ifndef WT_STREAM_OUT_H
#define WT_STREAM_OUT_H

#include "codes_out.h"
#include "find.h"

/* Pixels as they are coded: alpha at the top, then red, green and blue. */
typedef struct wt_image {
    wt_search search;
    uint32_t height;
    /* By what a pixel is replaced when it is written, or null. Copies are found among those in search all the same. */
    uint32_t (*replace)(const void *context, uint32_t pixel);
    const void *context;
    bool has_cache; /* recent colours are kept, and written by their place */
} wt_image;

/* Writes how the picture itself is coded, its codes and its pixels. False without memory. */
bool wt_write_picture(wt_pool *pool, wt_out *o, const wt_image *image);

/* Writes one of the small images that say something about the picture, from pixels with four more behind them. */
bool wt_write_small(wt_out *o, const uint32_t *pixels, uint32_t width, uint32_t height);

#endif
