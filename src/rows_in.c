#include "rows_in.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <pthread.h>

#include "fresh.h"
#include "pool.h"

enum {
    BAND = 1 << 14, /* pixels that are read before they are restored, while they are still at hand */
    HANDED = 1 << 16, /* pixels that are handed to another thread at once */
    WINDOW = 2 * TAB_FARTHEST, /* coded pixels that are kept of a large picture */
    LEAST_SHARED = 1 << 19, /* pixels for which it pays to start another thread */
    LEAST_FRESH = 1 << 20, /* bytes for which it pays to start a thread that only finds memory */
    SPARE = 16, /* pixels behind those of a row */
};

const tab_paint tab_as_coded = {.is_coded = true, .bytes = 4, .red_at = 16, .green_at = 8, .alpha_at = 24};

/*
 * Whether pixels can be stored for good as soon as they are read, so that copies are made among stored ones. A cache
 * needs coded pixels, which have to follow from the stored ones; if alpha is lost, it has to be 255. Nothing follows from
 * green alone.
 */
static bool is_direct(const tab_rows *r) {
    const tab_changes *c = r->changes;
    const bool has_cache = r->stream->cache_bits != 0U;
    if (r->target->bytes == 1U || c->count > 1U ||
        (c->count == 1U && c->at[0].kind != TAB_GREEN &&
         (c->at[0].kind != TAB_COLOURS || c->at[0].bits != 0U || has_cache))) {
        return false;
    }
    for (uint32_t i = 0; has_cache && r->target->is_opaque && i < r->stream->groups.count; ++i) {
        if (!r->stream->groups.at[i].has_one_alpha) {
            return false;
        }
    }
    return true;
}

typedef struct whole {
    tab_rows *r;
    const tab_paint *paint;
    uint8_t *out;
    size_t size; /* bytes */
    tab_result result;
    atomic_bool is_read; /* or broken, and needs no more memory */
} whole;

static tab_result read_whole(whole *w) {
    tab_span span = {.next = w->out, .end = w->out + w->size};
    const tab_stream *s = w->r->stream;
    return tab_read_pixels(&w->r->in, s, w->paint, w->r->cache, &span, s->width * s->height);
}

/* The first task reads, and the others see to it that there is memory. */
static void whole_task(void *context, uint32_t worker, uint32_t index) {
    whole *w = context;
    (void)worker;
    if (index == 0U) {
        w->result = read_whole(w);
        atomic_store_explicit(&w->is_read, true, memory_order_relaxed);
        return;
    }
    if (atomic_load_explicit(&w->is_read, memory_order_relaxed)) {
        return;
    }
    const size_t from = (size_t)index * TAB_FRESH_STEP;
    tab_freshen(w->out + from, (w->size - from < TAB_FRESH_STEP) ? w->size - from : TAB_FRESH_STEP);
}

static tab_result read_whole_shared(tab_rows *r, const tab_paint *paint, uint8_t *out) {
    whole w = {.r = r, .paint = paint, .out = out};
    w.size = (size_t)r->stream->width * r->stream->height * paint->bytes;
    if (r->threads > 1U && w.size >= LEAST_FRESH && tab_is_fresh(out, w.size)) {
        tab_pool *pool = tab_pool_open(2);
        if (pool != NULL && tab_pool_threads(pool) > 1U) {
            tab_pool_run(pool, (uint32_t)((w.size + TAB_FRESH_STEP - 1U) / TAB_FRESH_STEP), whole_task, &w);
            tab_pool_close(pool);
            return w.result;
        }
        tab_pool_close(pool);
    }
    return read_whole(&w);
}

static tab_result read_directly(tab_rows *r) {
    const tab_target *t = r->target;
    tab_paint paint = {
        .bytes = t->bytes,
        .adds_green = r->changes->count == 1U,
        .red_at = t->is_blue_first ? 16 : 0,
        .green_at = 8,
        .blue_at = t->is_blue_first ? 0 : 16,
        .alpha_at = t->is_opaque ? 32 : 24,
        .always = t->is_opaque ? 0xFF000000U : 0U,
    };
    uint32_t colours[256];
    if (r->changes->count == 1U && r->changes->at[0].kind == TAB_COLOURS) {
        paint.adds_green = false;
        for (uint32_t i = 0; i < 256U; ++i) {
            colours[i] = tab_paint_of(&paint, r->changes->at[0].data[i]);
        }
        paint.colours = colours;
    }
    const size_t row = (size_t)t->width * t->bytes;
    if (t->stride == row || t->height == 1U) {
        return read_whole_shared(r, &paint, t->pixels);
    }
    if (row * t->height > r->memory) {
        return TAB_UNFIT; /* to restore from a window takes less */
    }
    uint8_t *packed = malloc(row * t->height);
    if (packed == NULL) {
        return TAB_NO_MEMORY;
    }
    const tab_result result = read_whole_shared(r, &paint, packed);
    for (uint32_t y = 0; result == TAB_FINE && y < t->height; ++y) {
        memcpy(t->pixels + y * t->stride, packed + y * row, row);
    }
    free(packed);
    return result;
}

/* Restoring goes on in step with reading: in the same thread, or some rows behind it in another. */
typedef struct restoring {
    const tab_rows *r;
    uint32_t *window; /* the coded pixels that are kept */
    size_t room; /* pixels in window */
    tab_span span;
    const uint32_t *coded; /* those of row y, which is the next to be restored */
    uint32_t y;
    uint32_t *row;
    tab_result result; /* of reading */
    pthread_mutex_t lock; /* guards what follows, and hands over the rows */
    pthread_cond_t has_more;
    pthread_cond_t has_caught_up;
    uint32_t ready; /* rows that are read */
    uint32_t restored;
    bool is_shared, is_over;
} restoring;

static void store_greens(const uint32_t *row, uint32_t width, uint8_t *out) {
    for (uint32_t x = 0; x < width; ++x) {
        out[x] = (uint8_t)(row[x] >> 8U);
    }
}

static void restore_rows(restoring *o, uint32_t end) {
    const tab_target *t = o->r->target;
    const uint32_t width = o->r->stream->width;
    for (; o->y < end; ++o->y, o->coded += width) {
        memcpy(o->row, o->coded, (size_t)width * sizeof *o->row);
        tab_restore_row(o->r->changes, o->y, o->row);
        uint8_t *out = t->pixels + o->y * t->stride;
        if (t->bytes == 1U) {
            store_greens(o->row, t->width, out);
        } else {
            tab_store_row(o->row, t->width, t->bytes, t->is_blue_first, t->is_opaque, out);
        }
    }
}

/* Lets rows up to end be restored. */
static void hand_over(restoring *o, uint32_t end) {
    if (!o->is_shared) {
        restore_rows(o, end);
        return;
    }
    const uint32_t width = o->r->stream->width;
    if ((uint64_t)(end - o->ready) * width >= HANDED || end == o->r->stream->height) {
        pthread_mutex_lock(&o->lock);
        o->ready = end;
        pthread_cond_signal(&o->has_more);
        pthread_mutex_unlock(&o->lock);
    }
}

/* Makes room for more pixels behind those that can still be copied, or are not restored yet. */
static void slide(restoring *o) {
    if (o->is_shared) {
        pthread_mutex_lock(&o->lock);
        while (o->restored < o->ready) {
            pthread_cond_wait(&o->has_caught_up, &o->lock);
        }
    }
    const uint32_t *next = (const uint32_t *)(const void *)o->span.next;
    const uint32_t *from = (next - o->coded > TAB_FARTHEST) ? o->coded : next - TAB_FARTHEST;
    const size_t kept = (size_t)(next - from);
    memmove(o->window, from, kept * sizeof *o->window);
    o->coded = o->window + (o->coded - from);
    o->span.next = (uint8_t *)(o->window + kept);
    if (o->is_shared) {
        pthread_mutex_unlock(&o->lock);
    }
}

static void read_all(restoring *o) {
    const tab_stream *s = o->r->stream;
    tab_in in = o->r->in;
    const size_t size = (size_t)s->width * s->height;
    const uint32_t band = (s->width < BAND) ? BAND / s->width : 1U;
    const size_t most = (size_t)band * s->width + TAB_LONGEST + SPARE;
    for (uint32_t y = 0; o->result == TAB_FINE && y < s->height;) {
        y = (s->height - y < band) ? s->height : y + band;
        if (o->room < size && (size_t)(o->span.end - o->span.next) / sizeof *o->window < most) {
            slide(o);
        }
        if (o->span.done < y * s->width) {
            o->result = tab_read_pixels(&in, s, &tab_as_coded, o->r->cache, &o->span, y * s->width);
        }
        if (o->result == TAB_FINE) {
            hand_over(o, y);
        }
    }
}

/* What is read is taken from another thread. */
static void restore_all(restoring *o) {
    pthread_mutex_lock(&o->lock);
    for (;;) {
        while (o->restored == o->ready && !o->is_over) {
            pthread_cond_wait(&o->has_more, &o->lock);
        }
        const uint32_t end = o->ready;
        if (o->restored == end) {
            break;
        }
        pthread_mutex_unlock(&o->lock);
        restore_rows(o, end);
        pthread_mutex_lock(&o->lock);
        o->restored = end;
        pthread_cond_signal(&o->has_caught_up);
    }
    pthread_mutex_unlock(&o->lock);
}

static void share_task(void *context, uint32_t worker, uint32_t index) {
    restoring *o = context;
    (void)worker;
    if (index == 1U) {
        restore_all(o);
        return;
    }
    read_all(o);
    pthread_mutex_lock(&o->lock);
    o->is_over = true;
    pthread_cond_signal(&o->has_more);
    pthread_mutex_unlock(&o->lock);
}

static tab_result read_and_restore(tab_rows *r) {
    const size_t size = (size_t)r->stream->width * r->stream->height;
    const size_t room = (size < WINDOW) ? size : WINDOW;
    const size_t row = (size_t)r->target->width + SPARE;
    if ((room + row) * sizeof(uint32_t) > r->memory) {
        return TAB_FULL;
    }
    restoring o = {.r = r, .window = malloc(room * sizeof *o.window), .room = room, .row = malloc(row * sizeof *o.row)};
    o.coded = o.window;
    o.result = (o.window != NULL && o.row != NULL) ? TAB_FINE : TAB_NO_MEMORY;
    if (o.result == TAB_FINE) {
        o.span = (tab_span){.next = (uint8_t *)o.window, .end = (uint8_t *)o.window + room * sizeof *o.window};
    }
    tab_pool *pool = NULL;
    if (o.result == TAB_FINE && r->threads > 1U && size >= LEAST_SHARED) {
        pool = tab_pool_open(2);
        o.is_shared = pool != NULL && tab_pool_threads(pool) > 1U;
    }
    if (o.is_shared) {
        pthread_mutex_init(&o.lock, NULL);
        pthread_cond_init(&o.has_more, NULL);
        pthread_cond_init(&o.has_caught_up, NULL);
        tab_pool_run(pool, 2, share_task, &o);
        pthread_cond_destroy(&o.has_caught_up);
        pthread_cond_destroy(&o.has_more);
        pthread_mutex_destroy(&o.lock);
    } else if (o.result == TAB_FINE) {
        read_all(&o);
    }
    tab_pool_close(pool);
    free(o.row);
    free(o.window);
    return o.result;
}

tab_result tab_read_rows(tab_rows *r) {
    const tab_in begin = r->in;
    memset(r->cache, 0, sizeof *r->cache << TAB_MOST_CACHE_BITS);
    if (is_direct(r)) {
        const tab_result result = read_directly(r);
        if (result != TAB_UNFIT) {
            return result;
        }
        r->in = begin;
        memset(r->cache, 0, sizeof *r->cache << TAB_MOST_CACHE_BITS);
    }
    return read_and_restore(r);
}
