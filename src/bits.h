#ifndef TAB_BITS_H
#define TAB_BITS_H

#include <stdint.h>
#include <string.h>

#include "little.h"

/* Bits are written lowest first. The caller has made room for all that it writes. */
typedef struct tab_bits {
    uint64_t held;
    uint32_t count;
    uint8_t *next;
} tab_bits;

/* Up to 56 bits at once. */
static inline void tab_bits_put(tab_bits *b, uint64_t value, uint32_t count) {
    b->held |= value << b->count;
    b->count += count;
    const uint64_t bits = tab_little64(b->held);
    memcpy(b->next, &bits, 8);
    b->next += b->count >> 3U;
    b->held >>= b->count & 56U;
    b->count &= 7U;
}

#endif
