#ifndef TAB_PRICES_H
#define TAB_PRICES_H

#include <stdbool.h>
#include <stdint.h>

#include "codes_out.h"
#include "marks.h"

/* A symbol of the stream. */
typedef struct tab_token {
    uint32_t value; /* a pixel, a place in the cache, or the code of a distance */
    uint32_t length; /* 0 for a pixel, TAB_IN_CACHE, or the length of a copy */
} tab_token;

#define TAB_IN_CACHE UINT32_MAX

enum {
    TAB_BIT = 16, /* the unit of prices */
};

/* What symbols cost. Lengths and distances have the bits with them that follow their symbols. */
typedef struct tab_prices {
    uint16_t green[TAB_GREENS]; /* and the cache */
    uint16_t red[256], blue[256], alpha[256];
    uint16_t length[TAB_LENGTH_SYMBOLS];
    uint16_t distance[TAB_DISTANCE_SYMBOLS];
} tab_prices;

/* Prices for symbols of these bits, about. */
void tab_prices_guess(tab_prices *p, uint32_t pixel, uint32_t cached, uint32_t length, uint32_t distance);

/* A way to write pixels that leaves equal ones equal, and what is learned about it. */
typedef struct tab_look {
    uint32_t (*replace)(const void *context, uint32_t pixel); /* null leaves pixels as they are */
    const void *context;
    uint32_t least_saved; /* a cache is to save one part in so many, or 0 when any saving will do */
    uint32_t most_cache; /* the largest colour cache that may be chosen, in bits; 0 for none */
    uint32_t cache_bits; /* of the size that makes pixels cost least */
    tab_prices prices;
    double bits; /* that all of it takes, about */
} tab_look;

/* The largest cache that may be worth it for so many pixels. */
uint32_t tab_most_cache_bits(uint32_t size);

/*
 * Learns from the tokens of all pixels, which are so many times fewer than those that this is for. False without
 * memory.
 */
bool tab_look_learn(tab_look *look, const uint32_t *pixels, uint32_t size, tab_marks marks, const tab_token *tokens,
                    uint32_t count, uint32_t times);

/* Whether the pixels among the tokens take fewer bits when green is taken from red and blue. */
bool tab_is_green_shared(const uint32_t *pixels, const tab_token *tokens, uint32_t count);

static inline uint32_t tab_place_of(uint32_t pixel, uint32_t cache_bits) {
    return pixel * 0x1e35a7bdU >> (32U - cache_bits);
}

static inline uint32_t tab_pixels_of(tab_token t) {
    return (t.length == 0U || t.length == TAB_IN_CACHE) ? 1U : t.length;
}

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
