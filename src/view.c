#include "view.h"

#include <stdlib.h>
#include <string.h>

#include "fresh.h"

enum {
    SMALL = 1 << 16, /* pixels of a picture that needs no sample */
    PARTS = 8, /* of a sample */
    PART_ROWS = 16,
    PART_WIDTH = 1024, /* at most */
};

/* A place that a sample may come from, and how many of its pixels differ from their neighbours. */
typedef struct part {
    uint32_t noise, x, y;
} part;

bool tab_view_open(tab_view *v, uint32_t width, uint32_t height) {
    *v = (tab_view){.width = width, .height = height, .size = width * height};
    const size_t words = tab_marks_words(v->size);
    const size_t pixels = (size_t)v->size + 2U * TAB_SPARE;
    v->marks.left = tab_large_open(2U * words * sizeof(uint64_t) + pixels * sizeof(uint32_t), &v->memory);
    if (v->marks.left == NULL) {
        return false;
    }
    v->marks.above = v->marks.left + words;
    v->pixels = (uint32_t *)(void *)(v->marks.above + words) + TAB_SPARE;
    memset(v->pixels - TAB_SPARE, 0, TAB_SPARE * sizeof *v->pixels);
    memset(v->pixels + v->size, 0, TAB_SPARE * sizeof *v->pixels);
    return true;
}

void tab_view_mark(tab_view *v, tab_pool *pool) {
    tab_mark(pool, v->pixels, v->width, v->height, v->marks);
}

void tab_view_close(tab_view *v) {
    free(v->memory);
    *v = (tab_view){0};
}

static int by_place(const part *a, const part *b) {
    return (a->y != b->y) ? ((a->y > b->y) ? 1 : -1) : (a->x > b->x) - (a->x < b->x);
}

static int by_noise(const void *a, const void *b) {
    const part *x = a;
    const part *y = b;
    return (x->noise != y->noise) ? ((x->noise > y->noise) ? 1 : -1) : by_place(x, y);
}

/* Counts only whole words of marks, which is near enough. */
static uint32_t noise_in(const tab_view *v, uint32_t x, uint32_t y, uint32_t width) {
    uint32_t noise = 0;
    for (uint32_t row = y; row < y + PART_ROWS; row += 2U) {
        const uint32_t from = (row * v->width + x) / 64U;
        for (uint32_t w = from; w < from + width / 64U; ++w) {
            noise += (uint32_t)__builtin_popcountll(~(v->marks.left[w] | v->marks.above[w]));
        }
    }
    return noise;
}

bool tab_view_sample(const tab_view *v, tab_pool *pool, tab_view *sample) {
    const uint32_t across = (v->width + PART_WIDTH - 1U) / PART_WIDTH;
    const uint32_t width = v->width / across;
    const uint32_t down = v->height / PART_ROWS;
    *sample = (tab_view){0};
    if (v->size <= SMALL || across * down <= 2U * PARTS) {
        return true;
    }
    part *parts = malloc((size_t)across * down * sizeof *parts);
    if (parts == NULL || !tab_view_open(sample, width, PARTS * PART_ROWS)) {
        free(parts);
        return false;
    }
    uint32_t count = 0;
    for (uint32_t y = 0; y < down; ++y) {
        for (uint32_t x = 0; x < across; ++x) {
            const uint32_t noise = noise_in(v, x * width, y * PART_ROWS, width);
            parts[count++] = (part){.noise = noise, .x = x * width, .y = y * PART_ROWS};
        }
    }
    qsort(parts, count, sizeof *parts, by_noise);
    for (uint32_t k = 0; k < PARTS; ++k) {
        const part p = parts[(uint64_t)count * (2U * k + 1U) / (2U * PARTS)];
        for (uint32_t y = 0; y < PART_ROWS; ++y) {
            memcpy(sample->pixels + (size_t)(k * PART_ROWS + y) * width, v->pixels + (size_t)(p.y + y) * v->width + p.x,
                   width * sizeof *v->pixels);
        }
    }
    free(parts);
    tab_view_mark(sample, pool);
    return true;
}
