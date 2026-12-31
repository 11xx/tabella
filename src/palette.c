#include "palette.h"

#include <stdlib.h>

#include "stream_out.h"

enum {
    LEAST_COLOURS = TAB_PACKED_COLOURS + 1,
};

static uint32_t palette_find(const tab_palette *l, uint32_t pixel) {
    uint32_t h = pixel * 0x9E3779B1U >> (32 - TAB_PLACE_BITS);
    while (l->place[h] != 0U && l->key[h] != pixel) {
        h = (h + 1U) & ((1U << TAB_PLACE_BITS) - 1U);
    }
    return h;
}

static int by_value(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a;
    const uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static void sort_palette(tab_palette *l) {
    qsort(l->colours, l->count, sizeof *l->colours, by_value);
    for (uint32_t i = 0; i < l->count; ++i) {
        l->place[palette_find(l, l->colours[i])] = i + 1U;
    }
}

bool tab_palette_fill(tab_palette *l, const uint32_t *p, tab_marks marks, uint32_t size) {
    for (uint32_t w = 0; w * 64U < size; ++w) {
        for (uint64_t edges = ~marks.left[w]; edges != 0U; edges &= edges - 1U) {
            const uint32_t i = w * 64U + (uint32_t)__builtin_ctzll(edges);
            if (i >= size) {
                break;
            }
            const uint32_t h = palette_find(l, p[i]);
            if (l->place[h] != 0U) {
                continue;
            }
            if (l->count == TAB_MOST_COLOURS) {
                return false;
            }
            l->colours[l->count++] = p[i];
            l->key[h] = p[i];
            l->place[h] = l->count;
        }
    }
    sort_palette(l);
    return true;
}

static uint32_t minus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a | ~odd) - (b & odd)) & odd) | (((a | odd) - (b & ~odd)) & ~odd);
}

uint32_t tab_palette_index(const void *context, uint32_t pixel) {
    const tab_palette *l = context;
    return 0xFF000000U | (l->place[palette_find(l, pixel)] - 1U) << 8U;
}

bool tab_palette_write(tab_out *o, const tab_palette *l, bool is_packed) {
    uint32_t deltas[TAB_MOST_COLOURS + 4] = {0};
    for (uint32_t i = 0; i < l->count; ++i) {
        deltas[i] = minus(l->colours[i], (i != 0U) ? l->colours[i - 1U] : 0U);
    }
    const uint32_t entries = (l->count < LEAST_COLOURS && !is_packed) ? LEAST_COLOURS : l->count;
    if (!tab_out_reserve(o, 8)) {
        return false;
    }
    tab_bits_put(&o->bits, 1U | 3U << 1U | (entries - 1U) << 3U, 11);
    return tab_write_small(o, deltas, entries, 1);
}

uint32_t tab_palette_pack_bits(const tab_palette *l) {
    return (l->count <= 2U) ? 3U : (l->count <= 4U) ? 2U : 1U;
}

void tab_palette_pack_row(const tab_palette *l, const uint32_t *row, uint32_t width, uint32_t *out) {
    const uint32_t bits = tab_palette_pack_bits(l);
    const uint32_t each = 8U >> bits;
    const uint32_t in_one = 1U << bits;
    uint32_t last = row[0];
    uint32_t index = tab_palette_index(l, last);
    for (uint32_t x = 0; x < width; x += in_one) {
        uint32_t packed = 0xFF000000U;
        for (uint32_t k = 0; k < in_one && x + k < width; ++k) {
            if (row[x + k] != last) {
                last = row[x + k];
                index = tab_palette_index(l, last);
            }
            packed |= index << (k * each);
        }
        out[x >> bits] = packed;
    }
}
