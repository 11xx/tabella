#ifndef TAB_VIEW_H
#define TAB_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "marks.h"
#include "pool.h"

enum {
    TAB_SPARE = 16, /* pixels before and behind a picture that vector code may read, all 0 */
};

/* A picture in memory with its marks. Pixels have alpha at the top, then red, green and blue. */
typedef struct tab_view {
    uint32_t *memory; /* TAB_SPARE, the pixels, TAB_SPARE */
    uint32_t *pixels;
    uint32_t width, height, size;
    tab_marks marks;
} tab_view;

/* Room for a picture, without marks. The caller closes it in any case. False without memory. */
bool tab_view_open(tab_view *v, uint32_t width, uint32_t height);

/* Finds the marks of the pixels. False without memory. */
bool tab_view_mark(tab_view *v, tab_pool *pool);

void tab_view_close(tab_view *v);

/*
 * Makes a small picture from parts of a larger one that together have about as much noise as all of it. False without
 * memory. A picture that is small itself has no sample: sample->pixels is null then.
 */
bool tab_view_sample(const tab_view *v, tab_pool *pool, tab_view *sample);

#endif
