#ifndef WT_CODES_IN_H
#define WT_CODES_IN_H

#include <stdbool.h>
#include <stdint.h>

#include "bits_in.h"

enum {
    WT_LENGTH_SYMBOLS = 24,
    WT_DISTANCE_SYMBOLS = 40,
    WT_FIRST_LENGTH = 256,
    WT_FIRST_CACHED = WT_FIRST_LENGTH + WT_LENGTH_SYMBOLS,
    WT_MOST_CACHE_BITS = 11,
    WT_PAIR_BITS = 11,
};

typedef enum wt_result {
    WT_FINE = 0,
    WT_BROKEN,
    WT_FULL, /* memory ran out, or reached the limit */
} wt_result;

/*
 * A table for one code. An entry has the bits to drop at the bottom, then those that look further in another part of the
 * table, or 0, and above them the symbol or where that part begins.
 */
typedef struct wt_table {
    uint32_t first; /* among the entries of all tables */
    uint32_t mask;
    uint32_t root;
} wt_table;

/* The five codes that a group of tiles shares. */
typedef struct wt_group {
    wt_table green, red, blue, alpha, distance;
    bool is_green_only; /* red, blue and alpha are always those of rest */
    uint32_t rest;
    /*
     * Red and blue at once by the bits that begin them, or null: both as they stand in a pixel, and at the bottom of
     * green how many bits to drop, or 0 when the table does not look that far. Alpha comes from rest then.
     */
    uint32_t *pairs;
} wt_group;

typedef struct wt_groups {
    wt_group *at;
    uint32_t count;
    uint32_t *entries;
    uint32_t used, room;
    size_t most; /* bytes */
} wt_groups;

/* Reads the codes of count groups for so many pixels. The caller frees them in any case. */
wt_result wt_groups_read(wt_groups *g, wt_in *in, uint32_t count, uint32_t cache_bits, uint32_t pixels);
void wt_groups_free(wt_groups *g);

/* Takes a symbol of up to 15 bits, which have to be there. */
static inline uint32_t wt_take_symbol(wt_in *in, const uint32_t *entries, wt_table t) {
    const uint32_t *table = entries + t.first;
    uint32_t e = table[in->held & t.mask];
    const uint32_t deeper = e >> 8U & 255U;
    if (__builtin_expect(deeper != 0U, 0)) {
        e = table[(e >> 16U) + (uint32_t)(in->held >> t.root & ((1U << deeper) - 1U))];
    }
    wt_in_drop(in, e & 255U);
    return e >> 16U;
}

#endif
