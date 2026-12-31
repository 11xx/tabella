#ifndef TAB_FILM_H
#define TAB_FILM_H

#include "files.h"

/* PNG and WebP files alike, still or moving. What goes wrong is told as the rest of a sentence, or null. */

typedef struct film_info {
    bool is_webp, is_animation;
    uint32_t width, height;
    uint32_t bits; /* of a sample */
    uint32_t frames; /* 1 for a still picture */
    uint32_t loops; /* 0 for no end */
} film_info;

bool is_webp(const uint8_t *file, size_t size);
const char *read_film_info(const buffer *file, film_info *info);

/* A file while it is played. A still picture is one frame. */
typedef struct film {
    struct pagella_player *png; /* one of these is null */
    struct tabella_player *webp;
    uint8_t *pixels; /* a full picture as red, green, blue and alpha of 8 bits */
    size_t stride;
    uint32_t height;
    bool is_over; /* there is no such frame */
    uint64_t start; /* milliseconds */
    uint32_t milliseconds;
} film;

const char *open_film(const buffer *file, const film_info *info, uint32_t threads, film *f);
const char *next_frame(film *f);
void close_film(film *f);

/* Whether two files show the same pixels at the same times. */
bool are_same(const buffer *old, const buffer *made, uint32_t threads);

#endif
