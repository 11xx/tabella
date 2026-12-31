#ifndef TAB_EXTRAS_H
#define TAB_EXTRAS_H

#include "files.h"

/* What goes wrong is told as the rest of a sentence, or null when nothing has. */

/* What does not fit into the other format, by the names of its chunks. */
typedef struct losses {
    char names[128];
} losses;

/*
 * Whether a WebP file can say all that matters about how the pixels of this PNG file look, which are 8 bits and stand
 * still. A WebP file without a profile is sRGB. With any_colours, the picture is taken for that.
 */
const char *check_png(const buffer *png, bool any_colours);

/* The new file with the notes of the old one that it can hold: Exif and XMP, and a colour profile in a PNG file. */
const char *add_to_webp(const buffer *png, const buffer *made, buffer *out, losses *lost);
const char *add_to_png(const buffer *webp, bool any_colours, const buffer *made, buffer *out, losses *lost);

#endif
