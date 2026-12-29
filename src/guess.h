#ifndef WT_GUESS_H
#define WT_GUESS_H

#include <stdbool.h>
#include <stdint.h>

#include "marks.h"

enum {
    WT_GUESS_BITS = 5, /* tiles have this side, as a power of two */
    WT_GUESS_SIDE = 1 << WT_GUESS_BITS,
    WT_NO_GUESS = 0, /* the way to guess that always says black */
};

/*
 * Chooses for each tile whether and how its pixels are guessed from those around them. modes has a byte for each tile,
 * row by row. *guessed is how many are. False without memory.
 */
bool wt_choose_guesses(wt_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, wt_marks marks,
                       uint8_t *modes, uint32_t *guessed);

/* Writes to out what the guesses leave. pixels has room before and behind for 8 that can be read. */
void wt_guess(wt_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, const uint8_t *modes,
              uint32_t *out);

#endif
