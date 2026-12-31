#include "tabella.h"

#include <stdlib.h>

#include <pthread.h>
#include <unistd.h>

#include "body_out.h"
#include "container_out.h"
#include "vectors.h"
#include "write.h"

enum {
    BAND = 64, /* rows that a thread takes at a time */
    THREAD_PIXELS = 1 << 18, /* so many for each thread make it worth its start */
    USUAL_THREADS = 8,
};

typedef struct taking {
    const tabella_picture *from;
    uint32_t *to;
    uint32_t alphas[(TABELLA_MOST_SIDE_WRITTEN + BAND - 1) / BAND]; /* of each band, all of them with and */
} taking;

/* Both give the alphas of a row, joined with and, in the upper 8 bits. */
#if TAB_VECTORS
static TAB_AVX2 uint32_t take_quickly(uint32_t *to, const uint8_t *from, uint32_t width, uint32_t bytes,
                                      bool is_blue_first, bool has_alpha, uint32_t *taken) {
    const __m256i opaque = _mm256_set1_epi32(has_alpha ? 0 : (int)0xFF000000U);
    __m256i all = _mm256_set1_epi32(-1);
    uint32_t x = 0;
    if (bytes == 4U) {
        const __m256i order = _mm256_broadcastsi128_si256(
            is_blue_first ? _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
                          : _mm_setr_epi8(2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15));
        for (; x + 8U <= width; x += 8U) {
            __m256i p = _mm256_loadu_si256((const __m256i *)(const void *)(from + (size_t)x * 4U));
            p = _mm256_or_si256(_mm256_shuffle_epi8(p, order), opaque);
            all = _mm256_and_si256(all, p);
            _mm256_storeu_si256((__m256i *)(void *)(to + x), p);
        }
    } else {
        const __m256i order = _mm256_broadcastsi128_si256(
            is_blue_first ? _mm_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1)
                          : _mm_setr_epi8(2, 1, 0, -1, 5, 4, 3, -1, 8, 7, 6, -1, 11, 10, 9, -1));
        for (; x + 10U <= width; x += 8U) {
            const uint8_t *s = from + (size_t)x * 3U;
            const __m256i p =
                _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)s)),
                                        _mm_loadu_si128((const __m128i *)(const void *)(s + 12)), 1);
            _mm256_storeu_si256((__m256i *)(void *)(to + x), _mm256_or_si256(_mm256_shuffle_epi8(p, order), opaque));
        }
    }
    *taken = x;
    const __m128i two = _mm_and_si128(_mm256_castsi256_si128(all), _mm256_extracti128_si256(all, 1));
    const __m128i one = _mm_and_si128(two, _mm_shuffle_epi32(two, 0x4E));
    return (uint32_t)_mm_cvtsi128_si32(_mm_and_si128(one, _mm_shuffle_epi32(one, 0xB1)));
}
#endif

static uint32_t take_row(uint32_t *to, const uint8_t *from, uint32_t width, tabella_layout layout) {
    const uint32_t bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    const bool is_blue_first = layout >= TABELLA_BGRA;
    const bool has_alpha = layout == TABELLA_RGBA || layout == TABELLA_BGRA;
    uint32_t all = UINT32_MAX;
    uint32_t x = 0;
#if TAB_VECTORS
    if (tab_cpu_has_vectors()) {
        all = take_quickly(to, from, width, bytes, is_blue_first, has_alpha, &x);
    }
#endif
    for (; x < width; ++x) {
        const uint8_t *s = from + (size_t)x * bytes;
        const uint32_t alpha = has_alpha ? s[3] : 255U;
        to[x] =
            alpha << 24U | (uint32_t)s[is_blue_first ? 2 : 0] << 16U | (uint32_t)s[1] << 8U | s[is_blue_first ? 0 : 2];
        all &= to[x];
    }
    return all;
}

static uint32_t band_end(uint32_t index, uint32_t height) {
    return (height - index * BAND < BAND) ? height : (index + 1U) * BAND;
}

static void take_task(void *context, uint32_t worker, uint32_t index) {
    taking *t = context;
    (void)worker;
    const tabella_picture *from = t->from;
    t->alphas[index] = UINT32_MAX;
    for (uint32_t y = index * BAND; y < band_end(index, from->height); ++y) {
        t->alphas[index] &=
            take_row(t->to + (size_t)y * from->width, from->pixels + y * from->stride, from->width, from->layout);
    }
}

uint32_t tab_take_pixels(tab_pool *pool, const tabella_picture *picture, uint32_t *to) {
    taking t;
    t.from = picture;
    t.to = to;
    const uint32_t bands = (picture->height + BAND - 1U) / BAND;
    tab_pool_run(pool, bands, take_task, &t);
    uint32_t all = UINT32_MAX;
    for (uint32_t b = 0; b < bands; ++b) {
        all &= t.alphas[b];
    }
    return all;
}

bool tab_write_pixels(tab_pool *pool, const tabella_picture *picture, tab_out *o) {
    tab_view v;
    if (!tab_view_open(&v, picture->width, picture->height) || !tab_out_reserve(o, 8)) {
        o->has_failed = true;
        tab_view_close(&v);
        return false;
    }
    const bool has_alpha = tab_take_pixels(pool, picture, v.pixels) >> 24U != 255U;
    tab_bits_put(&o->bits,
                 0x2FU | (uint64_t)(picture->width - 1U) << 8U | (uint64_t)(picture->height - 1U) << 22U |
                     (uint64_t)has_alpha << 36U,
                 40);
    if (!tab_write_body(pool, o, &v) || !tab_out_reserve(o, 8)) {
        o->has_failed = true;
    }
    tab_view_close(&v);
    tab_out_align(o);
    return has_alpha;
}

static uint32_t choose_threads(const tabella_options *options, uint32_t size) {
    const uint32_t most = size / THREAD_PIXELS + 1U;
    uint32_t threads = (options != NULL) ? options->threads : 0U;
    if (threads == 0U) {
#ifdef _WIN32
        const long online = pthread_num_processors_np();
#else
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
#endif
        threads = (online < 1) ? 1U : (online < USUAL_THREADS) ? (uint32_t)online : USUAL_THREADS;
    }
    return (threads < most) ? threads : most;
}

tab_pool *tab_write_pool(const tabella_options *options, uint32_t pixels) {
    return tab_pool_open(choose_threads(options, pixels));
}

tabella_status tab_picture_check(const tabella_picture *p) {
    if (p == NULL || p->pixels == NULL || p->width == 0U || p->height == 0U || (unsigned)p->layout > TABELLA_BGR) {
        return TABELLA_BAD_ARGUMENT;
    }
    if (p->width > TABELLA_MOST_SIDE_WRITTEN || p->height > TABELLA_MOST_SIDE_WRITTEN) {
        return TABELLA_TOO_LARGE;
    }
    const uint32_t bytes = (p->layout == TABELLA_RGB || p->layout == TABELLA_BGR) ? 3U : 4U;
    return (p->stride >= (size_t)p->width * bytes) ? TABELLA_OK : TABELLA_BAD_ARGUMENT;
}

tabella_status tabella_write(const tabella_picture *picture, const tabella_options *options, uint8_t **file,
                             size_t *size) {
    if (file == NULL || size == NULL) {
        return TABELLA_BAD_ARGUMENT;
    }
    const tabella_extras *extras = (options != NULL) ? options->extras : NULL;
    tabella_status status = tab_picture_check(picture);
    status = (status == TABELLA_OK) ? tab_extras_check(extras) : status;
    if (status != TABELLA_OK) {
        return status;
    }
    tab_pool *pool = tab_write_pool(options, picture->width * picture->height);
    if (pool == NULL) {
        return TABELLA_NO_MEMORY;
    }
    const bool is_extended = !tab_extras_are_empty(extras);
    tab_out o = {0};
    if (is_extended) {
        tab_extended_begin(&o, picture->width, picture->height, extras);
    } else {
        tab_simple_begin(&o);
    }
    const size_t start = tab_chunk_begin(&o, "VP8L");
    const bool has_alpha = tab_write_pixels(pool, picture, &o);
    tab_pool_close(pool);
    tab_chunk_end(&o, start);
    if (is_extended && has_alpha) {
        tab_extended_say(&o, TAB_HAS_ALPHA);
    }
    return tab_file_end(&o, extras, file, size);
}
