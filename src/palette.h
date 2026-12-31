#ifndef TAB_PALETTE_H
#define TAB_PALETTE_H

#include "marks.h"
#include "out.h"

enum {
    TAB_MOST_COLOURS = 256,
    TAB_PACKED_COLOURS = 16, /* with so many or fewer, several pixels may stand in one */
    TAB_PLACE_BITS = 11,
};

/* The colours of a picture with few of them. A place holds an index and 1, or 0 while it is free. */
typedef struct tab_palette {
    uint32_t count;
    uint32_t colours[TAB_MOST_COLOURS];
    uint32_t key[1 << TAB_PLACE_BITS];
    uint32_t place[1 << TAB_PLACE_BITS];
} tab_palette;

/* Lists the colours of pixels in an empty palette. False when there are too many. */
bool tab_palette_fill(tab_palette *l, const uint32_t *pixels, tab_marks marks, uint32_t size);

/* What stands in the file for a pixel of the picture that the palette, as context, is for. */
uint32_t tab_palette_index(const void *context, uint32_t pixel);

/* Without is_packed, readers get so many colours that each pixel stands for itself. False without memory. */
bool tab_palette_write(tab_out *o, const tab_palette *l, bool is_packed);

/* How many pixels can stand in one, as a power of two, up to TAB_PACKED_COLOURS. */
uint32_t tab_palette_pack_bits(const tab_palette *l);

/* Makes a row in which so many pixels stand in one, 0 for each by itself. */
void tab_palette_row(const tab_palette *l, uint32_t bits, const uint32_t *row, uint32_t width, uint32_t *out);

#endif
