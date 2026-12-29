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
    uint32_t ways;
    int lazy;
} wt_tuning;

/* Finds copies in width * height pixels of 32 bits. */
wt_steps wt_find(const uint32_t *pixels, uint32_t width, uint32_t height, wt_tuning tuning);

typedef struct wt_coding {
    uint32_t cache_bits;  /* 0 for none; 32 to let it choose */
    uint32_t most_groups; /* 1 for one set of codes */
    int is_main;
} wt_coding;

/* Writes an image of the stream: how it is coded, its codes and its pixels. */
void wt_write_image(wt_bits *b, const uint32_t *pixels, uint32_t width, uint32_t height, wt_steps steps,
                    wt_coding coding);

uint32_t wt_distance_code(uint32_t distance, uint32_t width);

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
