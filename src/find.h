#ifndef WT_FIND_H
#define WT_FIND_H

#include <stdbool.h>
#include <stdint.h>

#include "marks.h"

/* Pixels as they are, then a copy, which is missing when its length is 0. */
typedef struct wt_step {
    uint32_t literals;
    uint32_t length;
    uint32_t distance;
} wt_step;

typedef struct wt_steps {
    wt_step *at; /* room for one more than there are pixels */
    uint32_t count;
} wt_steps;

typedef struct wt_search {
    const uint32_t *pixels; /* and four more that can be read */
    uint32_t size, width;
    wt_marks marks;
    int32_t literal_bits; /* what a pixel costs that is not copied, about */
    uint32_t key_pixels; /* 2 or 4: how many have to be the same */
    bool is_noisy; /* few copies can be found, so that it gives up sooner */
} wt_search;

/* What a thread remembers: where keys were seen last. It serves one search, and is empty at first. */
typedef struct wt_memory {
    uint32_t (*recent)[4]; /* WT_RECENT of them */
    uint32_t end; /* all keys before are in */
} wt_memory;

enum {
    WT_RECENT = 1 << 14,
};

/* Finds copies for the pixels from from up to to. They come from any pixel before, whatever memory began with. */
void wt_find(const wt_search *s, wt_memory *m, uint32_t from, uint32_t to, wt_steps *out);

/* The number that stands for a distance in the file. */
uint32_t wt_distance_code(uint32_t distance, uint32_t width);

typedef struct wt_prefix {
    uint32_t symbol, extra_bits, extra;
} wt_prefix;

/* Splits a length or the number of a distance into a symbol and bits. */
static inline wt_prefix wt_prefix_of(uint32_t value) {
    if (value <= 4U) {
        return (wt_prefix){.symbol = value - 1U};
    }
    const uint32_t v = value - 1U;
    const uint32_t top = 31U - (uint32_t)__builtin_clz(v);
    return (wt_prefix){2U * top + (v >> (top - 1U) & 1U), top - 1U, v & ((1U << (top - 1U)) - 1U)};
}

#endif
