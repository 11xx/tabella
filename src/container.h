#ifndef TAB_CONTAINER_H
#define TAB_CONTAINER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tabella.h"

/*
 * Finds the parts of a WebP file, as RFC 9649 lays them out, and checks what their headers say. Nothing is copied: all
 * that is found points into the file.
 */

/* at is null when there is nothing. */
typedef struct tab_bytes {
    const uint8_t *at;
    size_t size;
} tab_bytes;

/* The chunks of a file, or of a frame. */
typedef struct tab_chunks {
    const uint8_t *next;
    const uint8_t *end;
    bool is_cut; /* the file ends sooner than it says */
} tab_chunks;

/* One picture as it is coded. */
typedef struct tab_coded {
    tab_bytes pixels; /* the content of the chunk `VP8L` or `VP8 `, as far as the file has it */
    tab_bytes alpha; /* the content of the chunk ALPH of a lossy picture, always all of it */
    uint32_t width, height; /* as the pixels' own header says */
    bool is_lossy;
    bool is_whole; /* the file has all of the pixels' chunk */
    bool has_alpha; /* as the lossless header says, or because of ALPH */
} tab_coded;

/* A picture of an animation, and what to do with it. It lies inside the canvas. */
typedef struct tab_frame {
    tab_coded coded;
    uint32_t left, top;
    uint32_t milliseconds;
    bool is_blended; /* laid over what is there, in place of taking its place */
    bool is_cleared; /* becomes transparent before the next one is laid down */
} tab_frame;

typedef struct tab_container {
    uint32_t width, height; /* of the canvas */
    bool is_animation;
    bool has_alpha; /* for an animation, any frame may have it */
    uint32_t announced; /* the bits of the header of an extended file, 0 for a simple one */
    uint32_t loops; /* how often an animation is shown, 0 for no end */
    uint32_t background; /* alpha at the top, then red, green and blue */
    tab_bytes profile;
    tab_coded still; /* the picture of a file that is no animation */
    tab_chunks all; /* but for the header of an extended file */
    tab_chunks rest; /* what follows the still picture, or the frames of an animation and what follows them */
} tab_container;

/* Reads up to the still picture or the first frame, so that the first part of a file may do. */
tabella_status tab_container_open(const uint8_t *file, size_t size, tab_container *c);

/* Finds EXIF and XMP wherever they are, as far as the header of an extended file announces them and the file goes. */
void tab_container_find_notes(const tab_container *c, tab_bytes *exif, tab_bytes *xmp);

/* Goes to the next frame of an animation. Behind the last one, the frame has no pixels. */
tabella_status tab_container_next(tab_container *c, tab_frame *frame);

#endif
