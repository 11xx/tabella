#include <stdlib.h>
#include <string.h>

#include "changes.h"
#include "container_out.h"
#include "little.h"
#include "write.h"

enum {
    MOST_MILLISECONDS = (1 << 24) - 1, /* that one frame can last */
    USUAL_FULL_MILLISECONDS = 10000,
    MOST_CUT = 95, /* percent of the edges that transparent pixels have to leave, to be worth their alpha */
    TIME_AT = 12, /* in a frame's chunk */
    BITS_AT = 15,
    IS_CLEARED = 1,
    IS_NOT_BLENDED = 2,
};

#define MOST_FILE ((uint64_t)1 << 32U)

struct tabella_animation_writer {
    tabella_animation animation;
    tabella_extras extras; /* what comes behind the frames, in memory of its own */
    uint8_t *notes;
    tab_pool *pool;
    uint32_t *shown; /* the picture before; both as bytes of blue, green, red and alpha */
    uint32_t *next;
    uint32_t *part; /* of a picture, as it is written */
    tab_out out;
    size_t frame; /* where the content of the last frame's chunk begins, 0 before the first one */
    tabella_rectangle last; /* where that frame is */
    uint32_t milliseconds; /* that it lasts */
    uint64_t since_full; /* milliseconds that have passed since the last full frame began */
    bool is_finished;
    tabella_status status; /* the first failure */
};

/* Keeps EXIF and XMP, which stand at the end of the file. */
static bool keep_notes(tabella_animation_writer *w, const tabella_extras *e) {
    if (e == NULL || e->exif_size + e->xmp_size == 0U) {
        return true;
    }
    w->notes = malloc(e->exif_size + e->xmp_size);
    if (w->notes == NULL) {
        return false;
    }
    if (e->exif_size != 0U) {
        memcpy(w->notes, e->exif, e->exif_size);
    }
    if (e->xmp_size != 0U) {
        memcpy(w->notes + e->exif_size, e->xmp, e->xmp_size);
    }
    w->extras = (tabella_extras){
        .exif = w->notes,
        .exif_size = e->exif_size,
        .xmp = w->notes + e->exif_size,
        .xmp_size = e->xmp_size,
    };
    return true;
}

tabella_status tabella_animation_writer_open(const tabella_animation *animation, const tabella_options *options,
                                             tabella_animation_writer **writer) {
    if (animation == NULL || writer == NULL || animation->width == 0U || animation->height == 0U ||
        animation->loops > TABELLA_MOST_LOOPS) {
        return TABELLA_BAD_ARGUMENT;
    }
    const tabella_extras *extras = (options != NULL) ? options->extras : NULL;
    const tabella_status status = tab_extras_check(extras);
    if (status != TABELLA_OK) {
        return status;
    }
    if (animation->width > TABELLA_MOST_SIDE_WRITTEN || animation->height > TABELLA_MOST_SIDE_WRITTEN) {
        return TABELLA_TOO_LARGE;
    }
    tabella_animation_writer *w = calloc(1, sizeof *w);
    if (w == NULL) {
        return TABELLA_NO_MEMORY;
    }
    const uint32_t pixels = animation->width * animation->height;
    w->animation = *animation;
    if (w->animation.full_milliseconds == 0U) {
        w->animation.full_milliseconds = USUAL_FULL_MILLISECONDS;
    }
    w->pool = tab_write_pool(options, pixels);
    w->shown = malloc((size_t)pixels * sizeof *w->shown);
    w->next = malloc((size_t)pixels * sizeof *w->next);
    w->part = malloc((size_t)pixels * sizeof *w->part);
    if (w->pool != NULL && w->shown != NULL && w->next != NULL && w->part != NULL && keep_notes(w, extras)) {
        tab_extended_begin(&w->out, animation->width, animation->height, extras);
        tab_extended_say(&w->out, TAB_IS_ANIMATION);
        const size_t start = tab_chunk_begin(&w->out, "ANIM");
        tab_out_number(&w->out, 0, 4);
        tab_out_number(&w->out, animation->loops, 2);
        tab_chunk_end(&w->out, start);
    } else {
        w->out.has_failed = true;
    }
    if (w->out.has_failed) {
        tabella_animation_writer_close(w);
        return TABELLA_NO_MEMORY;
    }
    *writer = w;
    return TABELLA_OK;
}

void tabella_animation_writer_close(tabella_animation_writer *w) {
    if (w != NULL) {
        tab_pool_close(w->pool);
        free(w->notes);
        free(w->shown);
        free(w->next);
        free(w->part);
        free(w->out.start);
        free(w);
    }
}

static void set_time(tabella_animation_writer *w, uint32_t milliseconds) {
    w->milliseconds = milliseconds;
    for (uint32_t i = 0; i < 3U && !w->out.has_failed; ++i) {
        w->out.start[w->frame + TIME_AT + i] = (uint8_t)(milliseconds >> (8U * i));
    }
}

/* Writes a frame from pixels that follow each other in rows of a stride, in pixels too. Its time comes later. */
static void write_frame(tabella_animation_writer *w, tabella_rectangle r, const uint32_t *pixels, uint32_t stride,
                        bool is_blended) {
    tab_out *o = &w->out;
    const size_t frame = tab_chunk_begin(o, "ANMF");
    tab_out_number(o, r.left / 2U, 3);
    tab_out_number(o, r.top / 2U, 3);
    tab_out_number(o, r.width - 1U, 3);
    tab_out_number(o, r.height - 1U, 3);
    tab_out_number(o, 0, 3);
    tab_out_number(o, is_blended ? 0U : IS_NOT_BLENDED, 1);
    const tabella_picture picture = {
        .pixels = (const uint8_t *)pixels,
        .stride = (size_t)stride * sizeof *pixels,
        .width = r.width,
        .height = r.height,
        .layout = TABELLA_BGRA,
    };
    const size_t start = tab_chunk_begin(o, "VP8L");
    if (tab_write_pixels(w->pool, &picture, o)) {
        tab_extended_say(o, TAB_HAS_ALPHA);
    }
    tab_chunk_end(o, start);
    tab_chunk_end(o, frame);
    w->frame = frame;
    w->last = r;
    w->milliseconds = 0;
}

/* Writes a part of the next picture, over what is shown or in its place. */
static void write_part(tabella_animation_writer *w, tab_change_box c) {
    const uint32_t width = w->animation.width;
    const uint32_t *corner = w->next + (size_t)c.box.top * width + c.box.left;
    if (!c.has_holes && tab_cut_out(w->next, w->shown, width, c.box, w->part)) {
        const uint64_t cut = tab_count_edges(w->part, c.box.width, c.box.width, c.box.height);
        const uint64_t all = tab_count_edges(corner, width, c.box.width, c.box.height);
        if (cut * 100U <= all * MOST_CUT) {
            write_frame(w, c.box, w->part, c.box.width, true);
            return;
        }
    }
    write_frame(w, c.box, corner, width, false);
}

/*
 * Writes what new holes in the picture need. Either new pixels take the place of old ones, or the place of the last
 * frame becomes transparent first, so that fewer are new.
 */
static void write_holes(tabella_animation_writer *w, tab_change_box c) {
    const uint32_t width = w->animation.width;
    const uint32_t height = w->animation.height;
    const uint32_t *corner = w->next + (size_t)c.box.top * width + c.box.left;
    const uint64_t cost = tab_count_edges(corner, width, c.box.width, c.box.height);
    for (uint32_t y = 0; y < w->last.height; ++y) {
        memset(w->shown + (size_t)(w->last.top + y) * width + w->last.left, 0, w->last.width * sizeof *w->shown);
    }
    tab_change_box left = tab_find_changes(w->pool, w->next, w->shown, width, height);
    if (left.box.width == 0U) { /* a frame has to follow all the same */
        left.box = (tabella_rectangle){.width = 1, .height = 1};
    }
    corner = w->next + (size_t)left.box.top * width + left.box.left;
    if (tab_count_edges(corner, width, left.box.width, left.box.height) < cost) {
        if (!w->out.has_failed) {
            w->out.start[w->frame + BITS_AT] |= IS_CLEARED;
        }
        write_part(w, left);
    } else {
        write_part(w, c);
    }
}

static void write_next(tabella_animation_writer *w) {
    const uint32_t width = w->animation.width;
    const uint32_t height = w->animation.height;
    tab_change_box c = {0};
    if (w->frame != 0U) {
        c = tab_find_changes(w->pool, w->next, w->shown, width, height);
        if (c.box.width == 0U) {
            return;
        }
    }
    if (w->frame == 0U || w->since_full >= w->animation.full_milliseconds) {
        write_frame(w, (tabella_rectangle){.width = width, .height = height}, w->next, width, false);
        w->since_full = 0;
    } else if (c.has_holes) {
        tab_extended_say(&w->out, TAB_HAS_ALPHA); /* also where the holes are only what a cleared frame leaves */
        write_holes(w, c);
    } else {
        write_part(w, c);
    }
}

/* Lets the last frame last longer. When it cannot, a frame that changes nothing goes on. */
static void add_time(tabella_animation_writer *w, uint32_t milliseconds) {
    w->since_full += milliseconds;
    while (milliseconds > MOST_MILLISECONDS - w->milliseconds) {
        milliseconds -= MOST_MILLISECONDS - w->milliseconds;
        set_time(w, MOST_MILLISECONDS);
        const uint32_t first = w->next[0];
        const bool is_blended = !tab_is_hidden(first);
        const uint32_t pixel = is_blended ? 0U : first;
        write_frame(w, (tabella_rectangle){.width = 1, .height = 1}, &pixel, 1, is_blended);
    }
    set_time(w, w->milliseconds + milliseconds);
}

tabella_status tabella_animation_writer_add(tabella_animation_writer *w, const tabella_picture *picture,
                                            uint32_t milliseconds) {
    if (w == NULL || w->is_finished) {
        return TABELLA_BAD_ARGUMENT;
    }
    if (w->status != TABELLA_OK) {
        return w->status;
    }
    const tabella_status status = tab_picture_check(picture);
    if (status != TABELLA_OK) {
        return status;
    }
    if (picture->width != w->animation.width || picture->height != w->animation.height) {
        return TABELLA_BAD_ARGUMENT;
    }
    (void)tab_take_pixels(w->pool, picture, w->next);
    tab_little_pixels(w->next, (size_t)picture->width * picture->height);
    write_next(w);
    add_time(w, milliseconds);
    uint32_t *shown = w->next;
    w->next = w->shown;
    w->shown = shown;
    const uint64_t size = tab_out_size(&w->out); /* never so large on machines of 32 bits */
    if (w->out.has_failed || size > MOST_FILE) {
        w->status = w->out.has_failed ? TABELLA_NO_MEMORY : TABELLA_TOO_LARGE;
    }
    return w->status;
}

tabella_status tabella_animation_writer_finish(tabella_animation_writer *w, uint8_t **file, size_t *size) {
    if (w == NULL || file == NULL || size == NULL || w->is_finished) {
        return TABELLA_BAD_ARGUMENT;
    }
    if (w->status != TABELLA_OK) {
        return w->status;
    }
    if (w->frame == 0U) {
        return TABELLA_BAD_ARGUMENT;
    }
    w->is_finished = true;
    return tab_file_end(&w->out, &w->extras, file, size);
}
