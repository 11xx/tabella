#include "marks.h"

#include <stdbool.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    BAND = 1 << 16, /* pixels that a thread takes at a time, whole words */
};

typedef struct marking {
    const uint32_t *pixels;
    uint32_t size, width;
    tab_marks marks;
} marking;

uint32_t tab_marks_words(uint32_t pixels) {
    return pixels / 64U + 2U;
}

#if TAB_X86
static TAB_AVX2 uint64_t compare_quickly(const uint32_t *p, uint32_t distance) {
    uint64_t word = 0;
    for (uint32_t k = 0; k < 64U; k += 8U) {
        const __m256i a = _mm256_loadu_si256((const __m256i *)(const void *)(p + k));
        const __m256i b = _mm256_loadu_si256((const __m256i *)(const void *)(p + k - distance));
        word |= (uint64_t)(uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(a, b))) << k;
    }
    return word;
}
#endif

static void mark_band(uint64_t *bits, const marking *m, uint32_t from, uint32_t to, uint32_t distance) {
    bool is_quick = false;
#if TAB_X86
    is_quick = tab_cpu_has_avx2();
#endif
    for (uint32_t i = from; i < to; i += 64U) {
        uint64_t word = 0;
#if TAB_X86
        if (is_quick && i >= distance && i + 64U <= m->size) {
            bits[i / 64U] = compare_quickly(m->pixels + i, distance);
            continue;
        }
#endif
        (void)is_quick;
        for (uint32_t k = 0; k < 64U && i + k < m->size; ++k) {
            if (i + k >= distance) {
                word |= (uint64_t)(m->pixels[i + k] == m->pixels[i + k - distance]) << k;
            }
        }
        bits[i / 64U] = word;
    }
}

static void mark_task(void *context, uint32_t worker, uint32_t index) {
    const marking *m = context;
    (void)worker;
    const uint32_t from = index * BAND;
    const uint32_t to = (m->size - from < BAND) ? m->size : from + BAND;
    mark_band(m->marks.left, m, from, to, 1);
    mark_band(m->marks.above, m, from, to, m->width);
}

void tab_mark(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks) {
    marking m = {.pixels = pixels, .size = width * height, .width = width, .marks = marks};
    for (uint32_t w = (m.size + 63U) / 64U; w < tab_marks_words(m.size); ++w) {
        marks.left[w] = 0;
        marks.above[w] = 0;
    }
    tab_pool_run(pool, (m.size + BAND - 1U) / BAND, mark_task, &m);
}
