#ifndef TAB_CODES_OUT_H
#define TAB_CODES_OUT_H

#include "codes_in.h"
#include "out.h"
#include "prefix_code.h"

enum {
    TAB_CACHE_BITS = 10, /* of the colour cache, where there is one */
    TAB_GREENS = TAB_FIRST_CACHED + (1 << TAB_CACHE_BITS),
};

/* How often each symbol occurs. */
typedef struct tab_counts {
    uint32_t green[TAB_GREENS];
    uint32_t red[256], blue[256], alpha[256];
    uint32_t distance[TAB_DISTANCE_SYMBOLS];
} tab_counts;

typedef struct tab_codes {
    tab_prefix_code green[TAB_GREENS];
    tab_prefix_code red[256], blue[256], alpha[256];
    tab_prefix_code distance[TAB_DISTANCE_SYMBOLS];
} tab_codes;

/* Builds the codes for some counts and writes them. The only symbol of a code has a length of 0 then. */
void tab_codes_write(tab_out *o, const tab_counts *c, uint32_t greens, tab_codes *k);

#endif
