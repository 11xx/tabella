#ifndef TAB_LOSSY_HEAD_H
#define TAB_LOSSY_HEAD_H

#include "codes_in.h"
#include "lossy_bits.h"
#include "lossy_tables.h"

enum {
    TAB_LOSSY_PARTS = 8, /* most streams of tokens */
    TAB_LOSSY_START = 10, /* bytes before the coded header */
};

/* What a coefficient is multiplied with: the first of a block, and the others. */
typedef struct tab_lossy_steps {
    uint16_t luma[2], means[2], chroma[2];
} tab_lossy_steps;

/* How strongly edges are smoothed. */
typedef struct tab_lossy_limits {
    uint8_t outer; /* the most that may differ across an edge between large blocks, 0 when nothing is smoothed */
    uint8_t inner; /* the same between small blocks */
    uint8_t beside; /* the most between neighbours on one side */
    uint8_t steep; /* more than this between the two next to the edge changes less of them */
} tab_lossy_limits;

/* Large blocks of the same segment share these. */
typedef struct tab_lossy_segment {
    tab_lossy_steps steps;
    tab_lossy_limits limits[2]; /* the second for large blocks whose small ones have their own modes */
} tab_lossy_segment;

typedef struct tab_lossy_head {
    uint32_t across, down; /* large blocks */
    bool has_segments;
    bool has_empty; /* blocks without coefficients are marked */
    bool is_simple; /* the way to smooth */
    uint8_t segment_chances[3];
    uint8_t empty_chance;
    tab_lossy_segment segments[4];
    uint8_t chances[4][17][3][TAB_TOKEN_CHANCES]; /* by position, with one behind the last */
    uint32_t parts;
    tab_bools modes;
    tab_bools tokens[TAB_LOSSY_PARTS];
} tab_lossy_head;

/* Reads all that comes before the blocks. */
bool tab_lossy_read_head(const uint8_t *data, size_t size, tab_lossy_head *h);

#endif
