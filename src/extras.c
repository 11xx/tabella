#include <stdlib.h>
#include <string.h>

#include "container.h"

/* Moves a part behind those that are there, and gives its place. */
static const uint8_t *add_part(uint8_t **next, tab_bytes part) {
    if (part.size == 0U) {
        return NULL;
    }
    uint8_t *place = *next;
    memcpy(place, part.at, part.size);
    *next += part.size;
    return place;
}

tabella_status tabella_read_extras(const uint8_t *file, size_t size, const tabella_options *options,
                                   tabella_extras **extras) {
    if (file == NULL || extras == NULL) {
        return TABELLA_BAD_ARGUMENT;
    }
    tab_container c;
    const tabella_status status = tab_container_open(file, size, &c);
    if (status != TABELLA_OK) {
        return status;
    }
    tab_bytes exif = {0};
    tab_bytes xmp = {0};
    tab_container_find_notes(&c, &exif, &xmp);
    /* The parts lie in the file without overlap, so that the sum is at most its size. */
    const size_t room = sizeof **extras + c.profile.size + exif.size + xmp.size;
    if (options != NULL && options->memory != 0U && room > options->memory) {
        return TABELLA_TOO_LARGE;
    }
    tabella_extras *made = malloc(room);
    if (made == NULL) {
        return TABELLA_NO_MEMORY;
    }
    uint8_t *next = (uint8_t *)(made + 1);
    *made = (tabella_extras){.icc_size = c.profile.size, .exif_size = exif.size, .xmp_size = xmp.size};
    made->icc = add_part(&next, c.profile);
    made->exif = add_part(&next, exif);
    made->xmp = add_part(&next, xmp);
    *extras = made;
    return TABELLA_OK;
}
