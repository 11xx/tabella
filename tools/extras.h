#ifndef TAB_EXTRAS_H
#define TAB_EXTRAS_H

#include <pagella.h>

#include "files.h"
#include "tabella.h"

/* What the other format cannot hold, mostly by the names of its chunks. */
typedef struct losses {
    char names[128];
} losses;

/*
 * Both turn what one format says beside the pixels into what the other one does, and name what gets lost. Colours are
 * never lost: then these give the rest of a sentence that says so, and null otherwise. With any_colours, the pictures
 * are taken for sRGB, which a file without a profile is. What the result points to is that which was said, or the file.
 */
const char *extras_for_webp(const buffer *png, bool is_animation, const pagella_extras *said, bool any_colours,
                            tabella_extras *out, losses *lost);
const char *extras_for_png(const buffer *webp, const tabella_extras *said, bool any_colours, pagella_extras *out,
                           losses *lost);

#endif
