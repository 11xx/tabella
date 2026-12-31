#ifndef TAB_CONTAINER_OUT_H
#define TAB_CONTAINER_OUT_H

#include "out.h"
#include "tabella.h"

/*
 * Writes the chunks of a WebP file one after another. Bits have to end at a whole byte before a chunk begins or ends:
 * see tab_out_align. Without memory these functions do nothing, and tab_out has_failed.
 */

/* What the header of an extended file says beside the size of its canvas. */
enum {
    TAB_IS_ANIMATION = 0x02,
    TAB_HAS_ALPHA = 0x10,
};

/* A part with a size needs bytes, and all have to fit into a file together. Null is fine. */
tabella_status tab_extras_check(const tabella_extras *extras);

/* Whether there is anything to write. */
bool tab_extras_are_empty(const tabella_extras *extras);

/* Returns where the content of the chunk begins. */
size_t tab_chunk_begin(tab_out *o, const char *name);
void tab_chunk_end(tab_out *o, size_t start);

/* Writes all that comes before the first picture of an extended file, but for ANIM. extras may be null. */
void tab_extended_begin(tab_out *o, uint32_t width, uint32_t height, const tabella_extras *extras);
void tab_simple_begin(tab_out *o);

/* Says more in the header of an extended file, whenever it is known. */
void tab_extended_say(tab_out *o, uint32_t more);

/*
 * Writes what follows the last picture. Then the file is in memory that tabella_free releases, and o is empty in any
 * case.
 */
tabella_status tab_file_end(tab_out *o, const tabella_extras *extras, uint8_t **file, size_t *size);

#endif
