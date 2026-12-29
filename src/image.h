#ifndef WT_IMAGE_H
#define WT_IMAGE_H

#include <stdint.h>

#include "bits.h"

/* One step of the stream: pixels as they are, then a copy. A length of 0 ends the image. */
typedef struct wt_step {
    uint32_t literals;
    uint32_t length;
    uint32_t distance;
} wt_step;

typedef struct wt_steps {
    wt_step *at;
    uint32_t count;
} wt_steps;

typedef struct wt_tuning {
    uint32_t literal_bits; /* what a pixel costs when it is not copied, about */
    uint32_t key_pixels;
    int lazy;
    uint32_t patience; /* 2 to this power misses in a row make each further step longer by a pixel */
    uint32_t stride; /* up to this many */
} wt_tuning;

/* A bit for each pixel that equals the one before it, and one for each that equals the one above. */
typedef struct wt_marks {
    uint64_t *left;
    uint64_t *above;
} wt_marks;

wt_marks wt_mark(const uint32_t *pixels, uint32_t width, uint32_t height);
void wt_marks_free(wt_marks marks);

/* Finds copies in width * height pixels of 32 bits. */
wt_steps wt_find(const uint32_t *pixels, wt_marks marks, uint32_t width, uint32_t height, wt_tuning tuning);

/* Colours by their index. A place holds an index + 1, or 0 when it is free. */
enum {
    WT_MOST_COLOURS = 256,
    WT_PLACE_BITS = 11,
};

typedef struct wt_palette {
    uint32_t count;
    uint32_t colour[WT_MOST_COLOURS];
    uint32_t key[1 << WT_PLACE_BITS];
    uint32_t place[1 << WT_PLACE_BITS];
} wt_palette;

static inline uint32_t wt_palette_find(const wt_palette *l, uint32_t p) {
    uint32_t h = p * 0x9E3779B1U >> (32 - WT_PLACE_BITS);
    while (l->place[h] != 0U && l->key[h] != p) {
        h = (h + 1U) & ((1U << WT_PLACE_BITS) - 1U);
    }
    return h;
}

typedef struct wt_coding {
    uint32_t cache_bits; /* 0 for none; 32 to let it choose */
    uint32_t most_groups; /* 1 for one set of codes */
    int is_main;
    const wt_palette *palette; /* pixels are written as their index in it, or as they are without one */

} wt_coding;

/* Writes an image of the stream: how it is coded, its codes and its pixels. */
void wt_write_image(wt_bits *b, const uint32_t *pixels, uint32_t width, uint32_t height, wt_steps steps,
                    wt_coding coding);

uint32_t wt_distance_code(uint32_t distance, uint32_t width);

/* Finds copies in a small image and writes it with one set of codes. */
void wt_write_small(wt_bits *b, const uint32_t *pixels, uint32_t width, uint32_t height);

typedef struct wt_prefix {
    uint32_t symbol, extra_bits, extra;
} wt_prefix;

/* Splits a length or the code of a distance into a symbol and bits. */
static inline wt_prefix wt_prefix_of(uint32_t value) {
    if (value <= 4U) {
        return (wt_prefix){value - 1U, 0, 0};
    }
    uint32_t v = value - 1U;
    uint32_t top = 31U - (uint32_t)__builtin_clz(v);
    uint32_t half = (v >> (top - 1U)) & 1U;
    return (wt_prefix){2U * top + half, top - 1U, v & ((1U << (top - 1U)) - 1U)};
}

#endif
