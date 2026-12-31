#ifndef TAB_STREAM_OUT_H
#define TAB_STREAM_OUT_H

#include "codes_out.h"
#include "find.h"

/* Writes how the pixels in a search are coded, their codes, and them. False without memory. */
bool tab_write_picture(tab_pool *pool, tab_out *o, const tab_search *search);

/* Finds the tokens of all pixels in a search on this thread. The caller frees *memory. Null without memory. */
const tab_token *tab_search_all(const tab_search *search, uint32_t *count, void **memory);

/* Writes one of the small images that say something about the picture, from pixels with four more behind them. */
bool tab_write_small(tab_out *o, const uint32_t *pixels, uint32_t width, uint32_t height);

#endif
