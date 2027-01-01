#include "changes.h"

#include <string.h>

#include "little.h"

enum {
    BAND = 16, /* rows that a thread takes at a time */
    MOST_BANDS = (TABELLA_MOST_SIDE_WRITTEN + BAND - 1) / BAND,
};

typedef struct extent {
    uint32_t left, right; /* right is behind the last one, and 0 if there is none */
    uint32_t top, bottom;
    bool has_holes;
} extent;

typedef struct comparing {
    const uint32_t *now;
    const uint32_t *before;
    uint32_t width, height;
    extent bands[MOST_BANDS];
} comparing;

static void compare_task(void *context, uint32_t worker, uint32_t index) {
    comparing *c = context;
    (void)worker;
    const uint32_t end = (c->height - index * BAND < BAND) ? c->height : (index + 1U) * BAND;
    extent e = {.left = c->width, .top = c->height};
    for (uint32_t y = index * BAND; y < end; ++y) {
        const uint32_t *n = c->now + (size_t)y * c->width;
        const uint32_t *b = c->before + (size_t)y * c->width;
        if (memcmp(n, b, c->width * sizeof *n) == 0) {
            continue;
        }
        uint32_t first = 0;
        while (n[first] == b[first]) {
            first += 1U;
        }
        uint32_t last = c->width;
        while (n[last - 1U] == b[last - 1U]) {
            last -= 1U;
        }
        e.left = (first < e.left) ? first : e.left;
        e.right = (last > e.right) ? last : e.right;
        e.top = (y < e.top) ? y : e.top;
        e.bottom = y + 1U;
        for (uint32_t x = first; x < last && !e.has_holes; ++x) {
            e.has_holes = n[x] != b[x] && tab_little32(n[x]) >> 24U != 255U;
        }
    }
    c->bands[index] = e;
}

tab_change_box tab_find_changes(tab_pool *pool, const uint32_t *now, const uint32_t *before, uint32_t width,
                                uint32_t height) {
    comparing c;
    c.now = now;
    c.before = before;
    c.width = width;
    c.height = height;
    const uint32_t bands = (height + BAND - 1U) / BAND;
    tab_pool_run(pool, bands, compare_task, &c);
    extent all = {.left = width, .top = height};
    for (uint32_t i = 0; i < bands; ++i) {
        const extent *e = &c.bands[i];
        if (e->right != 0U) {
            all.left = (e->left < all.left) ? e->left : all.left;
            all.right = (e->right > all.right) ? e->right : all.right;
            all.top = (e->top < all.top) ? e->top : all.top;
            all.bottom = e->bottom;
            all.has_holes = all.has_holes || e->has_holes;
        }
    }
    if (all.right == 0U) {
        return (tab_change_box){0};
    }
    all.left &= ~1U;
    all.top &= ~1U;
    return (tab_change_box){
        .box = {.left = all.left, .top = all.top, .width = all.right - all.left, .height = all.bottom - all.top},
        .has_holes = all.has_holes,
    };
}

bool tab_is_hidden(uint32_t pixel) {
    return pixel != 0U && tab_little32(pixel) >> 24U == 0U;
}

bool tab_cut_out(const uint32_t *now, const uint32_t *before, uint32_t width, tabella_rectangle box, uint32_t *part) {
    for (uint32_t y = 0; y < box.height; ++y) {
        const size_t row = (size_t)(box.top + y) * width + box.left;
        uint32_t *to = part + (size_t)y * box.width;
        for (uint32_t x = 0; x < box.width; ++x) {
            const bool is_new = now[row + x] != before[row + x];
            if (!is_new && tab_is_hidden(now[row + x])) {
                return false;
            }
            to[x] = is_new ? now[row + x] : 0U;
        }
    }
    return true;
}

uint64_t tab_count_edges(const uint32_t *pixels, uint32_t stride, uint32_t width, uint32_t height) {
    uint64_t edges = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t *p = pixels + (size_t)y * stride;
        const uint32_t *above = (y != 0U) ? p - stride : p;
        edges += (y == 0U || p[0] != above[0]) ? 1U : 0U;
        for (uint32_t x = 1; x < width; ++x) {
            edges += (p[x] != p[x - 1U]) & ((y == 0U) | (p[x] != above[x]));
        }
    }
    return edges;
}
