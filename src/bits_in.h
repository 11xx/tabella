#ifndef TAB_BITS_IN_H
#define TAB_BITS_IN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    TAB_TAIL = 32,
};

/* Takes bits lowest first. Behind the end come zeros, and tab_in_is_over tells when some of them were taken. */
typedef struct tab_in {
    uint64_t held;
    uint32_t count; /* bits that held is sure to have */
    const uint8_t *next;
    const uint8_t *end;
    uint8_t *tail; /* TAB_TAIL bytes that the caller lends, where the last bytes go with zeros behind them */
    const uint8_t *last; /* where these zeros begin, or null before */
} tab_in;

#define TAB_INLINE inline __attribute__((always_inline))

/* Near the end. Takes and returns a value, as a reader whose address is passed on could not stay in registers. */
tab_in tab_in_refilled_at_end(tab_in in);

/* At least 56 bits are held afterwards. */
static TAB_INLINE void tab_in_refill(tab_in *in) {
    if (__builtin_expect(in->end - in->next < 8, 0)) {
        *in = tab_in_refilled_at_end(*in);
        return;
    }
    uint64_t word = 0;
    for (uint32_t i = 0; i < 8U; ++i) { /* one load where bytes stand in this order */
        word |= (uint64_t)in->next[i] << (8U * i);
    }
    in->held |= word << in->count;
    in->next += (63U - in->count) >> 3U;
    in->count |= 56U;
}

static TAB_INLINE void tab_in_drop(tab_in *in, uint32_t count) {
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
    return in->last != NULL && in->next > in->last && (size_t)(in->next - in->last) * 8U > in->count;
}

#endif
