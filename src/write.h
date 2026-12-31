#ifndef TAB_WRITE_H
#define TAB_WRITE_H

#include "out.h"
#include "pool.h"
#include "tabella.h"

/* Whether a picture can be written. */
tabella_status tab_picture_check(const tabella_picture *picture);

/* A pool for pictures of so many pixels. Null without memory. */
tab_pool *tab_write_pool(const tabella_options *options, uint32_t pixels);

/* Adds the content of the chunk VP8L, up to a whole byte. Returns whether any pixel has another alpha than 255. */
bool tab_write_pixels(tab_pool *pool, const tabella_picture *picture, tab_out *o);

/* Copies pixels with alpha at the top, then red, green and blue. Returns all of them joined with and. */
uint32_t tab_take_pixels(tab_pool *pool, const tabella_picture *picture, uint32_t *to);

#endif
