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
/* The same for whole words of pixels, all of which have a row above them. */
static TAB_AVX2 void mark_quickly(const marking *m, uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; i += 64U) {
        const uint32_t *p = m->pixels + i;
        uint64_t left = 0;
        uint64_t above = 0;
        for (uint32_t k = 0; k < 64U; k += 8U) {
            const __m256i a = _mm256_loadu_si256((const __m256i *)(const void *)(p + k));
            const __m256i l = _mm256_loadu_si256((const __m256i *)(const void *)(p + k - 1));
            const __m256i u = _mm256_loadu_si256((const __m256i *)(const void *)(p + k - m->width));
            left |= (uint64_t)(uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(a, l))) << k;
            above |= (uint64_t)(uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(a, u))) << k;
        }
        m->marks.left[i / 64U] = left;
        m->marks.above[i / 64U] = above;
    }
}
#endif

/* Marks pixels from the first one of a word on. */
static void mark_plainly(const marking *m, uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; i += 64U) {
        uint64_t left = 0;
        uint64_t above = 0;
        for (uint32_t k = 0; k < 64U && i + k < to; ++k) {
            const uint32_t *p = m->pixels + i + k;
            left |= (uint64_t)(i + k >= 1U && *p == *(p - 1)) << k;
            above |= (uint64_t)(i + k >= m->width && *p == *(p - m->width)) << k;
        }
        m->marks.left[i / 64U] = left;
        m->marks.above[i / 64U] = above;
    }
}

static void mark_task(void *context, uint32_t worker, uint32_t index) {
    const marking *m = context;
    (void)worker;
    uint32_t from = index * BAND;
    const uint32_t to = (m->size - from < BAND) ? m->size : from + BAND;
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        const uint32_t first = (from != 0U) ? from : (m->width + 63U) & ~63U; /* with a row above */
        const uint32_t end = to & ~63U;
        if (first < end) {
            mark_plainly(m, from, first);
            mark_quickly(m, first, end);
            from = end;
        }
    }
#endif
    mark_plainly(m, from, to);
}

void tab_mark(tab_pool *pool, const uint32_t *pixels, uint32_t width, uint32_t height, tab_marks marks) {
    marking m = {.pixels = pixels, .size = width * height, .width = width, .marks = marks};
    for (uint32_t w = (m.size + 63U) / 64U; w < tab_marks_words(m.size); ++w) {
        marks.left[w] = 0;
        marks.above[w] = 0;
    }
    tab_pool_run(pool, (m.size + BAND - 1U) / BAND, mark_task, &m);
}
