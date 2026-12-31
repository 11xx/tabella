#ifndef TAB_WEIGH_H
#define TAB_WEIGH_H

#include <stdint.h>

#include "log2.h"

/* What is needed to say how many bits symbols take together. */
typedef struct tab_weights {
    uint32_t total, used; /* symbols, and different ones */
    float weighed; /* the sum of n * log2(n) */
} tab_weights;

/* Weighs one or two counts together. b may be null. symbols is a multiple of 8. */
tab_weights tab_weigh(const uint32_t *a, const uint32_t *b, uint32_t symbols);

/* Bits that all symbols take when their code suits them. */
static inline float tab_bits_for(tab_weights w) {
    return (w.used > 1U) ? (float)w.total * tab_log2((float)w.total) - w.weighed : 0.0F;
}

#endif
