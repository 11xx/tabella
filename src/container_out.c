#include "container_out.h"

#include <stdlib.h>

enum {
    RIFF_START = 8, /* where the content of the outermost chunk begins */
    BITS_AT = 20, /* of the header of an extended file */
    HAS_XMP = 0x04,
    HAS_EXIF = 0x08,
    HAS_PROFILE = 0x20,
};

#define MOST_FILE ((uint64_t)UINT32_MAX - 9U) /* bytes that the outermost chunk may hold */

tabella_status tab_extras_check(const tabella_extras *e) {
    if (e == NULL) {
        return TABELLA_OK;
    }
    if ((e->icc == NULL && e->icc_size != 0U) || (e->exif == NULL && e->exif_size != 0U) ||
        (e->xmp == NULL && e->xmp_size != 0U)) {
        return TABELLA_BAD_ARGUMENT;
    }
    uint64_t left = MOST_FILE;
    const size_t sizes[] = {e->icc_size, e->exif_size, e->xmp_size};
    for (uint32_t i = 0; i < sizeof sizes / sizeof *sizes; ++i) {
        if (sizes[i] > left) {
            return TABELLA_TOO_LARGE;
        }
        left -= sizes[i];
    }
    return TABELLA_OK;
}

bool tab_extras_are_empty(const tabella_extras *e) {
    return e == NULL || (e->icc_size == 0U && e->exif_size == 0U && e->xmp_size == 0U);
}

size_t tab_chunk_begin(tab_out *o, const char *name) {
    static const uint8_t no_size[4] = {0};
    tab_out_bytes(o, name, 4);
    tab_out_bytes(o, no_size, 4);
    return tab_out_size(o);
}

void tab_chunk_end(tab_out *o, size_t start) {
    static const uint8_t nothing = 0;
    const size_t length = tab_out_size(o) - start;
    if ((length & 1U) != 0U) {
        tab_out_bytes(o, &nothing, 1);
    }
    if (!o->has_failed) {
        for (uint32_t i = 0; i < 4U; ++i) {
            o->start[start - 4U + i] = (uint8_t)((uint64_t)length >> (8U * i));
        }
    }
}

static void put_chunk(tab_out *o, const char *name, const uint8_t *content, size_t size) {
    if (size != 0U) {
        const size_t start = tab_chunk_begin(o, name);
        tab_out_bytes(o, content, size);
        tab_chunk_end(o, start);
    }
}

void tab_simple_begin(tab_out *o) {
    (void)tab_chunk_begin(o, "RIFF");
    tab_out_bytes(o, "WEBP", 4);
}

void tab_extended_begin(tab_out *o, uint32_t width, uint32_t height, const tabella_extras *extras) {
    static const tabella_extras none = {0};
    const tabella_extras *e = (extras != NULL) ? extras : &none;
    const uint32_t bits = (e->icc_size != 0U ? HAS_PROFILE : 0U) | (e->exif_size != 0U ? HAS_EXIF : 0U) |
                          (e->xmp_size != 0U ? HAS_XMP : 0U);
    tab_simple_begin(o);
    const size_t start = tab_chunk_begin(o, "VP8X");
    tab_out_number(o, bits, 4);
    tab_out_number(o, width - 1U, 3);
    tab_out_number(o, height - 1U, 3);
    tab_chunk_end(o, start);
    put_chunk(o, "ICCP", e->icc, e->icc_size);
}

void tab_extended_say(tab_out *o, uint32_t more) {
    if (!o->has_failed) {
        o->start[BITS_AT] = (uint8_t)(o->start[BITS_AT] | more);
    }
}

tabella_status tab_file_end(tab_out *o, const tabella_extras *extras, uint8_t **file, size_t *size) {
    if (extras != NULL) {
        put_chunk(o, "EXIF", extras->exif, extras->exif_size);
        put_chunk(o, "XMP ", extras->xmp, extras->xmp_size);
    }
    tab_chunk_end(o, RIFF_START);
    const tab_out made = *o;
    *o = (tab_out){0};
    if (made.has_failed || tab_out_size(&made) - RIFF_START > MOST_FILE) {
        free(made.start);
        return made.has_failed ? TABELLA_NO_MEMORY : TABELLA_TOO_LARGE;
    }
    *size = tab_out_size(&made);
    uint8_t *less = realloc(made.start, *size);
    *file = (less != NULL) ? less : made.start;
    return TABELLA_OK;
}
