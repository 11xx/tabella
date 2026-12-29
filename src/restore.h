#ifndef WT_RESTORE_H
#define WT_RESTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum wt_change_kind {
    WT_GUESS = 0,
    WT_CROSS,
    WT_GREEN,
    WT_COLOURS,
} wt_change_kind;

enum {
    WT_CHANGES = WT_COLOURS + 1,
};

/* What the writer did to the pixels, and has to be undone. */
typedef struct wt_change {
    wt_change_kind kind;
    uint32_t bits; /* of the side of a tile; for colours, of how many pixels stand in one */
    uint32_t width; /* of the picture once this is undone */
    uint32_t *data; /* a pixel for each tile, or 256 colours */
} wt_change;

typedef struct wt_changes {
    wt_change at[WT_CHANGES]; /* in the order of the file */
    uint32_t count;
    uint32_t *above; /* room for a row and a pixel: the one that was guessed last */
} wt_changes;

/*
 * Turns the coded pixels of row y into those of the picture. Rows have to come in order. row has room for a row of the
 * picture and 16 pixels, and begins with the coded ones.
 */
void wt_restore_row(wt_changes *c, uint32_t y, uint32_t *row);

/* Stores a row as red, green, blue and alpha, or the other way round, in 3 or 4 bytes a pixel. */
void wt_store_row(const uint32_t *row, uint32_t width, uint32_t bytes, bool is_blue_first, bool is_opaque,
                  uint8_t *out);

#endif
