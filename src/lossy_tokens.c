#include "lossy_tokens.h"

#include "cpu.h"

/* Modes of large blocks and of chroma, behind the forks that told them apart from others. */
static inline __attribute__((always_inline)) tab_lossy_mode take_large_mode(tab_bools *b) {
    if (tab_bools_take(b, 156)) {
        return tab_bools_take(b, 128) ? TAB_MODE_SLOPE : TAB_MODE_ACROSS;
    }
    return tab_bools_take(b, 163) ? TAB_MODE_DOWN : TAB_MODE_MEAN;
}

static inline __attribute__((always_inline)) tab_lossy_mode take_chroma_mode(tab_bools *b) {
    if (!tab_bools_take(b, 142)) {
        return TAB_MODE_MEAN;
    }
    if (!tab_bools_take(b, 114)) {
        return TAB_MODE_DOWN;
    }
    return tab_bools_take(b, 183) ? TAB_MODE_SLOPE : TAB_MODE_ACROSS;
}

static inline __attribute__((always_inline)) tab_lossy_mode
take_small_mode(tab_bools *b, const uint8_t chances[TAB_BLOCK_MODES - 1]) {
    if (!tab_bools_take(b, chances[0])) {
        return TAB_MODE_MEAN;
    }
    if (!tab_bools_take(b, chances[1])) {
        return TAB_MODE_SLOPE;
    }
    if (!tab_bools_take(b, chances[2])) {
        return TAB_MODE_DOWN;
    }
    if (!tab_bools_take(b, chances[3])) {
        if (!tab_bools_take(b, chances[4])) {
            return TAB_MODE_ACROSS;
        }
        return tab_bools_take(b, chances[5]) ? TAB_MODE_STEEP_RIGHT : TAB_MODE_DOWN_RIGHT;
    }
    if (!tab_bools_take(b, chances[6])) {
        return TAB_MODE_DOWN_LEFT;
    }
    if (!tab_bools_take(b, chances[7])) {
        return TAB_MODE_STEEP_LEFT;
    }
    return tab_bools_take(b, chances[8]) ? TAB_MODE_FLAT_UP : TAB_MODE_FLAT_DOWN;
}

void tab_lossy_read_modes(tab_lossy_head *h, uint8_t *above, tab_lossy_block *row) {
    tab_bools b = h->modes;
    uint8_t left[4] = {TAB_MODE_MEAN, TAB_MODE_MEAN, TAB_MODE_MEAN, TAB_MODE_MEAN};
    for (uint32_t x = 0; x < h->across; ++x, above += 4) {
        tab_lossy_block *m = &row[x];
        m->segment = 0;
        if (h->has_segments) {
            const bool is_later = tab_bools_take(&b, h->segment_chances[0]);
            const bool is_second = tab_bools_take(&b, h->segment_chances[is_later ? 2 : 1]);
            m->segment = (uint8_t)((is_later ? 2U : 0U) + (is_second ? 1U : 0U));
        }
        m->is_empty = h->has_empty && tab_bools_take(&b, h->empty_chance);
        if (tab_bools_take(&b, 145)) {
            m->luma = (uint8_t)take_large_mode(&b);
            memset(above, m->luma, 4);
            memset(left, m->luma, 4);
        } else {
            m->luma = TAB_MODE_SMALL;
            for (uint32_t i = 0; i < 16U; ++i) {
                const uint8_t *chances = tab_lossy_mode_chances[above[i % 4U]][left[i / 4U]];
                m->small[i] = (uint8_t)take_small_mode(&b, chances);
                above[i % 4U] = m->small[i];
                left[i / 4U] = m->small[i];
            }
        }
        m->chroma = (uint8_t)take_chroma_mode(&b);
    }
    h->modes = b;
}

/* The size of a coefficient above 1, whose chances are those from the third fork on. */
static inline __attribute__((always_inline)) uint32_t take_large(tab_bools *b, const uint8_t *chances) {
    static const uint8_t more[6][12] = {
        {159},
        {165, 145},
        {173, 148, 140},
        {176, 155, 140, 135},
        {180, 157, 141, 134, 130},
        {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129},
    };
    if (!tab_bools_take(b, chances[3])) {
        if (!tab_bools_take(b, chances[4])) {
            return 2;
        }
        return tab_bools_take(b, chances[5]) ? 4U : 3U;
    }
    uint32_t class;
    if (!tab_bools_take(b, chances[6])) {
        class = tab_bools_take(b, chances[7]) ? 1U : 0U;
    } else {
        class = tab_bools_take(b, chances[8]) ? 4U : 2U;
        class += tab_bools_take(b, chances[class == 4U ? 10 : 9]) ? 1U : 0U;
    }
    uint32_t extra = 0;
    for (const uint8_t *chance = more[class]; *chance != 0U; ++chance) {
        extra = extra << 1U | (uint32_t)tab_bools_take(b, *chance);
    }
    return 3U + (2U << class) + extra;
}

/* Where the coefficients stand among the pixels. */
static const uint8_t places[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};

/* Reads the coefficients from position i on, and gives the position behind the last one. */
static inline __attribute__((always_inline)) uint32_t read_small(tab_bools *b, const uint8_t (*chances)[3][11],
                                                                 uint32_t near, const uint16_t steps[2], uint32_t i,
                                                                 int16_t *out) {
    const uint8_t *c = chances[i][near];
    if (b->spare < 7) {
        tab_bools_refill(b);
    }
    while (tab_bools_step(b, c[0])) {
        for (;;) {
            if (b->spare < 28) {
                tab_bools_refill(b);
            }
            if (tab_bools_step(b, c[1])) {
                break;
            }
            i += 1U;
            if (i == 16U) {
                return 16;
            }
            c = chances[i][0];
        }
        uint32_t value = 1;
        near = 1;
        if (tab_bools_step(b, c[2])) {
            value = take_large(b, c);
            near = 2;
            if (b->spare < 14) {
                tab_bools_refill(b);
            }
        }
        out[places[i]] = (int16_t)tab_bools_sign(b, (int32_t)(value * steps[i > 0U]));
        i += 1U;
        if (i == 16U) {
            return 16;
        }
        c = chances[i][near];
    }
    return i;
}

/* Turns the means of the 16 small blocks back, each of which becomes the first coefficient of its block. */
static void spread_means(const int16_t in[16], tab_lossy_block *m, int16_t *coefficients) {
    int32_t half[16];
    for (uint32_t i = 0; i < 4U; ++i) {
        const int32_t a = in[i] + in[12U + i];
        const int32_t b = in[4U + i] + in[8U + i];
        const int32_t c = in[4U + i] - in[8U + i];
        const int32_t d = in[i] - in[12U + i];
        half[i] = a + b;
        half[4U + i] = c + d;
        half[8U + i] = a - b;
        half[12U + i] = d - c;
    }
    for (uint32_t i = 0; i < 16U; i += 4U) {
        const int32_t a = half[i] + half[i + 3U] + 3;
        const int32_t b = half[i + 1U] + half[i + 2U];
        const int32_t c = half[i + 1U] - half[i + 2U];
        const int32_t d = half[i] - half[i + 3U] + 3;
        const int32_t made[4] = {(a + b) >> 3, (c + d) >> 3, (a - b) >> 3, (d - c) >> 3};
        for (uint32_t k = 0; k < 4U; ++k) {
            coefficients[(size_t)(i + k) * 16U] = (int16_t)made[k];
            if (made[k] != 0 && m->filled[i + k] == 0U) {
                m->filled[i + k] = 1;
            }
        }
    }
}

static inline __attribute__((always_inline)) void read_block(const tab_lossy_head *h, tab_bools *b,
                                                             tab_lossy_near *above, tab_lossy_near *left,
                                                             tab_lossy_block *m, int16_t *out) {
    const tab_lossy_steps *steps = &h->segments[m->segment].steps;
    uint32_t any = 0;
    int16_t means[16] = {0};
    uint32_t first = 0;
    if (m->luma != TAB_MODE_SMALL) {
        const uint32_t n = read_small(b, h->chances[1], (uint32_t)above->means + left->means, steps->means, 0, means);
        above->means = left->means = n > 0U;
        any |= n;
        first = 1;
    }
    for (uint32_t i = 0; i < 16U; ++i) {
        uint8_t *up = &above->luma[i % 4U];
        uint8_t *side = &left->luma[i / 4U];
        const uint32_t n =
            read_small(b, h->chances[first != 0U ? 0 : 3], (uint32_t)*up + *side, steps->luma, first, out + i * 16U);
        *up = *side = n > first;
        m->filled[i] = (uint8_t)((n > first) ? n : 0U);
        any |= m->filled[i];
    }
    for (uint32_t i = 0; i < 8U; ++i) {
        uint8_t *up = &above->chroma[i / 4U * 2U + i % 2U];
        uint8_t *side = &left->chroma[i / 2U];
        const uint32_t n = read_small(b, h->chances[2], (uint32_t)*up + *side, steps->chroma, 0, out + (16U + i) * 16U);
        *up = *side = n > 0U;
        m->filled[16U + i] = (uint8_t)n;
        any |= n;
    }
    if (first != 0U && above->means != 0U) {
        spread_means(means, m, out);
    }
    m->is_empty = any == 0U;
}

static inline __attribute__((always_inline)) void read_tokens(const tab_lossy_head *h, tab_bools *stream,
                                                              uint32_t count, tab_lossy_near *above,
                                                              tab_lossy_near *left, tab_lossy_block *blocks,
                                                              int16_t *coefficients) {
    tab_bools b = *stream;
    for (uint32_t x = 0; x < count; ++x, coefficients += TAB_COEFFICIENTS) {
        tab_lossy_block *m = &blocks[x];
        if (!m->is_empty) {
            read_block(h, &b, &above[x], left, m, coefficients);
            continue;
        }
        const uint8_t keeps_means = m->luma == TAB_MODE_SMALL;
        above[x] = (tab_lossy_near){.means = above[x].means & keeps_means};
        *left = (tab_lossy_near){.means = left->means & keeps_means};
        memset(m->filled, 0, sizeof m->filled);
    }
    *stream = b;
}

#if TAB_X86
static TAB_AVX2 void read_tokens_avx2(const tab_lossy_head *h, tab_bools *b, uint32_t count, tab_lossy_near *above,
                                      tab_lossy_near *left, tab_lossy_block *blocks, int16_t *coefficients) {
    read_tokens(h, b, count, above, left, blocks, coefficients);
}
#endif

void tab_lossy_read_tokens(const tab_lossy_head *h, tab_bools *b, uint32_t count, tab_lossy_near *above,
                           tab_lossy_near *left, tab_lossy_block *blocks, int16_t *coefficients) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        read_tokens_avx2(h, b, count, above, left, blocks, coefficients);
        return;
    }
#endif
    read_tokens(h, b, count, above, left, blocks, coefficients);
}
