#ifndef WT_OUT_H
#define WT_OUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bits.h"

/* A file as it grows. Whoever writes makes room first, and need not look whether there is any before the end. */
typedef struct wt_out {
    wt_bits bits;
    uint8_t *start;
    size_t room;
    bool has_failed; /* no memory; what follows goes nowhere */
} wt_out;

/* False when there is none. */
bool wt_out_reserve(wt_out *o, size_t bytes);

/* Adds bits that were written elsewhere from the start of a byte, with 8 more bytes behind them that can be read. */
void wt_out_append(wt_out *o, const uint8_t *from, uint64_t count);

#endif
