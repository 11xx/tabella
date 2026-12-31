#ifndef TAB_LOSSY_EDGES_H
#define TAB_LOSSY_EDGES_H

#include <stddef.h>

#include "lossy_predict.h"

/* Where the three planes of a large block begin in memory that also has what is above and to the left. */
typedef struct tab_lossy_planes {
    uint8_t *luma, *u, *v;
    size_t luma_stride, chroma_stride;
} tab_lossy_planes;

/*
 * Takes a finished block to its place, and smooths its edges to those above and to the left, and those inside if
 * has_inner. This changes up to 3 pixels on both sides of an edge and looks at 4. Blocks have to come in order.
 */
void tab_lossy_finish(const uint8_t work[TAB_WORK_SIZE], const tab_lossy_planes *to, const tab_lossy_limits *limits,
                      bool is_simple, bool has_inner, bool has_above, bool has_left);

#endif
