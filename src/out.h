#ifndef TAB_OUT_H
#define TAB_OUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bits.h"

/* A file as it grows. Whoever writes makes room first, and need not look whether there is any before the end. */
typedef struct tab_out {
    tab_bits bits;
    uint8_t *start;
    size_t room;
    bool has_failed; /* no memory; what follows goes nowhere */
} tab_out;

/* False when there is none. */
bool tab_out_reserve(tab_out *o, size_t bytes);

static inline size_t tab_out_size(const tab_out *o) {
    return (o->start != NULL) ? (size_t)(o->bits.next - o->start) : 0U;
}

/* Fills up the last byte with zeros. Room for a byte has to be there. */
void tab_out_align(tab_out *o);

/* Both make room themselves, and need the last byte to be full. A number has up to 4 bytes, the lowest first. */
void tab_out_bytes(tab_out *o, const void *from, size_t size);
void tab_out_number(tab_out *o, uint32_t number, uint32_t bytes);

/* Adds bits that were written elsewhere from the start of a byte, with 8 more bytes behind them that can be read. */
void tab_out_append(tab_out *o, const uint8_t *from, uint64_t count);

#endif
