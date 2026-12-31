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
    bool is_photo; /* and nearly none */
    bool has_runs_only; /* copies come from the left and from above alone */
    const tab_prices *prices;
} tab_search;

/* What is remembered of the pixels before some others: where keys were seen last, and recent colours. */
typedef struct tab_memory {
    uint32_t (*recent)[4]; /* half of them for short keys, half for long ones, which noisy pictures have not */
    uint32_t *cache;
} tab_memory;

/* How many bytes a memory takes, and one in room of that size, as it is or emptied. */
size_t tab_memory_bytes(const tab_search *s);
tab_memory tab_memory_in(void *room);
tab_memory tab_memory_empty(const tab_search *s, void *room);

/* Puts pixels into an empty memory, but instead of colours the cache gets 1 and the pixels that they are of. */
void tab_memory_trace(const tab_search *s, tab_memory m, uint32_t from, uint32_t to);

/*
 * Adds to a memory what the one before it has, where each was filled by tab_memory_trace, this one with pixels that
 * follow on those of the other. This is one of some parts of that work, which threads can do at one time.
 */
void tab_memory_join(const tab_search *s, tab_memory m, tab_memory before, uint32_t part, uint32_t parts);

/* Gives the cache its colours after that. */
void tab_memory_begin(const tab_search *s, tab_memory m);

struct tab_node;

/* Bytes of room that a search works in. */
size_t tab_nodes_bytes(void);

/*
 * Finds the cheapest tokens for the pixels from from up to to, about, and returns how many. Memory has to hold all that
 * is before, and holds these pixels as well then. out has room for one token for each pixel.
 */
uint32_t tab_find(const tab_search *s, tab_memory m, struct tab_node *nodes, uint32_t from, uint32_t to,
                  tab_token *out);

#endif
