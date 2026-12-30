#ifndef TAB_MARKS_H
#define TAB_MARKS_H

#include <stdint.h>

#include "pool.h"

/* A bit for each pixel that equals the one before it, and one for each that equals the one above. */
typedef struct tab_marks {
    uint64_t *left;
    uint64_t *above;
} tab_marks;

/* How many words of 64 bits each of them needs. */
uint32_t tab_marks_words(uint32_t pixels);

/* The words behind the last pixel are 0. */
void tab_mark(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks);

/* How many pixels from i on are marked. */
static inline uint32_t tab_run_from(const uint64_t *bits, uint32_t i) {
    uint32_t w = i / 64U;
    const uint64_t word = ~bits[w] >> (i & 63U);
    if (word != 0U) {
        return (uint32_t)__builtin_ctzll(word);
    }
    uint32_t run = 64U - (i & 63U);
    while (bits[++w] == UINT64_MAX) {
        run += 64U;
    }
    return run + (uint32_t)__builtin_ctzll(~bits[w]);
}

#endif
