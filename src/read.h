#ifndef TAB_READ_H
#define TAB_READ_H

#include "container.h"

/* Where the pixels of a picture go, and how they stand there. */
typedef struct tab_target {
    uint8_t *pixels;
    size_t stride;
    uint32_t width, height;
    uint32_t bytes;
    bool is_blue_first;
    bool is_opaque;
} tab_target;

/* Fills in what the layout says. False for one that does not exist. */
bool tab_target_describe(tabella_layout layout, tab_target *t);

/* Whether this library can read an animation of that size. */
bool tab_canvas_is_usual(const tab_container *c);

/* Reads a picture, whose size the target has already. */
tabella_status tab_read_coded(const tab_coded *c, const tabella_options *options, const tab_target *t);

#endif
