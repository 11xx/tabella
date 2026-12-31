#ifndef TAB_LOSSY_BITS_H
#define TAB_LOSSY_BITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * Takes bits that were coded with chances, as in section 7 of RFC 6386. Behind the end come zeros.
 * tab_bools_are_over tells when a step has looked at some of them, which looks at 8 bits. Writers add enough bytes.
 */
typedef struct tab_bools {
    uint64_t value; /* what is left of the number that all bits together are, at the top */
    uint32_t range; /* 1 to 255. A step shifts it to 128 or more before anything else, and value with it. */
    int32_t spare; /* bits of value beyond 8, before that shift */
    int32_t behind; /* bits held or taken that no byte stands for */
    const uint8_t *next;
    const uint8_t *end;
} tab_bools;

static inline void tab_bools_refill(tab_bools *b) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (__builtin_expect(b->end - b->next >= 8, 1)) {
        uint64_t word;
        memcpy(&word, b->next, 8);
        const uint32_t held = (uint32_t)(b->spare + 8);
        const uint32_t bytes = (64U - held) >> 3U;
        b->value |= __builtin_bswap64(word) >> held;
        b->next += bytes;
        b->spare += (int32_t)(bytes * 8U);
        return;
    }
#endif
    while (b->spare <= 48) {
        if (b->next < b->end) {
            b->value |= (uint64_t)*b->next++ << (uint32_t)(48 - b->spare);
        } else {
            b->behind = (b->behind < 1 << 30) ? b->behind + 8 : b->behind;
        }
        b->spare += 8;
    }
}

static inline tab_bools tab_bools_open(const uint8_t *data, size_t size) {
    return (tab_bools){.range = 255, .spare = -8, .next = data, .end = data + size};
}

static inline bool tab_bools_are_over(const tab_bools *b) {
    return b->behind > ((b->spare > 0) ? b->spare : 0);
}

/*
 * A step whose chance of a 0 is that many 256ths. At least 7 bits are spare before it, and it takes up to 7. Each step
 * waits for the range that the one before leaves, so the way to the split, 1 + ((range - 1) * chance >> 8), is short.
 */
static inline __attribute__((always_inline)) bool tab_bools_step(tab_bools *b, uint32_t chance) {
    const uint32_t shift = (uint32_t)__builtin_clz(b->range);
    const uint64_t rest = (uint64_t)(256U - chance) << 24U;
    const uint32_t split = (uint32_t)((((uint64_t)b->range * chance << shift) + rest) >> 32U);
    const uint64_t high = (uint64_t)split << 56U;
    const uint64_t value = b->value << (shift - 24U);
    b->spare -= (int32_t)shift - 24;
    if (value >= high) {
        b->value = value - high;
        b->range = (b->range << shift >> 24U) - split;
        return true;
    }
    b->value = value;
    b->range = split;
    return false;
}

static inline bool tab_bools_take(tab_bools *b, uint32_t chance) {
    if (b->spare < 7) {
        tab_bools_refill(b);
    }
    return tab_bools_step(b, chance);
}

static inline bool tab_bools_flag(tab_bools *b) {
    return tab_bools_take(b, 128);
}

/* The number, or the number below 0 if the next bit is set. Both are as likely, so there is no branch to guess. */
static inline __attribute__((always_inline)) int32_t tab_bools_sign(tab_bools *b, int32_t number) {
    const uint32_t shift = (uint32_t)__builtin_clz(b->range) - 24U;
    const uint32_t range = b->range << shift;
    const uint32_t split = (range + 1U) / 2U;
    const uint64_t high = (uint64_t)split << 56U;
    const uint64_t value = b->value << shift;
    const uint64_t minus = (value >= high) ? UINT64_MAX : 0U;
    b->value = value - (high & minus);
    b->range = split - (range & (uint32_t)minus & 1U);
    b->spare -= (int32_t)shift;
    return (number ^ (int32_t)minus) - (int32_t)minus;
}

/* An unsigned number, highest bit first. */
static inline uint32_t tab_bools_number(tab_bools *b, uint32_t bits) {
    uint32_t value = 0;
    while (bits-- > 0U) {
        value = value << 1U | (uint32_t)tab_bools_flag(b);
    }
    return value;
}

/* A number with its sign behind it. */
static inline int32_t tab_bools_signed(tab_bools *b, uint32_t bits) {
    const int32_t value = (int32_t)tab_bools_number(b, bits);
    return tab_bools_flag(b) ? -value : value;
}

#endif
