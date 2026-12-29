#include "webp.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "predict.h"

enum {
    MOST_SIDE = 16383,
    MOST_COLOURS = 256,
    PLACE_BITS = 11,
};

typedef struct palette {
    uint32_t count;
    uint32_t colour[MOST_COLOURS];
    uint32_t key[1 << PLACE_BITS];
    uint16_t place[1 << PLACE_BITS]; /* index + 1, 0 for none */
} palette;

static uint32_t *palette_place(palette *l, uint32_t p, uint32_t *at) {
    uint32_t h = p * 0x9E3779B1U >> (32 - PLACE_BITS);
    while (l->place[h] != 0U && l->key[h] != p) {
        h = (h + 1U) & ((1U << PLACE_BITS) - 1U);
    }
    *at = h;
    return &l->key[h];
}

static bool collect_colours(palette *l, const uint32_t *p, uint32_t size) {
    uint32_t before = ~p[0];
    for (uint32_t i = 0; i < size; ++i) {
        if (p[i] == before) {
            continue;
        }
        before = p[i];
        uint32_t h = 0;
        palette_place(l, before, &h);
        if (l->place[h] == 0U) {
            if (l->count == MOST_COLOURS) {
                return false;
            }
            l->colour[l->count++] = before;
            l->key[h] = before;
            l->place[h] = (uint16_t)l->count;
        }
    }
    return true;
}

static int by_value(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static uint32_t minus(uint32_t a, uint32_t b) {
    uint32_t odd = 0xFF00FF00U;
    return (((a | ~odd) - (b & odd)) & odd) | (((a | odd) - (b & ~odd)) & ~odd);
}

static uint32_t without_green(uint32_t p) {
    uint32_t g = p >> 8U & 255U;
    return minus(p, g << 16U | g);
}

static int option(const char *name, int otherwise) {
    const char *text = getenv(name);
    return text != NULL ? atoi(text) : otherwise;
}

uint8_t *wt_write(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t channels, size_t *size) {
    if (width > MOST_SIDE || height > MOST_SIDE) {
        return NULL;
    }
    uint32_t count = width * height;
    uint32_t *p = malloc(((size_t)count + 16U) * 4U);
    bool has_alpha = false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *s = pixels + (size_t)i * channels;
        uint32_t a = channels == 4U ? s[3] : 255U;
        has_alpha = has_alpha || a != 255U;
        p[i] = a << 24U | (uint32_t)s[0] << 16U | (uint32_t)s[1] << 8U | s[2];
    }
    uint8_t *out = malloc((size_t)count * 5U + 65536U);
    wt_bits b = {.next = out + 20};
    wt_bits_put(&b, 0x2F, 8);
    wt_bits_put(&b, width - 1U, 14);
    wt_bits_put(&b, height - 1U, 14);
    wt_bits_put(&b, has_alpha, 1);
    wt_bits_put(&b, 0, 3);

    palette *l = calloc(1, sizeof *l);
    wt_tuning tuning = {.key_pixels = 4, .ways = (uint32_t)option("WAYS", 4), .lazy = option("LAZY", 1)};
    wt_coding coding = {.most_groups = (uint32_t)option("GROUPS", 24), .is_main = 1};
    if (option("PALETTE", 1) && collect_colours(l, p, count)) {
        qsort(l->colour, l->count, 4, by_value);
        for (uint32_t i = 0; i < l->count; ++i) {
            uint32_t h = 0;
            palette_place(l, l->colour[i], &h);
            l->place[h] = (uint16_t)(i + 1U);
        }
        uint32_t entries = l->count;
        if (option("WIDE", 0) && entries <= 16U) {
            entries = 17;
        }
        uint32_t delta[MOST_COLOURS + 8] = {0};
        for (uint32_t i = 0; i < l->count; ++i) {
            delta[i] = minus(l->colour[i], i != 0U ? l->colour[i - 1U] : 0U);
        }
        wt_bits_put(&b, 1U | 3U << 1U | (entries - 1U) << 3U, 11);
        wt_step only = {entries, 0, 0};
        wt_write_image(&b, delta, entries, 1, (wt_steps){&only, 1}, (wt_coding){0, 1, 0});
        uint32_t shift = entries <= 2U ? 3U : entries <= 4U ? 2U : entries <= 16U ? 1U : 0U;
        uint32_t across = (width + (1U << shift) - 1U) >> shift;
        uint32_t before = ~p[0];
        uint32_t index = 0;
        for (uint32_t y = 0; y < height; ++y) {
            const uint32_t *row = p + (size_t)y * width;
            uint32_t *to = p + (size_t)y * across;
            uint32_t packed = 0;
            uint32_t mask = (1U << shift) - 1U;
            for (uint32_t x = 0; x < width; ++x) {
                if (row[x] != before) {
                    before = row[x];
                    uint32_t h = 0;
                    palette_place(l, before, &h);
                    index = l->place[h] - 1U;
                }
                packed |= index << ((x & mask) << (3U - shift));
                if ((x & mask) == mask || x + 1U == width) {
                    to[x >> shift] = 0xFF000000U | packed << 8U;
                    packed = 0;
                }
            }
        }
        width = across;
        tuning.literal_bits = (uint32_t)option("LIT", 4);
        if (shift == 0U) {
            coding.cache_bits = 0;
        }
    } else {
        wt_bits_put(&b, 1U | 2U << 1U, 3);
        for (uint32_t i = 0; i < count; ++i) {
            p[i] = without_green(p[i]);
        }
        tuning.literal_bits = (uint32_t)option("LITC", 10);
        coding.cache_bits = 32;
        uint32_t tile_bits = (uint32_t)option("PTILE", 4);
        uint32_t across = (width + (1U << tile_bits) - 1U) >> tile_bits;
        uint32_t down = (height + (1U << tile_bits) - 1U) >> tile_bits;
        uint8_t *modes = malloc((size_t)across * down);
        if (option("GUESS", 1) && wt_choose_predictors(p, width, height, tile_bits, modes) > 0U) {
            wt_bits_put(&b, 1U | (tile_bits - 2U) << 3U, 6);
            uint32_t *map = malloc(((size_t)across * down + 8U) * sizeof *map);
            for (uint32_t t = 0; t < across * down; ++t) {
                map[t] = 0xFF000000U | (uint32_t)modes[t] << 8U;
            }
            wt_steps found = wt_find(map, across, down, (wt_tuning){3, 4, 4, 1});
            wt_write_image(&b, map, across, down, found, (wt_coding){0, 1, 0});
            free(found.at);
            free(map);
            uint32_t *left = malloc(((size_t)count + 16U) * 4U);
            wt_predict(p, width, height, tile_bits, modes, left);
            free(p);
            p = left;
        }
        free(modes);
        tuning.key_pixels = 2;
    }
    wt_bits_put(&b, 0, 1);
    wt_steps steps = wt_find(p, width, height, tuning);
    wt_write_image(&b, p, width, height, steps, coding);
    wt_bits_put(&b, 0, 7);

    size_t body = (size_t)(b.next - out) - 20U;
    if ((body & 1U) != 0U) {
        out[20U + body] = 0;
    }
    uint32_t padded = (uint32_t)(body + (body & 1U));
    uint32_t riff = padded + 12U;
    uint32_t inner = (uint32_t)body;
    memcpy(out, "RIFF", 4);
    memcpy(out + 4, &riff, 4);
    memcpy(out + 8, "WEBPVP8L", 8);
    memcpy(out + 16, &inner, 4);
    *size = 20U + padded;
    free(steps.at);
    free(l);
    free(p);
    return out;
}
