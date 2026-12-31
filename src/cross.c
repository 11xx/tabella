#include "cross.h"

#include <stdbool.h>
#include <stdlib.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

enum {
    STEP = 2, /* rows */
    SAVED = 6, /* bits that a tile costs less with the parts of the one before, in 1/8 */
};

/* Sums of products of what is left of the colours. */
typedef struct sums {
    int64_t gg, rr, rg, bg, br;
} sums;

static inline uint32_t taken(int8_t part, uint32_t colour) {
    return (uint32_t)(part * (int8_t)(colour & 255U) >> 5);
}

static inline uint32_t cross_plainly(tab_cross c, uint32_t p) {
    const uint32_t red = (p >> 16U) - taken(c.green_to_red, p >> 8U);
    const uint32_t blue = p - taken(c.green_to_blue, p >> 8U) - taken(c.red_to_blue, p >> 16U);
    return (p & 0xFF00FF00U) | (red & 255U) << 16U | (blue & 255U);
}

/* What a colour costs by its size, in about 1/8 of a bit. */
static const uint8_t near_cost[16] = {0, 8, 13, 16, 19, 21, 22, 24, 25, 27, 28, 29, 30, 30, 31, 32};
static const uint8_t far_cost[16] = {0, 36, 42, 46, 49, 51, 53, 54, 56, 56, 56, 56, 56, 56, 56, 56};

static uint32_t cost_plainly(tab_cross c, const uint32_t *p, uint32_t count) {
    uint32_t sum = 0;
    for (uint32_t x = 0; x < count; ++x) {
        const uint32_t rest = cross_plainly(c, p[x]);
        for (uint32_t s = 0; s < 32U; s += 16U) {
            const uint32_t size = (uint32_t)abs((int8_t)(rest >> s & 255U));
            sum += (size < 16U) ? near_cost[size] : far_cost[size >> 4U];
        }
    }
    return sum;
}

static void add_plainly(sums *s, const uint32_t *p, uint32_t count) {
    for (uint32_t x = 0; x < count; ++x) {
        const int32_t r = (int8_t)(p[x] >> 16U & 255U);
        const int32_t g = (int8_t)(p[x] >> 8U & 255U);
        const int32_t b = (int8_t)(p[x] & 255U);
        s->gg += g * g;
        s->rr += r * r;
        s->rg += r * g;
        s->bg += b * g;
        s->br += b * r;
    }
}

#if TAB_X86
typedef struct parts {
    __m256i of_green, of_red;
} parts;

static inline TAB_AVX2 parts parts_of(tab_cross c) {
    return (parts){
        _mm256_set1_epi32((int32_t)((uint32_t)(c.green_to_red * 8) << 16U | (uint32_t)(c.green_to_blue * 8 & 0xFFFF))),
        _mm256_set1_epi32(c.red_to_blue * 8 & 0xFFFF),
    };
}

/* A colour in the upper half of 16 bits, times 8 times its part, is shifted right by 5 in the upper 16 bits. */
static inline TAB_AVX2 __m256i cross_quickly(parts c, __m256i p) {
    const __m256i greens =
        _mm256_broadcastsi128_si256(_mm_setr_epi8(-1, 1, -1, 1, -1, 5, -1, 5, -1, 9, -1, 9, -1, 13, -1, 13));
    const __m256i green = _mm256_mulhi_epi16(_mm256_shuffle_epi8(p, greens), c.of_green);
    const __m256i red =
        _mm256_mulhi_epi16(_mm256_and_si256(_mm256_srli_epi32(p, 8), _mm256_set1_epi32(0xFF00)), c.of_red);
    const __m256i both = _mm256_and_si256(_mm256_add_epi16(green, red), _mm256_set1_epi32(0x00FF00FF));
    return _mm256_sub_epi8(p, both);
}

/* count is a multiple of 8. */
static TAB_AVX2 uint32_t cost_quickly(tab_cross c, const uint32_t *p, uint32_t count) {
    const parts k = parts_of(c);
    const __m256i low = _mm256_set1_epi8(15);
    const __m256i near = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)near_cost));
    const __m256i far = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)far_cost));
    __m256i sum = _mm256_setzero_si256();
    for (uint32_t x = 0; x < count; x += 8U) {
        const __m256i all = cross_quickly(k, _mm256_loadu_si256((const __m256i *)(const void *)(p + x)));
        const __m256i rest = _mm256_abs_epi8(_mm256_and_si256(all, _mm256_set1_epi32(0x00FF00FF)));
        const __m256i high = _mm256_and_si256(_mm256_srli_epi16(rest, 4), low);
        const __m256i cost =
            _mm256_max_epu8(_mm256_shuffle_epi8(near, _mm256_and_si256(rest, low)), _mm256_shuffle_epi8(far, high));
        sum = _mm256_add_epi64(sum, _mm256_sad_epu8(cost, _mm256_setzero_si256()));
    }
    const __m128i two = _mm_add_epi64(_mm256_castsi256_si128(sum), _mm256_extracti128_si256(sum, 1));
    return (uint32_t)(_mm_cvtsi128_si32(two) + _mm_extract_epi32(two, 2));
}

static inline TAB_AVX2 int64_t total(__m256i v) {
    const __m128i two = _mm_add_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
    const __m128i one = _mm_add_epi32(two, _mm_shuffle_epi32(two, 0x4E));
    return _mm_cvtsi128_si32(_mm_add_epi32(one, _mm_shuffle_epi32(one, 0xB1)));
}

/* count is a multiple of 8, and small enough for sums of 32 bits. */
static TAB_AVX2 void add_quickly(sums *s, const uint32_t *p, uint32_t count) {
    const __m256i low = _mm256_set1_epi32(0xFFFF);
    __m256i gg = _mm256_setzero_si256();
    __m256i rr = gg;
    __m256i rg = gg;
    __m256i bg = gg;
    __m256i br = gg;
    for (uint32_t x = 0; x < count; x += 8U) {
        const __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(p + x));
        const __m256i r = _mm256_and_si256(_mm256_srai_epi32(_mm256_slli_epi32(v, 8), 24), low);
        const __m256i g = _mm256_and_si256(_mm256_srai_epi32(_mm256_slli_epi32(v, 16), 24), low);
        const __m256i b = _mm256_and_si256(_mm256_srai_epi32(_mm256_slli_epi32(v, 24), 24), low);
        gg = _mm256_add_epi32(gg, _mm256_madd_epi16(g, g));
        rr = _mm256_add_epi32(rr, _mm256_madd_epi16(r, r));
        rg = _mm256_add_epi32(rg, _mm256_madd_epi16(r, g));
        bg = _mm256_add_epi32(bg, _mm256_madd_epi16(b, g));
        br = _mm256_add_epi32(br, _mm256_madd_epi16(b, r));
    }
    s->gg += total(gg);
    s->rr += total(rr);
    s->rg += total(rg);
    s->bg += total(bg);
    s->br += total(br);
}

static TAB_AVX2 uint32_t row_quickly(tab_cross c, uint32_t *p, uint32_t count) {
    const parts k = parts_of(c);
    uint32_t x = 0;
    for (; x + 8U <= count; x += 8U) {
        __m256i *at = (__m256i *)(void *)(p + x);
        _mm256_storeu_si256(at, cross_quickly(k, _mm256_loadu_si256(at)));
    }
    return x;
}
#endif

static uint32_t cost_of(tab_cross c, const uint32_t *p, uint32_t stride, uint32_t width, uint32_t height) {
    uint32_t sum = 0;
    for (uint32_t y = 0; y < height; y += STEP) {
        const uint32_t *row = p + (size_t)y * stride;
        uint32_t x = 0;
#if TAB_X86
        if (tab_cpu_has_avx2()) {
            x = width & ~7U;
            sum += cost_quickly(c, row, x);
        }
#endif
        sum += cost_plainly(c, row + x, width - x);
    }
    return sum;
}

/* 32 * a / b, rounded, as far as it can be written. */
static int8_t part_of(int64_t a, int64_t b) {
    if (b == 0) {
        return 0;
    }
    const int64_t twice = 64 * a / b;
    const int64_t part = (twice + ((twice < 0) ? -1 : 1)) / 2;
    return (int8_t)((part > 127) ? 127 : (part < -127) ? -127 : part);
}

tab_cross tab_cross_choose(const uint32_t *pixels, uint32_t stride, uint32_t width, uint32_t height, tab_cross before) {
    sums s = {0};
    for (uint32_t y = 0; y < height; y += STEP) {
        const uint32_t *row = pixels + (size_t)y * stride;
        uint32_t x = 0;
#if TAB_X86
        if (tab_cpu_has_avx2()) {
            x = width & ~7U;
            add_quickly(&s, row, x);
        }
#endif
        add_plainly(&s, row + x, width - x);
    }
    const int64_t apart = s.gg * s.rr - s.rg * s.rg;
    const tab_cross tried[] = {
        {part_of(s.rg, s.gg), part_of(s.bg, s.gg), 0},
        {part_of(s.rg, s.gg), part_of(s.bg * s.rr - s.br * s.rg, apart), part_of(s.br * s.gg - s.bg * s.rg, apart)},
        {TAB_CROSS_ONE, TAB_CROSS_ONE, 0},
    };
    tab_cross best = before;
    uint32_t least = cost_of(before, pixels, stride, width, height);
    least -= (least < SAVED * 8U) ? least : SAVED * 8U;
    for (size_t t = 0; t < sizeof tried / sizeof *tried; ++t) {
        const uint32_t cost = cost_of(tried[t], pixels, stride, width, height);
        if (cost < least) {
            least = cost;
            best = tried[t];
        }
    }
    return best;
}

void tab_cross_row(tab_cross c, uint32_t *pixels, uint32_t count) {
    uint32_t x = 0;
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        x = row_quickly(c, pixels, count);
    }
#endif
    for (; x < count; ++x) {
        pixels[x] = cross_plainly(c, pixels[x]);
    }
}
