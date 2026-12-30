#ifndef TAB_FIND_H
#define TAB_FIND_H

#include <stdbool.h>
#include <stdint.h>

#include "marks.h"

/* Pixels as they are, then a copy, which is missing when its length is 0. */
typedef struct tab_step {
    uint32_t literals;
    uint32_t length;
    uint32_t distance;
} tab_step;

typedef struct tab_steps {
    tab_step *at; /* room for one more than there are pixels */
    uint32_t count;
} tab_steps;

typedef struct tab_search {
    const uint32_t *pixels; /* and four more that can be read */
    uint32_t size, width;
    tab_marks marks;
    int32_t literal_bits; /* what a pixel costs that is not copied, about */
    uint32_t key_pixels; /* 2 or 4: how many have to be the same */
    bool is_noisy; /* few copies can be found, so that it gives up sooner */
} tab_search;

/* What a thread remembers: where keys were seen last. It serves one search, and is empty at first. */
typedef struct tab_memory {
    uint32_t (*recent)[4]; /* TAB_RECENT of them */
    uint32_t end; /* all keys before are in */
} tab_memory;

enum {
    TAB_RECENT = 1 << 14,
};

/* Finds copies for the pixels from from up to to. They come from any pixel before, whatever memory began with. */
void tab_find(const tab_search *s, tab_memory *m, uint32_t from, uint32_t to, tab_steps *out);

/* The number that stands for a distance in the file. */
uint32_t tab_distance_code(uint32_t distance, uint32_t width);

typedef struct tab_prefix {
    uint32_t symbol, extra_bits, extra;
} tab_prefix;

/* Splits a length or the number of a distance into a symbol and bits. */
static inline tab_prefix tab_prefix_of(uint32_t value) {
    if (value <= 4U) {
        return (tab_prefix){.symbol = value - 1U};
    }
    const uint32_t v = value - 1U;
    const uint32_t top = 31U - (uint32_t)__builtin_clz(v);
    return (tab_prefix){2U * top + (v >> (top - 1U) & 1U), top - 1U, v & ((1U << (top - 1U)) - 1U)};
}

#endif
