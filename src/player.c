#include <stdlib.h>
#include <string.h>

#include "little.h"
#include "read.h"
#include "restore.h"

struct tabella_player {
    tab_container file;
    uint32_t threads;
    size_t memory; /* that may still be taken */
    tab_target out; /* but for where the pixels are */
    uint32_t *canvas; /* alpha at the top, then red, green and blue */
    uint32_t *over; /* a frame that is still to be laid over the canvas */
    size_t over_room;
    tabella_rectangle last; /* where the frame before is */
    bool is_last_cleared; /* before the next one */
    bool is_last_alone; /* all the rest of the canvas is transparent and black */
    bool has_begun;
    uint64_t now; /* when the next frame starts */
    tabella_status status; /* the first failure */
};

tabella_status tabella_player_open(const uint8_t *file, size_t size, const tabella_options *options,
                                   tabella_layout layout, tabella_player **player) {
    tab_target out = {0};
    if (file == NULL || player == NULL || !tab_target_describe(layout, &out)) {
        return TABELLA_BAD_ARGUMENT;
    }
    tab_container c;
    const tabella_status status = tab_container_open(file, size, &c);
    if (status != TABELLA_OK) {
        return status;
    }
    if (!tab_canvas_is_usual(&c)) {
        return TABELLA_TOO_LARGE;
    }
    const size_t pixels = (size_t)c.width * c.height;
    const size_t limit = tab_memory_limit(options, &c, 2U * sizeof(uint32_t));
    const size_t taken = sizeof(tabella_player) + pixels * sizeof(uint32_t);
    if (taken > limit) {
        return TABELLA_TOO_LARGE;
    }
    tabella_player *p = calloc(1, sizeof *p);
    if (p == NULL) {
        return TABELLA_NO_MEMORY;
    }
    p->file = c;
    p->threads = (options != NULL) ? options->threads : 0U;
    p->memory = limit - taken;
    p->out = out;
    p->canvas = calloc(pixels, sizeof *p->canvas);
    if (p->canvas == NULL) {
        tabella_player_close(p);
        return TABELLA_NO_MEMORY;
    }
    *player = p;
    return TABELLA_OK;
}

void tabella_player_close(tabella_player *p) {
    if (p != NULL) {
        free(p->canvas);
        free(p->over);
        free(p);
    }
}

static uint32_t *canvas_at(const tabella_player *p, uint32_t left, uint32_t top) {
    return p->canvas + (size_t)top * p->file.width + left;
}

static void clear(tabella_player *p, tabella_rectangle r) {
    for (uint32_t y = 0; y < r.height; ++y) {
        memset(canvas_at(p, r.left, r.top + y), 0, (size_t)r.width * sizeof *p->canvas);
    }
}

/*
 * A pixel that is neither opaque nor fully transparent, laid over another. The format gives the formula, and libwebp
 * the way to round, which others follow.
 */
static uint32_t blend(uint32_t over, uint32_t under) {
    const uint32_t alpha = over >> 24U;
    const uint32_t under_part = (under >> 24U) * (256U - alpha) >> 8U;
    const uint32_t both = alpha + under_part;
    const uint32_t scale = (1U << 24U) / both;
    uint32_t pixel = both << 24U;
    for (uint32_t shift = 0; shift < 24U; shift += 8U) {
        const uint32_t sum = (over >> shift & 255U) * alpha + (under >> shift & 255U) * under_part;
        pixel |= (sum * scale >> 24U) << shift;
    }
    return pixel;
}

static void lay_over(uint32_t *under, const uint32_t *over, uint32_t width) {
    for (uint32_t x = 0; x < width; ++x) {
        const uint32_t alpha = over[x] >> 24U;
        if (alpha == 255U) {
            under[x] = over[x];
        } else if (alpha != 0U) {
            under[x] = blend(over[x], under[x]);
        }
    }
}

/* Lays a frame over the canvas. Where the frame before was cleared, it takes its place instead. */
static void lay_frame_over(tabella_player *p, tabella_rectangle r) {
    const tabella_rectangle hole = p->is_last_cleared ? p->last : (tabella_rectangle){0};
    const uint32_t end = r.left + r.width;
    const uint32_t hole_end = hole.left + hole.width;
    const uint32_t from = (hole.left < r.left) ? r.left : (hole.left > end) ? end : hole.left;
    const uint32_t to = (hole_end < from) ? from : (hole_end > end) ? end : hole_end;
    for (uint32_t y = r.top; y < r.top + r.height; ++y) {
        const uint32_t *row = p->over + (size_t)(y - r.top) * r.width;
        uint32_t *canvas = canvas_at(p, 0, y);
        if (y < hole.top || y - hole.top >= hole.height) {
            lay_over(canvas + r.left, row, r.width);
            continue;
        }
        lay_over(canvas + r.left, row, from - r.left);
        memcpy(canvas + from, row + (from - r.left), (size_t)(to - from) * sizeof *canvas);
        lay_over(canvas + to, row + (to - r.left), end - to);
    }
}

static tabella_status make_room_over(tabella_player *p, size_t pixels) {
    if (pixels <= p->over_room) {
        return TABELLA_OK;
    }
    const size_t more = (pixels - p->over_room) * sizeof *p->over;
    if (more > p->memory) {
        return TABELLA_TOO_LARGE;
    }
    p->memory -= more;
    free(p->over);
    p->over = malloc(pixels * sizeof *p->over);
    p->over_room = (p->over != NULL) ? pixels : 0U;
    return (p->over != NULL) ? TABELLA_OK : TABELLA_NO_MEMORY;
}

static bool is_all(const tabella_player *p, tabella_rectangle r) {
    return r.width == p->file.width && r.height == p->file.height;
}

/*
 * Brings the canvas to what is shown with the next frame. RFC 9649 calls it a hint whether a lossless frame has alpha,
 * but here a full frame without it is not blended, whatever its alpha is: so do libwebp and the browsers that use it.
 */
static tabella_status show(tabella_player *p, const tab_frame *f) {
    const tabella_rectangle r = {f->left, f->top, f->coded.width, f->coded.height};
    const bool is_alone = !p->has_begun || (is_all(p, r) && (!f->is_blended || !f->coded.has_alpha)) ||
                          (p->is_last_cleared && (p->is_last_alone || is_all(p, p->last)));
    const bool is_over = f->is_blended && !is_alone;
    if (p->is_last_cleared) {
        clear(p, p->last);
    }
    tab_target t = {.width = r.width, .height = r.height, .bytes = 4, .is_blue_first = true};
    if (is_over) {
        const tabella_status status = make_room_over(p, (size_t)r.width * r.height);
        if (status != TABELLA_OK) {
            return status;
        }
        t.pixels = (uint8_t *)p->over;
        t.stride = (size_t)r.width * sizeof *p->over;
    } else {
        t.pixels = (uint8_t *)canvas_at(p, r.left, r.top);
        t.stride = (size_t)p->file.width * sizeof *p->canvas;
    }
    const tabella_status status = tab_read_coded(&f->coded, p->threads, p->memory, &t);
    for (uint32_t y = 0; y < r.height; ++y) {
        tab_little_pixels(is_over ? p->over + (size_t)y * r.width : canvas_at(p, r.left, r.top + y), r.width);
    }
    if (status == TABELLA_OK && is_over) {
        lay_frame_over(p, r);
    }
    p->last = r;
    p->is_last_alone = is_alone;
    p->is_last_cleared = f->is_cleared;
    p->has_begun = true;
    return status;
}

static tabella_rectangle join(tabella_rectangle a, tabella_rectangle b) {
    const uint32_t left = (a.left < b.left) ? a.left : b.left;
    const uint32_t top = (a.top < b.top) ? a.top : b.top;
    const uint32_t right = (a.left + a.width > b.left + b.width) ? a.left + a.width : b.left + b.width;
    const uint32_t bottom = (a.top + a.height > b.top + b.height) ? a.top + a.height : b.top + b.height;
    return (tabella_rectangle){.left = left, .top = top, .width = right - left, .height = bottom - top};
}

/* The next frame, without pixels behind the last one. A still picture is the only one of its file. */
static tabella_status find_frame(tabella_player *p, tab_frame *f) {
    if (p->file.is_animation) {
        return tab_container_next(&p->file, f);
    }
    *f = (tab_frame){0};
    if (!p->has_begun) {
        f->coded = p->file.still;
    }
    return TABELLA_OK;
}

tabella_status tabella_player_next(tabella_player *p, uint8_t *pixels, size_t stride, tabella_shown *shown) {
    if (p == NULL || pixels == NULL || shown == NULL || stride < (size_t)p->file.width * p->out.bytes) {
        return TABELLA_BAD_ARGUMENT;
    }
    if (p->status != TABELLA_OK) {
        return p->status;
    }
    tab_frame f;
    p->status = find_frame(p, &f);
    if (p->status != TABELLA_OK) {
        return p->status;
    }
    if (f.coded.pixels.at == NULL) {
        *shown = (tabella_shown){.is_end = true, .start = p->now};
        return TABELLA_OK;
    }
    const tabella_rectangle gone = p->last;
    const bool is_first = !p->has_begun;
    const bool has_gone = p->is_last_cleared;
    p->status = show(p, &f);
    if (p->status != TABELLA_OK) {
        return p->status;
    }
    tabella_rectangle changed = has_gone ? join(gone, p->last) : p->last;
    if (is_first) {
        changed = (tabella_rectangle){.width = p->file.width, .height = p->file.height};
    }
    for (uint32_t y = changed.top; y < changed.top + changed.height; ++y) {
        tab_store_row(canvas_at(p, changed.left, y), changed.width, p->out.bytes, p->out.is_blue_first,
                      p->out.is_opaque, pixels + y * stride + (size_t)changed.left * p->out.bytes);
    }
    *shown = (tabella_shown){.start = p->now, .milliseconds = f.milliseconds, .changed = changed};
    p->now += f.milliseconds;
    return TABELLA_OK;
}
