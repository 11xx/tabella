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
    uint32_t (*recent)[4]; /* half of them for short keys, half for long ones */
    uint32_t *cache;
} tab_memory;

/* Opens count empty memories for a picture of so many pixels. The first one has the room of all. False without room. */
bool tab_memories_open(tab_memory *m, uint32_t count, uint32_t size);
void tab_memories_close(tab_memory *m);

/* Puts pixels into an empty memory, but instead of colours the cache gets 1 and the pixels that they are of. */
void tab_memory_trace(const tab_search *s, const tab_memory *m, uint32_t from, uint32_t to);

/*
 * Adds to each memory but the first what the one before it has, where each was filled by tab_memory_trace with the
 * pixels behind those of the one before. This is one of some parts of that work, which threads can do at one time.
 */
void tab_memories_join(const tab_search *s, const tab_memory *m, uint32_t count, uint32_t part, uint32_t parts);

/* Gives the cache its colours after that. */
void tab_memory_begin(const tab_search *s, const tab_memory *m);

/* Room that a search works in, for free, or null. */
struct tab_node *tab_nodes_open(void);

/*
 * Finds the cheapest tokens for the pixels from from up to to, about, and returns how many. Memory has to hold all that
 * is before, and holds these pixels as well then. out has room for one token for each pixel.
 */
uint32_t tab_find(const tab_search *s, const tab_memory *m, struct tab_node *nodes, uint32_t from, uint32_t to,
                  tab_token *out);

#endif
