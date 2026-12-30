#ifndef TAB_CODES_IN_H
#define TAB_CODES_IN_H

#include <stdbool.h>
#include <stdint.h>

#include "bits_in.h"

enum {
    TAB_LENGTH_SYMBOLS = 24,
    TAB_DISTANCE_SYMBOLS = 40,
    TAB_FIRST_LENGTH = 256,
    TAB_FIRST_CACHED = TAB_FIRST_LENGTH + TAB_LENGTH_SYMBOLS,
    TAB_MOST_CACHE_BITS = 11,
    TAB_PAIR_BITS = 11,
};

typedef enum tab_result {
    TAB_FINE = 0,
    TAB_BROKEN,
    TAB_FULL, /* memory ran out, or reached the limit */
} tab_result;

/*
 * A table for one code. An entry has the bits to drop at the bottom, then those that look further in another part of the
 * table, or 0, and above them the symbol or where that part begins.
 */
typedef struct tab_table {
    uint32_t first; /* among the entries of all tables */
    uint32_t mask;
    uint32_t root;
} tab_table;

/* The five codes that a group of tiles shares. */
typedef struct tab_group {
    tab_table green, red, blue, alpha, distance;
    bool is_green_only; /* red, blue and alpha are always those of rest */
    uint32_t rest;
    /*
     * Red and blue at once by the bits that begin them, or null: both as they stand in a pixel, and at the bottom of
     * green how many bits to drop, or 0 when the table does not look that far. Alpha comes from rest then.
     */
    uint32_t *pairs;
} tab_group;

typedef struct tab_groups {
    tab_group *at;
    uint32_t count;
    uint32_t *entries;
    uint32_t used, room;
    size_t most; /* bytes */
} tab_groups;

/* Reads the codes of count groups for so many pixels. The caller frees them in any case. */
tab_result tab_groups_read(tab_groups *g, tab_in *in, uint32_t count, uint32_t cache_bits, uint32_t pixels);
void tab_groups_free(tab_groups *g);

/* Takes a symbol of up to 15 bits, which have to be there. */
static inline uint32_t tab_take_symbol(tab_in *in, const uint32_t *entries, tab_table t) {
    const uint32_t *table = entries + t.first;
    uint32_t e = table[in->held & t.mask];
    const uint32_t deeper = e >> 8U & 255U;
    if (__builtin_expect(deeper != 0U, 0)) {
        e = table[(e >> 16U) + (uint32_t)(in->held >> t.root & ((1U << deeper) - 1U))];
    }
    tab_in_drop(in, e & 255U);
    return e >> 16U;
}

#endif
