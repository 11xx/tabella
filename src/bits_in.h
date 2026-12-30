#ifndef TAB_BITS_IN_H
#define TAB_BITS_IN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Takes bits lowest first. Behind the end come zeros, and tab_in_is_over tells when some of them were taken. */
typedef struct tab_in {
    uint64_t held;
    uint32_t count; /* bits that held is sure to have */
    uint32_t behind; /* bits held or taken that no byte stands for */
    const uint8_t *next;
    const uint8_t *end;
} tab_in;

static inline void tab_in_refill_slowly(tab_in *in) {
    while (in->count <= 56U) {
        if (in->next < in->end) {
            in->held |= (uint64_t)*in->next++ << in->count;
        } else {
            in->behind = (in->behind < 1U << 30U) ? in->behind + 8U : in->behind;
        }
        in->count += 8U;
    }
}

/* At least 56 bits are held afterwards. */
static inline void tab_in_refill(tab_in *in) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (in->end - in->next >= 8) {
        uint64_t word;
        memcpy(&word, in->next, 8);
        in->held |= word << in->count;
        in->next += (63U - in->count) >> 3U;
        in->count |= 56U;
        return;
    }
#endif
    tab_in_refill_slowly(in);
}

static inline void tab_in_drop(tab_in *in, uint32_t count) {
    in->held >>= count;
    in->count -= count;
}

/* Up to 32 bits. */
static inline uint32_t tab_in_take(tab_in *in, uint32_t count) {
    if (in->count < count) {
        tab_in_refill(in);
    }
    const uint32_t value = (uint32_t)(in->held & ((UINT64_C(1) << count) - 1U));
    tab_in_drop(in, count);
    return value;
}

static inline bool tab_in_is_over(const tab_in *in) {
    return in->behind > in->count;
}

#endif
