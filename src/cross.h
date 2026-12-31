#ifndef TAB_CROSS_H
#define TAB_CROSS_H

#include <stdint.h>

/*
 * What part of green is taken off red and blue, and of red off blue, in 1/32. Pixels are what guesses left, with
 * colours as signed bytes. All of green is what the other transform for colours takes, so that this one can replace it.
 */
typedef struct tab_cross {
    int8_t green_to_red, green_to_blue, red_to_blue;
} tab_cross;

enum {
    TAB_CROSS_ONE = 32,
};

/* The parts that suit a tile. It looks at every second row, and prefers those of before when they are as good. */
tab_cross tab_cross_choose(const uint32_t *pixels, uint32_t stride, uint32_t width, uint32_t height, tab_cross before);

void tab_cross_row(tab_cross c, uint32_t *pixels, uint32_t count);

#endif
