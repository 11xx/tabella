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

/* Adds bits that were written elsewhere from the start of a byte, with 8 more bytes behind them that can be read. */
void tab_out_append(tab_out *o, const uint8_t *from, uint64_t count);

#endif
