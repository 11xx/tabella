#include "webp.h"

#include <immintrin.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "predict.h"

enum {
    MOST_SIDE = 16383,
    LEAST_COLOURS = 17, /* with fewer, readers take several pixels for one */
    GUESS_TILE_BITS = 5,
    HEAD = 20,
};

/* Takes pixels as alpha, red, green and blue from the top. Returns whether any lets light through. */
static bool take_pixels(uint32_t *to, const uint8_t *from, uint32_t count, uint32_t channels) {
    uint32_t i = 0;
    if (channels == 4U) {
        const __m256i order = _mm256_setr_epi8(2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15, 2, 1, 0, 3, 6, 5,
                                               4, 7, 10, 9, 8, 11, 14, 13, 12, 15);
        __m256i all = _mm256_set1_epi32(-1);
        for (; i + 8U <= count; i += 8U) {
            __m256i p = _mm256_loadu_si256((const __m256i *)(const void *)(from + (size_t)i * 4U));
            all = _mm256_and_si256(all, p);
            _mm256_storeu_si256((__m256i *)(void *)(to + i), _mm256_shuffle_epi8(p, order));
        }
        uint32_t least = 255;
        for (; i < count; ++i) {
            const uint8_t *s = from + (size_t)i * 4U;
            least &= s[3];
            to[i] = (uint32_t)s[3] << 24U | (uint32_t)s[0] << 16U | (uint32_t)s[1] << 8U | s[2];
        }
        return least != 255U ||
               (~(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(all, _mm256_set1_epi8(-1))) & 0x88888888U) != 0U;
    }
    const __m256i order = _mm256_setr_epi8(2, 1, 0, -1, 5, 4, 3, -1, 8, 7, 6, -1, 11, 10, 9, -1, 2, 1, 0, -1, 5, 4, 3,
                                           -1, 8, 7, 6, -1, 11, 10, 9, -1);
    const __m256i opaque = _mm256_set1_epi32((int)0xFF000000U);
    for (; i + 10U <= count; i += 8U) {
        const uint8_t *s = from + (size_t)i * 3U;
        __m256i p = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)s)),
                                            _mm_loadu_si128((const __m128i *)(const void *)(s + 12)), 1);
        _mm256_storeu_si256((__m256i *)(void *)(to + i), _mm256_or_si256(_mm256_shuffle_epi8(p, order), opaque));
    }
    for (; i < count; ++i) {
        const uint8_t *s = from + (size_t)i * 3U;
        to[i] = 0xFF000000U | (uint32_t)s[0] << 16U | (uint32_t)s[1] << 8U | s[2];
    }
    return false;
}

/* Lists the colours of a picture. Fails when there are too many. */
static bool collect_colours(wt_palette *l, const uint32_t *p, const uint64_t *left, uint32_t size) {
    for (uint32_t w = 0; w * 64U < size; ++w) {
        for (uint64_t edges = ~left[w]; edges != 0U; edges &= edges - 1U) {
            uint32_t i = w * 64U + (uint32_t)__builtin_ctzll(edges);
            if (i >= size) {
                break;
            }
            uint32_t h = wt_palette_find(l, p[i]);
            if (l->place[h] == 0U) {
                if (l->count == WT_MOST_COLOURS) {
                    return false;
                }
                l->colour[l->count++] = p[i];
                l->key[h] = p[i];
                l->place[h] = l->count;
            }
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

static void subtract_green(uint32_t *p, uint32_t count) {
    const __m256i order = _mm256_setr_epi8(1, -1, 1, -1, 5, -1, 5, -1, 9, -1, 9, -1, 13, -1, 13, -1, 1, -1, 1, -1, 5,
                                           -1, 5, -1, 9, -1, 9, -1, 13, -1, 13, -1);
    for (uint32_t i = 0; i < count; i += 8U) { /* there is room behind the last pixel */
        __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(p + i));
        _mm256_storeu_si256((__m256i *)(void *)(p + i), _mm256_sub_epi8(v, _mm256_shuffle_epi8(v, order)));
    }
}

int wt_option(const char *name, int otherwise);

int wt_option(const char *name, int otherwise) {
    const char *text = getenv(name);
    return text != NULL ? atoi(text) : otherwise;
}

static void write_palette(wt_bits *b, wt_palette *l) {
    qsort(l->colour, l->count, 4, by_value);
    uint32_t delta[WT_MOST_COLOURS + 8] = {0};
    for (uint32_t i = 0; i < l->count; ++i) {
        l->place[wt_palette_find(l, l->colour[i])] = i + 1U;
        delta[i] = minus(l->colour[i], i != 0U ? l->colour[i - 1U] : 0U);
    }
    uint32_t entries = l->count < LEAST_COLOURS ? LEAST_COLOURS : l->count;
    wt_bits_put(b, 1U | 3U << 1U | (entries - 1U) << 3U, 11);
    wt_step only = {entries, 0, 0};
    wt_write_image(b, delta, entries, 1, (wt_steps){&only, 1}, (wt_coding){.most_groups = 1});
}

/* Says how tiles are guessed, and returns what that leaves of the pixels. NULL when no tile gains. */
static uint32_t *guess_tiles(wt_bits *b, const uint32_t *p, wt_marks marks, uint32_t width, uint32_t height,
                             uint32_t *share) {
    uint32_t across = (width + (1U << GUESS_TILE_BITS) - 1U) >> GUESS_TILE_BITS;
    uint32_t down = (height + (1U << GUESS_TILE_BITS) - 1U) >> GUESS_TILE_BITS;
    uint32_t tiles = across * down;
    uint8_t *modes = malloc(tiles);
    uint32_t *left = NULL;
    uint32_t guessed = wt_choose_predictors(p, marks, width, height, GUESS_TILE_BITS, modes);
    *share = guessed * 100U / tiles;
    if (guessed != 0U) {
        wt_bits_put(b, 1U | (GUESS_TILE_BITS - 2U) << 3U, 6);
        uint32_t *map = malloc(((size_t)tiles + 8U) * sizeof *map);
        for (uint32_t t = 0; t < tiles; ++t) {
            map[t] = 0xFF000000U | (uint32_t)modes[t] << 8U;
        }
        wt_write_small(b, map, across, down);
        free(map);
        left = malloc(((size_t)width * height + 16U) * 4U);
        wt_predict(p, width, height, GUESS_TILE_BITS, modes, left);
    }
    free(modes);
    return left;
}

uint8_t *wt_write(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t channels, size_t *size) {
    if (width > MOST_SIDE || height > MOST_SIDE) {
        return NULL;
    }
    uint32_t count = width * height;
    uint32_t *p = malloc(((size_t)count + 16U) * 4U);
    bool has_alpha = take_pixels(p, pixels, count, channels);
    uint8_t *out = malloc((size_t)count * 5U + 65536U);
    wt_bits b = {.next = out + HEAD};
    wt_bits_put(&b, 0x2FU | (uint64_t)(width - 1U) << 8U | (uint64_t)(height - 1U) << 22U | (uint64_t)has_alpha << 36U,
                40);

    wt_marks marks = wt_mark(p, width, height);
    wt_palette *l = calloc(1, sizeof *l);
    wt_tuning tuning = {.key_pixels = 4, .literal_bits = 4, .lazy = 1, .patience = 5, .stride = 8};
    wt_coding coding = {.most_groups = (uint32_t)wt_option("GROUPS", 24), .is_main = 1};
    if (collect_colours(l, p, marks.left, count)) {
        write_palette(&b, l);
        coding.palette = l;
    } else {
        wt_bits_put(&b, 1U | 2U << 1U, 3);
        subtract_green(p, count);
        tuning.literal_bits = (uint32_t)wt_option("LITC", 8);
        tuning.key_pixels = 2;
        uint32_t share = 0;
        uint32_t *left = guess_tiles(&b, p, marks, width, height, &share);
        if (left != NULL) {
            free(p);
            p = left;
            wt_marks_free(marks);
            marks = wt_mark(p, width, height);
        }
        if (share >= (uint32_t)wt_option("NOISY", 20)) {
            tuning.key_pixels = (uint32_t)wt_option("NKEY", 4);
            tuning.lazy = wt_option("NLAZY", 1);
            tuning.patience = (uint32_t)wt_option("PAT", 3);
            tuning.stride = (uint32_t)wt_option("STRIDE", 30);
            tuning.literal_bits = (uint32_t)wt_option("NLIT", 8);
        }
        coding.cache_bits = share < (uint32_t)wt_option("SHARE", 80) ? (uint32_t)wt_option("CACHE", 10) : 0U;
    }
    wt_bits_put(&b, 0, 1);
    wt_steps steps = wt_find(p, marks, width, height, tuning);
    wt_write_image(&b, p, width, height, steps, coding);
    wt_bits_put(&b, 0, 7);

    uint32_t body = (uint32_t)(b.next - out) - HEAD;
    uint32_t padded = body + (body & 1U);
    uint32_t riff = padded + 12U;
    out[HEAD + body] = 0;
    memcpy(out, "RIFF", 4);
    memcpy(out + 4, &riff, 4);
    memcpy(out + 8, "WEBPVP8L", 8);
    memcpy(out + 16, &body, 4);
    *size = HEAD + (size_t)padded;
    free(steps.at);
    free(l);
    wt_marks_free(marks);
    free(p);
    return out;
}
