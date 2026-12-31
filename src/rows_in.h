#ifndef TAB_ROWS_IN_H
#define TAB_ROWS_IN_H

#include "pixels_in.h"
#include "read.h"
#include "restore.h"

/* All that says how the pixels of a picture are read, and where they go. */
typedef struct tab_rows {
    tab_in in; /* at the first pixel */
    const tab_stream *stream;
    tab_changes *changes;
    const tab_target *target;
    uint32_t *cache; /* room for the largest */
    size_t memory; /* bytes that may still be taken */
    uint32_t threads;
} tab_rows;

/* Reads the pixels, undoes the changes and stores the rows. */
tab_result tab_read_rows(tab_rows *r);

extern const tab_paint tab_as_coded;

#endif
