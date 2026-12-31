#ifndef TAB_FIND_H
#define TAB_FIND_H

#include <stdbool.h>
#include <stdint.h>

#include "marks.h"
#include "prices.h"

typedef struct tab_search {
    const uint32_t *pixels; /* and four more that can be read */
    uint32_t size, width;
    tab_marks marks;
    uint32_t cache_bits; /* of the colour cache, 0 for none */
    uint32_t key_pixels; /* 2 or 4: how many have to be the same */
    bool is_guessed; /* pixels are what guesses left, so that most are near 0 */
    bool is_noisy; /* few copies can be found, so that it gives up sooner */
    bool has_runs_only; /* copies come from the left and from above alone */
    /* By what a pixel is replaced when it is written, or null. */
    uint32_t (*replace)(const void *context, uint32_t pixel);
    const void *context;
    const tab_prices *prices;
} tab_search;

struct tab_node;

/* What is remembered of the pixels before some others: where keys were seen last, and recent colours. */
typedef struct tab_memory {
    uint32_t (*recent)[4]; /* 1 << slot_bits for short keys, and as many for long ones */
    uint32_t slot_bits;
    uint32_t end; /* all before is in */
    uint32_t cache[1 << TAB_CACHE_BITS];
    struct tab_node *nodes; /* room for searching */
} tab_memory;

/* Memory that is empty, for a picture of so many pixels. False without memory; it is to be closed in any case. */
bool tab_memory_open(tab_memory *m, uint32_t size);
void tab_memory_close(tab_memory *m);

/*
 * Finds the cheapest tokens for the pixels from from up to to, about, and returns how many. Memory has to hold all that
 * is before, and holds these pixels as well then. out has room for one token for each pixel.
 */
uint32_t tab_find(const tab_search *s, tab_memory *m, uint32_t from, uint32_t to, tab_token *out);

/* What some pixels alone leave in a memory, so that several threads can prepare one. */
typedef struct tab_trace {
    uint32_t (*recent)[4];
    uint32_t *last; /* for each place in the cache 1 and the pixel that was put there last, or 0 */
} tab_trace;

/* Fills in a trace, whose arrays are full of zeros. recent has as many slots as that of a memory for this picture. */
void tab_trace_pixels(const tab_search *s, tab_trace t, uint32_t from, uint32_t to);
uint32_t tab_slot_bits(uint32_t size);

/* Makes the memory of all pixels before end from the traces of the count parts that they consist of. */
void tab_memory_join(const tab_search *s, tab_memory *m, const tab_trace *traces, uint32_t count, uint32_t end);

#endif
