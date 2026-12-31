#include "tabella.h"

#include <stdlib.h>
#include <string.h>

#include <pthread.h>
#include <unistd.h>

#include "container_out.h"
#include "cpu.h"
#include "guess.h"
#include "stream_out.h"
#include "write.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    COLOURS = 256,
    LEAST_COLOURS = 17, /* with fewer, readers take several pixels for one */
    PLACE_BITS = 11,
    SPARE = 16, /* pixels before and behind the picture that vector code may read */
    BAND = 64, /* rows that a thread takes at a time */
    MOST_GUESSED = 80, /* percent of tiles, from which on no colours are kept */
    LEAST_GUESSED = 3, /* percent; fewer do not pay for the extra pass over all pixels when reading */
    NOISY = 20, /* percent of tiles that are guessed */
    THREAD_PIXELS = 1 << 18, /* so many for each thread make it worth its start */
    USUAL_THREADS = 8,
};

/* The colours of a picture with few of them. A place holds an index and 1, or 0 while it is free. */
typedef struct palette {
    uint32_t count;
    uint32_t colours[COLOURS];
    uint32_t key[1 << PLACE_BITS];
    uint32_t place[1 << PLACE_BITS];
} palette;

static uint32_t palette_find(const palette *l, uint32_t pixel) {
    uint32_t h = pixel * 0x9E3779B1U >> (32 - PLACE_BITS);
    while (l->place[h] != 0U && l->key[h] != pixel) {
        h = (h + 1U) & ((1U << PLACE_BITS) - 1U);
    }
    return h;
}

/* Lists the colours. False when there are too many. */
static bool palette_fill(palette *l, const uint32_t *p, const uint64_t *left, uint32_t size) {
    for (uint32_t w = 0; w * 64U < size; ++w) {
        for (uint64_t edges = ~left[w]; edges != 0U; edges &= edges - 1U) {
            const uint32_t i = w * 64U + (uint32_t)__builtin_ctzll(edges);
            if (i >= size) {
                break;
            }
            const uint32_t h = palette_find(l, p[i]);
            if (l->place[h] != 0U) {
                continue;
            }
            if (l->count == COLOURS) {
                return false;
            }
            l->colours[l->count++] = p[i];
            l->key[h] = p[i];
            l->place[h] = l->count;
        }
    }
    return true;
}

static int by_value(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a;
    const uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static uint32_t minus(uint32_t a, uint32_t b) {
    const uint32_t odd = 0xFF00FF00U;
    return (((a | ~odd) - (b & odd)) & odd) | (((a | odd) - (b & ~odd)) & ~odd);
}

static uint32_t index_of(const void *context, uint32_t pixel) {
    const palette *l = context;
    return 0xFF000000U | (l->place[palette_find(l, pixel)] - 1U) << 8U;
}

static bool write_palette(tab_out *o, palette *l) {
    qsort(l->colours, l->count, sizeof *l->colours, by_value);
    uint32_t deltas[COLOURS + 4] = {0};
    for (uint32_t i = 0; i < l->count; ++i) {
        l->place[palette_find(l, l->colours[i])] = i + 1U;
        deltas[i] = minus(l->colours[i], (i != 0U) ? l->colours[i - 1U] : 0U);
    }
    const uint32_t entries = (l->count < LEAST_COLOURS) ? LEAST_COLOURS : l->count;
    if (!tab_out_reserve(o, 8)) {
        return false;
    }
    tab_bits_put(&o->bits, 1U | 3U << 1U | (entries - 1U) << 3U, 11);
    return tab_write_small(o, deltas, entries, 1);
}

typedef struct taking {
    const tabella_picture *from;
    uint32_t *to;
    uint32_t alphas[(TABELLA_MOST_SIDE + BAND - 1) / BAND]; /* of each band, all of them with and */
} taking;

/* Both give the alphas of a row, joined with and, in the upper 8 bits. */
#if TAB_X86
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
#if TAB_X86
    if (tab_cpu_has_avx2()) {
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

typedef struct greening {
    uint32_t *pixels;
    uint32_t width, height;
} greening;

static void green_task(void *context, uint32_t worker, uint32_t index) {
    const greening *g = context;
    (void)worker;
    uint32_t *p = g->pixels + (size_t)index * BAND * g->width;
    const uint32_t *end = g->pixels + (size_t)band_end(index, g->height) * g->width;
    for (; p < end; ++p) {
        const uint32_t green = *p >> 8U & 255U;
        const uint32_t odd = 0x00FF00FFU;
        *p = (*p & ~odd) | (((*p | ~odd) - (green << 16U | green)) & odd);
    }
}

/* All that writing a picture needs, freed in one place. */
typedef struct job {
    tab_pool *pool;
    uint32_t width, height, size;
    uint32_t *memory; /* where the pixels are, with SPARE around them */
    uint32_t *pixels;
    uint64_t *mark_memory;
    tab_marks marks;
    palette *palette;
    tab_out out;
    bool has_alpha;
} job;

/* Room for pixels with SPARE around them, which are 0. Null without memory. */
static uint32_t *pixels_new(uint32_t size) {
    uint32_t *memory = malloc(((size_t)size + 2U * SPARE) * sizeof *memory);
    if (memory != NULL) {
        memset(memory, 0, SPARE * sizeof *memory);
        memset(memory + SPARE + size, 0, SPARE * sizeof *memory);
    }
    return memory;
}

/* Says how tiles are guessed, and takes what that leaves for the pixels. */
static bool guess_tiles(job *j, uint32_t *share) {
    const uint32_t across = (j->width + TAB_GUESS_SIDE - 1U) >> TAB_GUESS_BITS;
    const uint32_t down = (j->height + TAB_GUESS_SIDE - 1U) >> TAB_GUESS_BITS;
    const uint32_t tiles = across * down;
    uint8_t *modes = malloc(tiles);
    uint32_t *map = calloc((size_t)tiles + 4U, sizeof *map);
    uint32_t guessed = 0;
    bool is_fine = modes != NULL && map != NULL &&
                   tab_choose_guesses(j->pool, j->pixels, j->width, j->height, j->marks, modes, &guessed);
    *share = guessed * 100U / tiles;
    if (is_fine && *share >= LEAST_GUESSED) {
        for (uint32_t t = 0; t < tiles; ++t) {
            map[t] = 0xFF000000U | (uint32_t)modes[t] << 8U;
        }
        uint32_t *left = pixels_new(j->size);
        is_fine = left != NULL && tab_out_reserve(&j->out, 8);
        if (is_fine) {
            tab_bits_put(&j->out.bits, 1U | (TAB_GUESS_BITS - 2U) << 3U, 6);
            is_fine = tab_write_small(&j->out, map, across, down);
            tab_guess(j->pool, j->pixels, j->width, j->height, modes, left + SPARE);
            free(j->memory);
            j->memory = left;
            j->pixels = left + SPARE;
            tab_mark(j->pool, j->pixels, j->width, j->height, j->marks);
        } else {
            free(left);
        }
    }
    free(modes);
    free(map);
    return is_fine;
}

static bool write_changes(job *j, tab_image *image) {
    image->search = (tab_search){
        .size = j->size,
        .width = j->width,
        .marks = j->marks,
        .literal_bits = 4,
        .key_pixels = 4,
    };
    image->height = j->height;
    bool is_fine = true;
    if (palette_fill(j->palette, j->pixels, j->marks.left, j->size)) {
        is_fine = write_palette(&j->out, j->palette);
        image->replace = index_of;
        image->context = j->palette;
    } else {
        tab_bits_put(&j->out.bits, 1U | 2U << 1U, 3);
        greening g = {.pixels = j->pixels, .width = j->width, .height = j->height};
        tab_pool_run(j->pool, (j->height + BAND - 1U) / BAND, green_task, &g);
        uint32_t share = 0;
        is_fine = guess_tiles(j, &share);
        image->search.literal_bits = 8;
        image->search.is_noisy = share >= NOISY;
        image->search.key_pixels = image->search.is_noisy ? 4 : 2;
        image->has_cache = share < MOST_GUESSED;
    }
    image->search.pixels = j->pixels;
    is_fine = is_fine && tab_out_reserve(&j->out, 8);
    if (is_fine) {
        tab_bits_put(&j->out.bits, 0, 1);
    }
    return is_fine;
}

static bool write_picture(job *j, const tabella_picture *picture) {
    const uint32_t words = tab_marks_words(j->size);
    j->memory = pixels_new(j->size);
    j->mark_memory = malloc((size_t)words * 2U * sizeof *j->mark_memory);
    j->palette = calloc(1, sizeof *j->palette);
    if (j->memory == NULL || j->mark_memory == NULL || j->palette == NULL || !tab_out_reserve(&j->out, 8)) {
        return false;
    }
    j->pixels = j->memory + SPARE;
    j->marks = (tab_marks){.left = j->mark_memory, .above = j->mark_memory + words};
    const uint32_t all = tab_take_pixels(j->pool, picture, j->pixels);
    tab_mark(j->pool, j->pixels, j->width, j->height, j->marks);

    j->has_alpha = all >> 24U != 255U;
    tab_bits_put(&j->out.bits,
                 0x2FU | (uint64_t)(j->width - 1U) << 8U | (uint64_t)(j->height - 1U) << 22U |
                     (uint64_t)j->has_alpha << 36U,
                 40);
    tab_image image = {0};
    return write_changes(j, &image) && tab_write_picture(j->pool, &j->out, &image) && tab_out_reserve(&j->out, 8);
}

bool tab_write_pixels(tab_pool *pool, const tabella_picture *picture, tab_out *o) {
    job j = {
        .pool = pool,
        .width = picture->width,
        .height = picture->height,
        .size = picture->width * picture->height,
        .out = *o,
    };
    const bool is_fine = write_picture(&j, picture);
    free(j.memory);
    free(j.mark_memory);
    free(j.palette);
    *o = j.out;
    o->has_failed = o->has_failed || !is_fine;
    tab_out_align(o);
    return j.has_alpha;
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
    if (p->width > TABELLA_MOST_SIDE || p->height > TABELLA_MOST_SIDE) {
        return TABELLA_TOO_LARGE;
    }
    const uint32_t bytes = (p->layout == TABELLA_RGB || p->layout == TABELLA_BGR) ? 3U : 4U;
    return (p->stride >= (size_t)p->width * bytes) ? TABELLA_OK : TABELLA_BAD_ARGUMENT;
}

tabella_status tabella_write(const tabella_picture *picture, const tabella_options *options, uint8_t **file,
                             size_t *size) {
    if (file == NULL || size == NULL || (options != NULL && !tab_extras_are_sound(options->extras))) {
        return TABELLA_BAD_ARGUMENT;
    }
    const tabella_status status = tab_picture_check(picture);
    if (status != TABELLA_OK) {
        return status;
    }
    tab_pool *pool = tab_write_pool(options, picture->width * picture->height);
    if (pool == NULL) {
        return TABELLA_NO_MEMORY;
    }
    const tabella_extras *extras = (options != NULL) ? options->extras : NULL;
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
