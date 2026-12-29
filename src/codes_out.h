#ifndef WT_CODES_OUT_H
#define WT_CODES_OUT_H

#include "codes_in.h"
#include "out.h"
#include "prefix_code.h"

enum {
    WT_CACHE_BITS = 10, /* of the colour cache, where there is one */
    WT_GREENS = WT_FIRST_CACHED + (1 << WT_CACHE_BITS),
};

/* How often each symbol occurs. */
typedef struct wt_counts {
    uint32_t green[WT_GREENS];
    uint32_t red[256], blue[256], alpha[256];
    uint32_t distance[WT_DISTANCE_SYMBOLS];
} wt_counts;

typedef struct wt_codes {
    wt_prefix_code green[WT_GREENS];
    wt_prefix_code red[256], blue[256], alpha[256];
    wt_prefix_code distance[WT_DISTANCE_SYMBOLS];
} wt_codes;

/* Builds the codes for some counts and writes them. The only symbol of a code has a length of 0 then. */
void wt_codes_write(wt_out *o, const wt_counts *c, uint32_t greens, wt_codes *k);

#endif
