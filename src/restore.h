#ifndef TAB_RESTORE_H
#define TAB_RESTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum tab_change_kind {
    TAB_GUESS = 0,
    TAB_CROSS,
    TAB_GREEN,
    TAB_COLOURS,
} tab_change_kind;

enum {
    TAB_CHANGES = TAB_COLOURS + 1,
};

/* What the writer did to the pixels, and has to be undone. */
typedef struct tab_change {
    tab_change_kind kind;
    uint32_t bits; /* of the side of a tile; for colours, of how many pixels stand in one */
    uint32_t width; /* of the picture once this is undone */
    uint32_t *data; /* a pixel for each tile, or 256 colours */
} tab_change;

typedef struct tab_changes {
    tab_change at[TAB_CHANGES]; /* in the order of the file */
    uint32_t count;
    uint32_t *above; /* room for a row and a pixel: the one that was guessed last */
} tab_changes;

/*
 * Turns the coded pixels of row y into those of the picture. Rows have to come in order. row has room for a row of the
 * picture and 16 pixels, and begins with the coded ones.
 */
void tab_restore_row(tab_changes *c, uint32_t y, uint32_t *row);

/* Stores a row as red, green, blue and alpha, or the other way round, in 3 or 4 bytes a pixel. */
void tab_store_row(const uint32_t *row, uint32_t width, uint32_t bytes, bool is_blue_first, bool is_opaque,
                   uint8_t *out);

#endif
