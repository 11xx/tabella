#ifndef TAB_CODES_IN_H
#define TAB_CODES_IN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bits_in.h"

enum {
    TAB_LENGTH_SYMBOLS = 24,
    TAB_DISTANCE_SYMBOLS = 40,
    TAB_FIRST_LENGTH = 256,
    TAB_FIRST_CACHED = TAB_FIRST_LENGTH + TAB_LENGTH_SYMBOLS,
    TAB_MOST_CACHE_BITS = 11,
    TAB_GREEN_BITS = 9,
    TAB_BYTE_BITS = 8,
    TAB_DISTANCE_BITS = 7,
};

typedef enum tab_result {
    TAB_FINE = 0,
    TAB_BROKEN,
    TAB_FULL, /* it would take more memory than the limit */
    TAB_NO_MEMORY, /* the system has none left */
    TAB_UNFIT, /* the way it is read does not do for this picture */
} tab_result;

typedef enum tab_code {
    TAB_GREEN_CODE = 0,
    TAB_RED_CODE,
    TAB_BLUE_CODE,
    TAB_ALPHA_CODE,
    TAB_DISTANCE_CODE,
} tab_code;

enum {
    TAB_CODES = TAB_DISTANCE_CODE + 1,
    TAB_ENTRY_BITS = 63, /* of an entry: how many bits to drop */
    TAB_ENTRY_GOES_ON = 64, /* the code is longer than the table looks, and the symbol is the number of a part */
    TAB_ENTRY_SHIFT = 8, /* to the symbol */
    TAB_KEPT_CACHED = TAB_FIRST_LENGTH + 64, /* the first symbol of cached pixels in an entry */
};

/*
 * The five codes that a group of tiles shares. Tables are small, since a row of tiles visits many groups, and all of
 * them have to stay at hand. Lengths and distances are kept as what follows from their symbols: see tab_take_value.
 */
typedef struct tab_group {
    uint32_t green[1 << TAB_GREEN_BITS];
    uint16_t red[1 << TAB_BYTE_BITS];
    uint16_t blue[1 << TAB_BYTE_BITS];
    uint16_t alpha[1 << TAB_BYTE_BITS];
    uint16_t distance[1 << TAB_DISTANCE_BITS];
    uint32_t first_part[TAB_CODES]; /* where the parts of a code begin */
    uint8_t part_bits[TAB_CODES];
    bool is_green_only; /* red, blue and alpha are always those of rest */
    bool has_one_alpha; /* that of rest */
    uint32_t rest;
} tab_group;

typedef struct tab_groups {
    tab_group *at;
    uint32_t count;
    uint32_t *parts; /* the entries of codes that are longer than their tables look */
    uint32_t used, room;
    size_t most; /* bytes that may still be taken */
} tab_groups;

/*
 * Reads the codes of the groups that a file lists, and keeps count of them, each at its place. Those that no tile uses
 * have UINT32_MAX. Without places all are kept in their order. The caller frees them in any case.
 */
tab_result tab_groups_read(tab_groups *g, tab_in *in, uint32_t listed, const uint32_t *places, uint32_t count,
                           uint32_t cache_bits);
void tab_groups_free(tab_groups *g);

/* The entry behind one that goes on. */
static TAB_INLINE uint32_t tab_go_on(const tab_in *in, const uint32_t *parts, const tab_group *g, tab_code code,
                                     uint32_t bits, uint32_t e) {
    const uint32_t deeper = g->part_bits[code];
    const uint32_t inside = (uint32_t)(in->held >> bits) & ((1U << deeper) - 1U);
    return parts[g->first_part[code] + (e >> TAB_ENTRY_SHIFT << deeper) + inside];
}

/* Takes the rest of a symbol of up to 15 bits, which have to be there, after its entry was looked up. */
static TAB_INLINE uint32_t tab_take_symbol(tab_in *in, const uint32_t *parts, const tab_group *g, tab_code code,
                                           uint32_t bits, uint32_t e) {
    if (__builtin_expect((e & TAB_ENTRY_GOES_ON) != 0U, 0)) {
        e = tab_go_on(in, parts, g, code, bits, e);
    }
    tab_in_drop(in, e & TAB_ENTRY_BITS);
    return e >> TAB_ENTRY_SHIFT;
}

/* A length or a distance: how many bits follow stands above the two bits that go before them. */
static TAB_INLINE uint32_t tab_take_value(tab_in *in, uint32_t symbol) {
    const uint32_t bits = symbol >> 2U;
    const uint32_t value = ((symbol & 3U) << bits) + (uint32_t)(in->held & ((UINT64_C(1) << bits) - 1U)) + 1U;
    tab_in_drop(in, bits);
    return value;
}

#endif
