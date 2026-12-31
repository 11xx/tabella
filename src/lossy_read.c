#include "lossy_read.h"

#include <stdatomic.h>
#include <stdlib.h>

#include <pthread.h>
#include <unistd.h>

#include "cpu.h"
#include "lossy_alpha.h"
#include "lossy_colours.h"
#include "lossy_edges.h"
#include "lossy_predict.h"
#include "pool.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    PAD = 32, /* bytes beside the rows of planes */
    ABOVE = 8, /* rows of luma, and half as many of chroma, that a band keeps from the one above */
    AT_ONCE = 8, /* blocks whose tokens are read before they are rebuilt, with one thread */
    USUAL_THREADS = 8,
    MOST_REBUILDING = 2, /* threads that find work while others read tokens, one for each stream */
    SPINS = 200,
};

/* So many for each thread make it worth its start. Tests let more threads work on small pictures. */
#ifndef TAB_THREAD_PIXELS
#define TAB_THREAD_PIXELS (1U << 18U)
#endif

/* Something that is counted while others wait for it. A thread that sleeps until then says for which number. */
typedef struct progress {
    _Atomic uint32_t done;
    _Atomic uint32_t wanted; /* the least number that wakes somebody, or 0 */
} progress;

/*
 * A row of large blocks. Each band has pixels of its own, with a copy of the last rows of the one above, which it
 * smooths together with its own. The numbers that are waited for only grow, also when the band is used again.
 */
typedef struct band {
    tab_lossy_block *blocks;
    int16_t *coefficients;
    uint8_t *planes[3]; /* the first pixels of the band itself; there are more rows above */
    uint8_t *floors[3]; /* the last row before smoothing, with a pixel before it and 4 behind */
    progress tokens, pixels; /* blocks that are done, in the picture up to here */
    progress rows; /* rows of blocks that are stored for good, in the picture up to here */
} band;

typedef struct job {
    const tab_coded *coded;
    const tab_target *to;
    uint32_t width, height;
    uint32_t per_row; /* what the numbers of done blocks grow by in a row */
    size_t strides[3];
    uint32_t threads;
    uint32_t band_count;
    band *bands;
    uint8_t *memory;
    size_t memory_left;
    uint8_t *modes; /* of the last small blocks, 4 for each large one */
    tab_lossy_near *near;
    uint8_t *alpha;
    progress mode_rows, alpha_rows;
    _Atomic int result; /* the first thing that went wrong, or TAB_FINE */
    pthread_mutex_t lock;
    pthread_cond_t moved;
    tab_lossy_head head;
} job;

static void fail(job *j, tab_result result) {
    int expected = TAB_FINE;
    pthread_mutex_lock(&j->lock);
    (void)atomic_compare_exchange_strong(&j->result, &expected, (int)result);
    pthread_cond_broadcast(&j->moved);
    pthread_mutex_unlock(&j->lock);
}

static void tell(job *j, progress *p, uint32_t done) {
    if (j->threads == 1U) {
        atomic_store_explicit(&p->done, done, memory_order_relaxed);
        return;
    }
    atomic_store(&p->done, done);
    const uint32_t wanted = atomic_load(&p->wanted);
    if (wanted != 0U && wanted <= done) {
        pthread_mutex_lock(&j->lock);
        atomic_store(&p->wanted, 0U);
        pthread_cond_broadcast(&j->moved);
        pthread_mutex_unlock(&j->lock);
    }
}

static bool has_failed(job *j) {
    return atomic_load_explicit(&j->result, memory_order_relaxed) != TAB_FINE;
}

/* Waits until so many are done, and says whether nothing went wrong meanwhile. */
static bool wait_for(job *j, progress *p, uint32_t done) {
    for (uint32_t i = 0; i < SPINS; ++i) {
        if (atomic_load_explicit(&p->done, memory_order_acquire) >= done) {
            return true;
        }
#if TAB_X86
        _mm_pause();
#endif
    }
    pthread_mutex_lock(&j->lock);
    for (;;) {
        const uint32_t wanted = atomic_load(&p->wanted);
        atomic_store(&p->wanted, (wanted == 0U || done < wanted) ? done : wanted);
        if (atomic_load(&p->done) >= done || has_failed(j)) {
            break;
        }
        pthread_cond_wait(&j->moved, &j->lock);
    }
    pthread_mutex_unlock(&j->lock);
    return !has_failed(j);
}

static uint32_t least(uint32_t a, uint32_t b) {
    return (a < b) ? a : b;
}

static band *band_of(const job *j, uint32_t y) {
    return &j->bands[y % j->band_count];
}

static bool read_modes(job *j, uint32_t y) {
    if (!wait_for(j, &j->mode_rows, y)) {
        return false;
    }
    tab_lossy_read_modes(&j->head, j->modes, band_of(j, y)->blocks);
    if (tab_bools_are_over(&j->head.modes)) {
        fail(j, TAB_BROKEN);
        return false;
    }
    tell(j, &j->mode_rows, y + 1U);
    return true;
}

/* Reads the tokens of some blocks. Those of the row above have to be there, and all before in the same stream. */
static bool read_tokens(job *j, uint32_t y, uint32_t x, uint32_t count, tab_lossy_near *left) {
    const uint32_t parts = j->head.parts;
    const uint32_t done = y * j->per_row;
    if ((x == 0U && y >= parts && !wait_for(j, &band_of(j, y - parts)->tokens, done - (parts - 1U) * j->per_row)) ||
        (y > 0U && !wait_for(j, &band_of(j, y - 1U)->tokens, done - j->per_row + x + count))) {
        return false;
    }
    band *b = band_of(j, y);
    tab_bools *stream = &j->head.tokens[y % parts];
    const size_t at = (j->threads == 1U) ? 0U : (size_t)x * TAB_COEFFICIENTS;
    tab_lossy_read_tokens(&j->head, stream, count, j->near + x, left, b->blocks + x, b->coefficients + at);
    if (tab_bools_are_over(stream)) {
        fail(j, TAB_BROKEN);
        return false;
    }
    tell(j, &b->tokens, done + x + count + (x + count == j->head.across ? 1U : 0U));
    return true;
}

static uint32_t work_at(uint32_t plane) {
    return (plane == 0U) ? TAB_WORK_LUMA : (plane == 1U) ? TAB_WORK_U : TAB_WORK_V;
}

/* Puts the pixels around the next block into place. Those of the block before are still there. */
static void begin_block(uint8_t *work, const band *above, uint32_t x) {
    for (uint32_t i = 0; i < 3U; ++i) {
        const uint32_t side = (i == 0U) ? 16U : 8U;
        uint8_t *p = work + work_at(i) - TAB_WORK_STRIDE;
        uint8_t *left = p - 1;
        if (x > 0U) {
            for (uint32_t row = 0; row <= side; ++row, left += TAB_WORK_STRIDE) {
                *left = left[side];
            }
        } else {
            *left = above->floors[i][-1];
            for (uint32_t row = 1; row <= side; ++row) {
                left[(size_t)row * TAB_WORK_STRIDE] = 129;
            }
        }
        memcpy(p, above->floors[i] + (size_t)x * side, side);
    }
    memcpy(work + TAB_WORK_LUMA - TAB_WORK_STRIDE + 16, above->floors[0] + (size_t)x * 16U + 16U, 4);
}

/* Copies what the band above has finished on top of the block, and keeps its last line as it is before smoothing. */
static void prepare_block(const job *j, const uint8_t *work, const band *above, const band *b, uint32_t x) {
    for (uint32_t i = 0; i < 3U; ++i) {
        const uint32_t side = (i == 0U) ? 16U : 8U;
        const uint32_t copied = side / 2U;
        const size_t stride = j->strides[i];
        uint8_t *to = b->planes[i] + (size_t)x * side;
        const uint8_t *from = above->planes[i] + (size_t)x * side + copied * stride;
        for (uint32_t row = 0; row < copied; ++row) {
            memcpy(to - (copied - row) * stride, from + row * stride, side);
        }
        memcpy(b->floors[i] + (size_t)x * side, work + work_at(i) + (size_t)(side - 1U) * TAB_WORK_STRIDE, side);
    }
}

static bool rebuild(job *j, uint32_t y, uint32_t x, uint32_t count, uint8_t *work) {
    const uint32_t across = j->head.across;
    band *b = band_of(j, y);
    for (uint32_t i = 0; i < 3U; ++i) {
        b->floors[i][-1] = 129;
    }
    band *above = band_of(j, y + j->band_count - 1U);
    int16_t *coefficients = b->coefficients + ((j->threads == 1U) ? 0U : (size_t)x * TAB_COEFFICIENTS);
    for (const uint32_t end = x + count; x < end; ++x, coefficients += TAB_COEFFICIENTS) {
        if (y > 0U && !wait_for(j, &above->pixels, (y - 1U) * j->per_row + least(x + 2U, across))) {
            return false;
        }
        const tab_lossy_block *m = &b->blocks[x];
        begin_block(work, above, x);
        tab_lossy_rebuild(work, m, coefficients, y > 0U, x > 0U);
        prepare_block(j, work, above, b, x);
        if (x + 1U == across) {
            memset(b->floors[0] + (size_t)across * 16U, b->floors[0][(size_t)across * 16U - 1U], 4);
        }
        const bool is_small = m->luma == TAB_MODE_SMALL;
        const tab_lossy_planes planes = {
            .luma = b->planes[0] + (size_t)x * 16U,
            .u = b->planes[1] + (size_t)x * 8U,
            .v = b->planes[2] + (size_t)x * 8U,
            .luma_stride = j->strides[0],
            .chroma_stride = j->strides[1],
        };
        tab_lossy_finish(work, &planes, &j->head.segments[m->segment].limits[is_small ? 1 : 0], j->head.is_simple,
                         is_small || !m->is_empty, y > 0U, x > 0U);
        if (j->threads == 1U || x % 4U == 3U || x + 1U == across) {
            tell(j, &b->pixels, y * j->per_row + x + 1U);
        }
    }
    return true;
}

/* Stores the rows that no block below changes any more, or needs together with rows that it changes. */
static bool store_rows(job *j, uint32_t y) {
    const band *b = band_of(j, y);
    const uint32_t begin = (y == 0U) ? 0U : y * 16U - ABOVE + 1U;
    const uint32_t end = (y + 1U == j->head.down) ? j->height : least(y * 16U + 16U - ABOVE + 1U, j->height);
    if (j->alpha != NULL && !wait_for(j, &j->alpha_rows, end)) {
        return false;
    }
    for (uint32_t i = 1; i < 3U; ++i) {
        uint8_t *first = b->planes[i] - ABOVE / 2 * (ptrdiff_t)j->strides[i];
        for (uint32_t row = 0; row < (ABOVE + 16U) / 2U; ++row, first += j->strides[i]) {
            first[-1] = first[0];
        }
    }
    const uint32_t last = (j->height - 1U) / 2U;
    for (uint32_t row = begin; row < end; ++row) {
        const uint32_t near = row / 2U;
        const uint32_t far = (row % 2U != 0U) ? least(near + 1U, last) : (near > 0U) ? near - 1U : 0U;
        const ptrdiff_t near_at = ((ptrdiff_t)near - (ptrdiff_t)y * 8) * (ptrdiff_t)j->strides[1];
        const ptrdiff_t far_at = ((ptrdiff_t)far - (ptrdiff_t)y * 8) * (ptrdiff_t)j->strides[1];
        const tab_lossy_line line = {
            .luma = b->planes[0] + ((ptrdiff_t)row - (ptrdiff_t)y * 16) * (ptrdiff_t)j->strides[0],
            .u = {b->planes[1] + near_at, b->planes[1] + far_at},
            .v = {b->planes[2] + near_at, b->planes[2] + far_at},
            .alpha = (j->alpha != NULL) ? j->alpha + (size_t)row * j->width : NULL,
            .width = j->width,
        };
        tab_lossy_paint(&line, j->to->bytes, j->to->is_blue_first, j->to->pixels + row * j->to->stride);
    }
    return true;
}

static void read_row(job *j, uint32_t y) {
    const uint32_t count = j->band_count;
    /* The band has to be free, and nobody may need it as the one above any more. */
    if ((y >= count && !wait_for(j, &band_of(j, y)->rows, y - count + 1U)) ||
        (y + 1U >= count && !wait_for(j, &band_of(j, y + 1U)->rows, y - count + 2U))) {
        return;
    }
    if (!read_modes(j, y)) {
        return;
    }
    const uint32_t across = j->head.across;
    /* With several threads, the next row may wait for the same stream, or go through another one right behind. */
    const uint32_t at_once = (j->threads > 1U && j->head.parts == 1U) ? across : AT_ONCE;
    _Alignas(32) uint8_t work[TAB_WORK_SIZE];
    tab_lossy_near left = {0};
    for (uint32_t x = 0; x < across; x += at_once) {
        const uint32_t some = least(at_once, across - x);
        if (!read_tokens(j, y, x, some, &left) || (j->threads == 1U && !rebuild(j, y, x, some, work))) {
            return;
        }
    }
    if ((j->threads == 1U || rebuild(j, y, 0, across, work)) && store_rows(j, y)) {
        tell(j, &band_of(j, y)->rows, y + 1U);
    }
}

static void tell_alpha(void *context, uint32_t rows) {
    job *j = context;
    tell(j, &j->alpha_rows, rows);
}

static void read_part(void *context, uint32_t worker, uint32_t index) {
    job *j = context;
    (void)worker;
    if (has_failed(j)) {
        return;
    }
    if (j->alpha == NULL) {
        read_row(j, index);
    } else if (index > 0U) {
        read_row(j, index - 1U);
    } else {
        const tab_result result = tab_lossy_read_alpha(j->coded->alpha.at, j->coded->alpha.size, j->width, j->height,
                                                       j->memory_left, j->alpha, tell_alpha, j);
        if (result != TAB_FINE) {
            fail(j, result);
        }
    }
}

/* Gives out the memory in parts. Without memory it only counts. */
static uint8_t *take(uint8_t *memory, size_t *used, size_t size) {
    uint8_t *part = (memory != NULL) ? memory + *used : NULL;
    *used += (size + 63U) & ~(size_t)63U;
    return part;
}

static size_t lay_out(job *j, uint8_t *memory) {
    const size_t across = j->head.across;
    size_t used = 0;
    j->modes = take(memory, &used, across * 4U);
    j->near = (tab_lossy_near *)(void *)take(memory, &used, across * sizeof *j->near);
    for (uint32_t i = 0; i < j->band_count; ++i) {
        band *b = &j->bands[i];
        const size_t at_once = (j->threads == 1U) ? AT_ONCE : across;
        b->coefficients = (int16_t *)(void *)take(memory, &used, at_once * TAB_COEFFICIENTS * sizeof(int16_t));
        b->blocks = (tab_lossy_block *)(void *)take(memory, &used, across * sizeof *b->blocks);
        for (uint32_t k = 0; k < 3U; ++k) {
            const size_t side = (k == 0U) ? 16U : 8U;
            b->floors[k] = take(memory, &used, across * side + 2U * PAD);
            b->planes[k] = take(memory, &used, (side + side / 2U) * j->strides[k]);
            if (memory != NULL) {
                b->floors[k] += PAD;
                b->planes[k] += side / 2U * j->strides[k] + PAD;
            }
        }
    }
    return used;
}

/* The row above the picture is 127 everywhere. */
static void begin_picture(job *j) {
    band *b = band_of(j, j->band_count - 1U);
    for (uint32_t k = 0; k < 3U; ++k) {
        memset(b->floors[k] - 1, 127, (size_t)j->head.across * ((k == 0U) ? 16U : 8U) + 5U);
    }
}

static uint32_t choose_threads(const job *j, uint32_t threads) {
    const uint32_t most = j->width * j->height / TAB_THREAD_PIXELS + 1U;
    if (threads == 0U) {
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        threads = (online < 1) ? 1U : (online < USUAL_THREADS) ? (uint32_t)online : USUAL_THREADS;
    }
    threads = least(threads, j->head.parts + MOST_REBUILDING);
    return least(threads, least(most, j->head.down));
}

/* Takes the memory for as many threads as the limit allows. */
static tab_result prepare(job *j, uint32_t threads, size_t memory) {
    const size_t alpha = (!j->to->is_opaque && j->coded->alpha.at != NULL) ? (size_t)j->width * j->height : 0U;
    j->threads = choose_threads(j, threads);
    size_t size;
    for (;; j->threads /= 2U) {
        j->band_count = j->threads + ((j->threads == 1U) ? 1U : 2U);
        size = j->band_count * sizeof *j->bands;
        if (size <= memory) {
            j->bands = calloc(j->band_count, sizeof *j->bands);
            if (j->bands == NULL) {
                return TAB_NO_MEMORY;
            }
            size += lay_out(j, NULL) + 63U + alpha;
        }
        if (size <= memory) {
            break;
        }
        free(j->bands);
        j->bands = NULL;
        if (j->threads == 1U) {
            return TAB_FULL;
        }
    }
    j->memory_left = memory - size;
    j->memory = calloc(1, lay_out(j, NULL) + 63U);
    j->alpha = (alpha != 0U) ? malloc(alpha) : NULL;
    if (j->memory == NULL || (alpha != 0U && j->alpha == NULL)) {
        return TAB_NO_MEMORY;
    }
    (void)lay_out(j, j->memory + (64U - (uintptr_t)j->memory % 64U) % 64U);
    begin_picture(j);
    return TAB_FINE;
}

static tab_result read_rows(job *j) {
    const uint32_t count = j->head.down + (j->alpha != NULL ? 1U : 0U);
    if (j->threads == 1U) {
        for (uint32_t i = 0; i < count; ++i) {
            read_part(j, 0, i);
        }
        return (tab_result)atomic_load(&j->result);
    }
    tab_pool *pool = tab_pool_open(j->threads);
    if (pool == NULL) {
        return TAB_NO_MEMORY;
    }
    tab_pool_run(pool, count, read_part, j);
    tab_pool_close(pool);
    return (tab_result)atomic_load(&j->result);
}

/* Says in *used how many threads there were. */
static tab_result read_with(const tab_coded *c, const tab_target *target, uint32_t threads, size_t memory,
                            uint32_t *used) {
    if (memory < sizeof(job)) {
        return TAB_FULL;
    }
    job *j = calloc(1, sizeof *j);
    if (j == NULL) {
        return TAB_NO_MEMORY;
    }
    j->coded = c;
    j->to = target;
    j->width = c->width;
    j->height = c->height;
    pthread_mutex_init(&j->lock, NULL);
    pthread_cond_init(&j->moved, NULL);
    tab_result result = TAB_BROKEN;
    if (tab_lossy_read_head(c->pixels.at, c->pixels.size, &j->head)) {
        j->per_row = j->head.across + 1U;
        j->strides[0] = (size_t)j->head.across * 16U + 2U * PAD;
        j->strides[1] = j->strides[2] = ((size_t)j->head.across * 8U + 2U * PAD + 31U) & ~(size_t)31U;
        result = prepare(j, threads, memory - sizeof *j);
        *used = j->threads;
        if (result == TAB_FINE) {
            result = read_rows(j);
        }
    }
    pthread_cond_destroy(&j->moved);
    pthread_mutex_destroy(&j->lock);
    free(j->alpha);
    free(j->memory);
    free(j->bands);
    free(j);
    return result;
}

tab_result tab_lossy_read(const tab_coded *c, const tab_target *target, uint32_t threads, size_t memory) {
    uint32_t used = 1;
    const tab_result result = read_with(c, target, threads, memory, &used);
    /* The rows of many threads may have left too little for the coded alpha, whose needs only show on the way. */
    return (result == TAB_FULL && used > 1U) ? read_with(c, target, 1, memory, &used) : result;
}
