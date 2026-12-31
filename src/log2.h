#ifndef TAB_LOG2_H
#define TAB_LOG2_H

#include <stdint.h>
#include <string.h>

/*
 * The logarithm of a normal number above 0, to about 1/9000. Mathematical libraries differ in the last bits of theirs,
 * and files would then differ too. Sums and products are the same everywhere, also in vectors (weigh.c).
 */
static inline float tab_log2(float f) {
    uint32_t bits;
    memcpy(&bits, &f, 4);
    const float whole = (float)((int32_t)(bits >> 23U) - 127);
    bits = (bits & 0x7FFFFFU) | 0x3F800000U;
    memcpy(&f, &bits, 4);
    const float x = f - 1.0F;
    return whole + (x + x * (1.0F - x) * (0.43872F + x * (0.08212F * x - 0.23904F)));
}

#endif
