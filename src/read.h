#ifndef TAB_READ_H
#define TAB_READ_H

#include "codes_in.h"
#include "container.h"

/* Where the pixels of a picture go, and how they stand there. */
typedef struct tab_target {
    uint8_t *pixels;
    size_t stride;
    uint32_t width, height;
    uint32_t bytes; /* of a pixel. If 1, only green is stored. */
    bool is_blue_first;
    bool is_opaque;
} tab_target;

/* Fills in what the layout says. False for one that does not exist. */
bool tab_target_describe(tabella_layout layout, tab_target *t);

/* Whether this library can read an animation of that size. */
bool tab_canvas_is_usual(const tab_container *c);

/* Most bytes that may be taken for a file of that size: what the caller says, or the usual limit and more a pixel. */
size_t tab_memory_limit(const tabella_options *options, const tab_container *c, uint32_t more);

/* Reads a picture, whose size the target has already, in so much memory. As in the options, 0 threads choose. */
tabella_status tab_read_coded(const tab_coded *c, uint32_t threads, size_t memory, const tab_target *t);

/* Reads a lossless picture without a header, of which only green counts, into rows that follow without gaps. */
tab_result tab_read_greens(const uint8_t *data, size_t size, uint32_t width, uint32_t height, size_t memory,
                           uint8_t *out);

#endif
