#ifndef TAB_LOSSY_TOKENS_H
#define TAB_LOSSY_TOKENS_H

#include "lossy_head.h"

/* How a block is guessed from what is around it. Large blocks have the first four, or leave it to their small ones. */
typedef enum tab_lossy_mode {
    TAB_MODE_MEAN = 0,
    TAB_MODE_SLOPE,
    TAB_MODE_DOWN,
    TAB_MODE_ACROSS,
    TAB_MODE_DOWN_LEFT,
    TAB_MODE_DOWN_RIGHT,
    TAB_MODE_STEEP_RIGHT,
    TAB_MODE_STEEP_LEFT,
    TAB_MODE_FLAT_DOWN,
    TAB_MODE_FLAT_UP,
    TAB_MODE_SMALL, /* small blocks have their own */
} tab_lossy_mode;

enum {
    TAB_SMALL_BLOCKS = 24, /* 16 of luma, 4 of each chroma */
    TAB_COEFFICIENTS = TAB_SMALL_BLOCKS * 16,
};

/* What the file says of a large block, of 16 by 16 pixels. */
typedef struct tab_lossy_block {
    uint8_t luma, chroma; /* modes */
    uint8_t segment;
    bool is_empty; /* no coefficients at all */
    uint8_t small[16]; /* modes, for TAB_MODE_SMALL */
    uint8_t filled[TAB_SMALL_BLOCKS]; /* how many coefficients from the first on may be other than 0 */
} tab_lossy_block;

/* Whether the blocks above or to the left had coefficients: 4 of luma, 2 of each chroma, and the means of luma. */
typedef struct tab_lossy_near {
    uint8_t luma[4], chroma[4], means;
} tab_lossy_near;

/* Reads the modes of a row. above has those of the 4 small blocks above each block, and gets the new ones. */
void tab_lossy_read_modes(tab_lossy_head *h, uint8_t *above, tab_lossy_block *row);

/*
 * Reads the coefficients of count blocks, already multiplied, into room that is all 0. They are in the order of the
 * pixels, small block by small block.
 */
void tab_lossy_read_tokens(const tab_lossy_head *h, tab_bools *b, uint32_t count, tab_lossy_near *above,
                           tab_lossy_near *left, tab_lossy_block *blocks, int16_t *coefficients);

#endif
