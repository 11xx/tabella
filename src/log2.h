#ifndef TAB_LOG2_H
#define TAB_LOG2_H

#include <stdint.h>
#include <string.h>

/*
 * The logarithm of a normal number above 0, to about 2e-6. Mathematical libraries differ in the last bits of theirs, and
 * files would then differ too. Sums, products and quotients are the same everywhere.
 */
static inline float tab_log2(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    const int32_t whole = (int32_t)(bits >> 23U) - 127;
    bits = (bits & 0x007FFFFFU) | 127U << 23U;
    float part; /* from 1 to 2 */
    memcpy(&part, &bits, sizeof part);
    const float t = (part - 1.0F) / (part + 1.0F);
    const float s = t * t;
    const float series = 1.0F + s * (0.33333333F + s * (0.2F + s * (0.14285714F + s * 0.11111111F)));
    return (float)whole + 2.88539008F * t * series;
}

#endif
