#ifndef TAB_GUESS_H
#define TAB_GUESS_H

#include <stdbool.h>
#include <stdint.h>

#include "cross.h"
#include "marks.h"

enum {
    TAB_NO_GUESS = 0, /* the way to guess that always says black */
};

/* How a picture is guessed. Tiles go row by row, and have sides of 1 << bits pixels. */
typedef struct tab_guesses {
    uint32_t bits, across, down;
    uint8_t *modes;
    uint8_t *needs; /* for each tile the least eagerness that lets it be guessed, or 255 */
    /* What tab_guess fills in, and the caller frees. */
    uint32_t cross_bits, cross_across, cross_down;
    tab_cross *cross;
} tab_guesses;

/*
 * Chooses for each tile how its pixels are best guessed from those around them, and how large tiles are, when it is
 * worth it with this eagerness. The caller closes the guesses in any case. False without memory.
 */
bool tab_guesses_choose(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks,
                        uint32_t eagerness, tab_guesses *guesses);

/* The percentage of tiles that are guessed with so much eagerness or less than they were chosen for. */
uint32_t tab_guesses_share(const tab_guesses *guesses, uint32_t eagerness);

/*
 * Writes to out what the guesses leave, and takes from red and blue what green says about them. How is chosen for each
 * tile and put into cross. pixels has room before and behind for 8 that can be read. False without memory.
 */
bool tab_guess(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_guesses *guesses,
               uint32_t eagerness, uint32_t *out);

/* The way that a tile is guessed. */
static inline uint32_t tab_guess_mode(const tab_guesses *guesses, uint32_t tile, uint32_t eagerness) {
    return (guesses->needs[tile] <= eagerness) ? guesses->modes[tile] : (uint32_t)TAB_NO_GUESS;
}

void tab_guesses_close(tab_guesses *guesses);

#endif
