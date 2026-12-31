#ifndef TAB_LOSSY_COLOURS_H
#define TAB_LOSSY_COLOURS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * One line of the picture. Chroma has a value for two pixels in both directions, and in
 * front of its lines the first value stands once more.
 */
typedef struct tab_lossy_line {
    const uint8_t *luma;
    const uint8_t *u[2], *v[2]; /* the lines of chroma nearest to this one, and next to it on the other side */
    const uint8_t *alpha; /* or null for 255 */
    uint32_t width;
} tab_lossy_line;

/* Stores a line with 3 or 4 bytes a pixel. */
void tab_lossy_paint(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out);

#endif
