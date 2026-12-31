#include "lossy_edges.h"

#include <stdlib.h>
#include <string.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

/* Plain code smooths pixel by pixel, as the format says it. */
typedef enum edge_kind {
    EDGE_SIMPLE,
    EDGE_INNER,
    EDGE_OUTER,
} edge_kind;

/* Into the numbers that a signed byte has. */
static int32_t small(int32_t value) {
    return (value < -128) ? -128 : (value > 127) ? 127 : value;
}

static int32_t apart(const uint8_t *p, ptrdiff_t a, ptrdiff_t b) {
    return abs((int32_t)p[a] - p[b]);
}

static void move_by(uint8_t *p, int32_t value) {
    *p = (uint8_t)(small(*p - 128 + value) + 128);
}

/* Smooths along one line of pixels, which are a step apart, around the edge before p. */
static void smooth_line(uint8_t *p, ptrdiff_t s, edge_kind kind, uint32_t most, const tab_lossy_limits *limits) {
    if ((uint32_t)(apart(p, -s, 0) * 2 + apart(p, -2 * s, s) / 2) > most) {
        return;
    }
    bool is_steep = true;
    if (kind != EDGE_SIMPLE) {
        for (ptrdiff_t i = -4; i < 3; ++i) {
            if (i != -1 && apart(p, i * s, (i + 1) * s) > limits->beside) {
                return;
            }
        }
        is_steep = apart(p, -2 * s, -s) > limits->steep || apart(p, 0, s) > limits->steep;
    }
    const int32_t outside = (is_steep || kind == EDGE_OUTER) ? small(p[-2 * s] - p[s]) : 0;
    const int32_t all = small(outside + 3 * (p[0] - p[-s]));
    if (kind == EDGE_OUTER && !is_steep) {
        for (ptrdiff_t i = 0; i < 3; ++i) {
            const int32_t part = (9 * (int32_t)(3 - i) * all + 63) >> 7;
            move_by(p + i * s, -part);
            move_by(p - (i + 1) * s, part);
        }
        return;
    }
    const int32_t part = small(all + 4) >> 3;
    move_by(p, -part);
    move_by(p - s, small(all + 3) >> 3);
    if (!is_steep) {
        move_by(p + s, -((part + 1) >> 1));
        move_by(p - 2 * s, (part + 1) >> 1);
    }
}

/* An edge whose pixels are along apart, between lines that are across apart. */
static void smooth_edge(uint8_t *p, size_t along, size_t across, uint32_t count, edge_kind kind, uint32_t most,
                        const tab_lossy_limits *limits) {
    for (uint32_t i = 0; i < count; ++i) {
        smooth_line(p + i * along, (ptrdiff_t)across, kind, most, limits);
    }
}

static void smooth_plainly(const tab_lossy_planes *p, const tab_lossy_limits *limits, bool is_simple, bool has_inner,
                           bool has_above, bool has_left) {
    const edge_kind outer = is_simple ? EDGE_SIMPLE : EDGE_OUTER;
    const edge_kind inner = is_simple ? EDGE_SIMPLE : EDGE_INNER;
    for (uint32_t way = 0; way < 2U; ++way) { /* first the edges that go down, then those that go across */
        const size_t along = (way == 0U) ? p->luma_stride : 1U;
        const size_t across = (way == 0U) ? 1U : p->luma_stride;
        const size_t chroma_along = (way == 0U) ? p->chroma_stride : 1U;
        const size_t chroma_across = (way == 0U) ? 1U : p->chroma_stride;
        if ((way == 0U) ? has_left : has_above) {
            smooth_edge(p->luma, along, across, 16, outer, limits->outer, limits);
            for (uint32_t i = 0; !is_simple && i < 2U; ++i) {
                smooth_edge((i == 0U) ? p->u : p->v, chroma_along, chroma_across, 8, outer, limits->outer, limits);
            }
        }
        for (uint32_t i = 4; has_inner && i < 16U; i += 4U) {
            smooth_edge(p->luma + i * across, along, across, 16, inner, limits->inner, limits);
        }
        for (uint32_t i = 0; has_inner && !is_simple && i < 2U; ++i) {
            uint8_t *plane = (i == 0U) ? p->u : p->v;
            smooth_edge(plane + 4U * chroma_across, chroma_along, chroma_across, 8, inner, limits->inner, limits);
        }
    }
}

#if TAB_X86

/* What decides about an edge, in each byte. */
typedef struct rules {
    __m256i most; /* of the difference across the edge */
    __m256i beside, steep;
} rules;

static inline TAB_AVX2 __m256i apart_quickly(__m256i a, __m256i b) {
    return _mm256_or_si256(_mm256_subs_epu8(a, b), _mm256_subs_epu8(b, a));
}

/* Signed bytes by 8, rounded down. */
static inline TAB_AVX2 __m256i eighth(__m256i a) {
    const __m256i high = _mm256_srli_epi16(_mm256_xor_si256(a, _mm256_set1_epi8(-128)), 3);
    return _mm256_sub_epi8(_mm256_and_si256(high, _mm256_set1_epi8(31)), _mm256_set1_epi8(16));
}

/* Which lines are smoothed, and which of these are flat beside the edge. */
static inline TAB_AVX2 __m256i find_lines(const __m256i c[8], const rules *r, __m256i lanes, __m256i *flat) {
    const __m256i zero = _mm256_setzero_si256();
    const __m256i next = apart_quickly(c[3], c[4]);
    const __m256i wide = _mm256_and_si256(apart_quickly(c[2], c[5]), _mm256_set1_epi8(-2));
    const __m256i edge = _mm256_adds_epu8(_mm256_adds_epu8(next, next), _mm256_srli_epi16(wide, 1));
    const __m256i near = _mm256_max_epu8(apart_quickly(c[2], c[3]), apart_quickly(c[4], c[5]));
    const __m256i far = _mm256_max_epu8(_mm256_max_epu8(apart_quickly(c[0], c[1]), apart_quickly(c[1], c[2])),
                                        _mm256_max_epu8(apart_quickly(c[5], c[6]), apart_quickly(c[6], c[7])));
    const __m256i over =
        _mm256_or_si256(_mm256_subs_epu8(edge, r->most), _mm256_subs_epu8(_mm256_max_epu8(near, far), r->beside));
    *flat = _mm256_cmpeq_epi8(_mm256_subs_epu8(near, r->steep), zero);
    return _mm256_and_si256(_mm256_cmpeq_epi8(over, zero), lanes);
}

/* Smooths an edge between small blocks. c has 4 pixels before it and 4 behind. */
static inline TAB_AVX2 void smooth_inner(__m256i c[8], const rules *r, __m256i lanes) {
    const __m256i sign = _mm256_set1_epi8(-128);
    __m256i flat;
    const __m256i chosen = find_lines(c, r, lanes, &flat);
    const __m256i p1 = _mm256_xor_si256(c[2], sign);
    const __m256i p0 = _mm256_xor_si256(c[3], sign);
    const __m256i q0 = _mm256_xor_si256(c[4], sign);
    const __m256i q1 = _mm256_xor_si256(c[5], sign);
    const __m256i step = _mm256_subs_epi8(q0, p0);
    __m256i all = _mm256_andnot_si256(flat, _mm256_subs_epi8(p1, q1));
    all = _mm256_adds_epi8(_mm256_adds_epi8(_mm256_adds_epi8(all, step), step), step);
    all = _mm256_and_si256(all, chosen);
    const __m256i behind = eighth(_mm256_adds_epi8(all, _mm256_set1_epi8(4)));
    const __m256i before = eighth(_mm256_adds_epi8(all, _mm256_set1_epi8(3)));
    const __m256i half = _mm256_sub_epi8(_mm256_avg_epu8(_mm256_xor_si256(behind, sign), sign), sign);
    const __m256i outside = _mm256_and_si256(half, flat);
    c[2] = _mm256_xor_si256(_mm256_adds_epi8(p1, outside), sign);
    c[3] = _mm256_xor_si256(_mm256_adds_epi8(p0, before), sign);
    c[4] = _mm256_xor_si256(_mm256_subs_epi8(q0, behind), sign);
    c[5] = _mm256_xor_si256(_mm256_subs_epi8(q1, outside), sign);
}

/* Moves the pixels at both sides of an edge by a share of what is between, which stands beside 1 in low and high. */
static inline TAB_AVX2 void move_both(__m256i *p, __m256i *q, __m256i low, __m256i high, int16_t share) {
    const __m256i sign = _mm256_set1_epi8(-128);
    const __m256i by = _mm256_set1_epi16((int16_t)(share + (63 << 8)));
    const __m256i part = _mm256_packs_epi16(_mm256_srai_epi16(_mm256_maddubs_epi16(by, low), 7),
                                            _mm256_srai_epi16(_mm256_maddubs_epi16(by, high), 7));
    *p = _mm256_xor_si256(_mm256_adds_epi8(_mm256_xor_si256(*p, sign), part), sign);
    *q = _mm256_xor_si256(_mm256_subs_epi8(_mm256_xor_si256(*q, sign), part), sign);
}

/* Smooths an edge between large blocks. */
static inline TAB_AVX2 void smooth_outer(__m256i c[8], const rules *r) {
    const __m256i sign = _mm256_set1_epi8(-128);
    const __m256i one = _mm256_set1_epi8(1);
    __m256i flat;
    const __m256i chosen = find_lines(c, r, _mm256_set1_epi8(-1), &flat);
    const __m256i p0 = _mm256_xor_si256(c[3], sign);
    const __m256i q0 = _mm256_xor_si256(c[4], sign);
    const __m256i step = _mm256_subs_epi8(q0, p0);
    __m256i all = _mm256_subs_epi8(_mm256_xor_si256(c[2], sign), _mm256_xor_si256(c[5], sign));
    all = _mm256_adds_epi8(_mm256_adds_epi8(_mm256_adds_epi8(all, step), step), step);
    all = _mm256_and_si256(all, chosen);
    const __m256i steep = _mm256_andnot_si256(flat, all);
    const __m256i gentle = _mm256_and_si256(flat, all);
    c[3] = _mm256_xor_si256(_mm256_adds_epi8(p0, eighth(_mm256_adds_epi8(steep, _mm256_set1_epi8(3)))), sign);
    c[4] = _mm256_xor_si256(_mm256_subs_epi8(q0, eighth(_mm256_adds_epi8(steep, _mm256_set1_epi8(4)))), sign);
    const __m256i low = _mm256_unpacklo_epi8(gentle, one);
    const __m256i high = _mm256_unpackhi_epi8(gentle, one);
    move_both(&c[3], &c[4], low, high, 27);
    move_both(&c[2], &c[5], low, high, 18);
    move_both(&c[1], &c[6], low, high, 9);
}

/* Turns 16 lines of 16 bytes into columns, in both halves. */
static inline TAB_AVX2 void flip(__m256i r[16]) {
    __m256i t[16];
    for (uint32_t round = 0; round < 2U; ++round) {
        for (uint32_t i = 0; i < 8U; ++i) {
            t[2U * i] = _mm256_unpacklo_epi8(r[i], r[i + 8U]);
            t[2U * i + 1U] = _mm256_unpackhi_epi8(r[i], r[i + 8U]);
        }
        for (uint32_t i = 0; i < 8U; ++i) {
            r[2U * i] = _mm256_unpacklo_epi8(t[i], t[i + 8U]);
            r[2U * i + 1U] = _mm256_unpackhi_epi8(t[i], t[i + 8U]);
        }
    }
}

static inline TAB_AVX2 __m128i load_16(const uint8_t *p) {
    return _mm_loadu_si128((const __m128i *)(const void *)p);
}

static inline TAB_AVX2 __m128i load_8(const uint8_t *p) {
    return _mm_loadl_epi64((const __m128i *)(const void *)p);
}

static inline TAB_AVX2 void store_16(uint8_t *p, __m128i a) {
    _mm_storeu_si128((__m128i *)(void *)p, a);
}

/* The first dword of a and the rest of b, or the other way round. */
static inline TAB_AVX2 __m128i begin_with(__m128i a, __m128i b) {
    return _mm_blend_epi32(b, a, 1);
}

static inline TAB_AVX2 __m128i end_with(__m128i a, __m128i b) {
    return _mm_blend_epi32(b, a, 8);
}

static inline TAB_AVX2 void store_first_4(uint8_t *p, __m128i a) {
    const int32_t first = _mm_cvtsi128_si32(a);
    memcpy(p, &first, 4);
}

/*
 * The edges that go down. Each line goes into a vector: the first half has luma from 4 pixels before the block on, the
 * second one 12 of chroma from there on and the last 4 of luma. rows gets the lines of the block itself.
 */
static inline TAB_AVX2 void smooth_across(const uint8_t *work, const tab_lossy_planes *to, const rules *outer,
                                          const rules *inner, bool has_inner, bool has_left, __m256i rows[16]) {
    const __m256i luma_only = _mm256_setr_m128i(_mm_set1_epi8(-1), _mm_setzero_si128());
    __m256i r[16];
    for (uint32_t i = 0; i < 16U; ++i) {
        const uint8_t *before = ((i < 8U) ? to->u : to->v) + (i % 8U) * to->chroma_stride - 4;
        const __m128i luma = load_16(work + TAB_WORK_LUMA + (size_t)i * TAB_WORK_STRIDE);
        const __m128i chroma = load_8(work + ((i < 8U) ? TAB_WORK_U : TAB_WORK_V) + (size_t)(i % 8U) * TAB_WORK_STRIDE);
        const __m128i first = begin_with(load_16(to->luma + i * to->luma_stride - 4), _mm_slli_si128(luma, 4));
        const __m128i second = begin_with(load_16(before), _mm_slli_si128(chroma, 4));
        r[i] = _mm256_setr_m128i(first, end_with(luma, second));
    }
    flip(r);
    if (has_left) {
        smooth_outer(r, outer);
    }
    if (has_inner) {
        smooth_inner(r + 4, inner, _mm256_set1_epi8(-1));
        smooth_inner(r + 8, inner, luma_only);
        __m256i c[8];
        for (uint32_t i = 0; i < 4U; ++i) {
            c[i] = r[12U + i];
            c[4U + i] = _mm256_permute2x128_si256(r[12U + i], r[12U + i], 1);
        }
        smooth_inner(c, inner, luma_only);
        r[12] = _mm256_permute2x128_si256(c[0], c[4], 0x20);
        r[13] = _mm256_permute2x128_si256(c[1], c[5], 0x20);
        r[14] = c[2];
        r[15] = c[3];
    }
    flip(r);
    for (uint32_t i = 0; i < 16U; ++i) {
        const __m128i first = _mm256_castsi256_si128(r[i]);
        const __m128i second = _mm256_extracti128_si256(r[i], 1);
        if (has_left) {
            store_first_4(to->luma + i * to->luma_stride - 4, first);
            store_first_4(((i < 8U) ? to->u : to->v) + (i % 8U) * to->chroma_stride - 4, second);
        }
        const __m128i luma = end_with(second, _mm_srli_si128(first, 4));
        const __m128i chroma = _mm_srli_si128(second, 4);
        if (i < 8U) {
            rows[i] = _mm256_setr_m128i(luma, chroma);
        } else {
            rows[i] = _mm256_castsi128_si256(luma);
            const __m128i u = _mm256_extracti128_si256(rows[i - 8U], 1);
            rows[i - 8U] = _mm256_inserti128_si256(rows[i - 8U], _mm_unpacklo_epi64(u, chroma), 1);
        }
    }
}

static inline TAB_AVX2 void store_row(const tab_lossy_planes *to, ptrdiff_t y, __m256i row) {
    store_16(to->luma + y * (ptrdiff_t)to->luma_stride, _mm256_castsi256_si128(row));
    if (y < 8) {
        const ptrdiff_t at = y * (ptrdiff_t)to->chroma_stride;
        const __m128i chroma = _mm256_extracti128_si256(row, 1);
        _mm_storel_epi64((__m128i *)(void *)(to->u + at), chroma);
        _mm_storeh_pd((double *)(void *)(to->v + at), _mm_castsi128_pd(chroma));
    }
}

static TAB_AVX2 void finish_quickly(const uint8_t *work, const tab_lossy_planes *to, const tab_lossy_limits *limits,
                                    bool has_inner, bool has_above, bool has_left) {
    const rules outer = {
        .most = _mm256_set1_epi8((char)limits->outer),
        .beside = _mm256_set1_epi8((char)limits->beside),
        .steep = _mm256_set1_epi8((char)limits->steep),
    };
    const rules inner = {.most = _mm256_set1_epi8((char)limits->inner), .beside = outer.beside, .steep = outer.steep};
    __m256i all[20]; /* 4 rows above the block, and its own */
    __m256i *rows = all + 4;
    if (has_left || has_inner) {
        smooth_across(work, to, &outer, &inner, has_inner, has_left, rows);
    } else {
        for (uint32_t i = 0; i < 16U; ++i) {
            const __m128i luma = load_16(work + TAB_WORK_LUMA + (size_t)i * TAB_WORK_STRIDE);
            const size_t at = (size_t)(i % 8U) * TAB_WORK_STRIDE;
            rows[i] = _mm256_setr_m128i(
                luma, _mm_unpacklo_epi64(load_8(work + TAB_WORK_U + at), load_8(work + TAB_WORK_V + at)));
        }
    }
    if (has_above) {
        for (ptrdiff_t i = 0; i < 4; ++i) {
            const ptrdiff_t at = (i - 4) * (ptrdiff_t)to->chroma_stride;
            all[i] = _mm256_setr_m128i(load_16(to->luma + (i - 4) * (ptrdiff_t)to->luma_stride),
                                       _mm_unpacklo_epi64(load_8(to->u + at), load_8(to->v + at)));
        }
        smooth_outer(all, &outer);
        for (ptrdiff_t i = 1; i < 4; ++i) {
            store_row(to, i - 4, all[i]);
        }
    }
    if (has_inner) {
        const __m256i luma_only = _mm256_setr_m128i(_mm_set1_epi8(-1), _mm_setzero_si128());
        smooth_inner(rows, &inner, _mm256_set1_epi8(-1));
        smooth_inner(rows + 4, &inner, luma_only);
        smooth_inner(rows + 8, &inner, luma_only);
    }
    for (ptrdiff_t i = 0; i < 16; ++i) {
        store_row(to, i, rows[i]);
    }
}

#endif

static void copy_plane(const uint8_t *from, uint8_t *to, size_t stride, uint32_t side) {
    for (uint32_t i = 0; i < side; ++i) {
        memcpy(to + i * stride, from + (size_t)i * TAB_WORK_STRIDE, side);
    }
}

void tab_lossy_finish(const uint8_t work[TAB_WORK_SIZE], const tab_lossy_planes *to, const tab_lossy_limits *limits,
                      bool is_simple, bool has_inner, bool has_above, bool has_left) {
#if TAB_X86
    if (limits->outer != 0U && !is_simple && tab_cpu_has_avx2()) {
        finish_quickly(work, to, limits, has_inner, has_above, has_left);
        return;
    }
#endif
    copy_plane(work + TAB_WORK_LUMA, to->luma, to->luma_stride, 16);
    copy_plane(work + TAB_WORK_U, to->u, to->chroma_stride, 8);
    copy_plane(work + TAB_WORK_V, to->v, to->chroma_stride, 8);
    if (limits->outer != 0U) {
        smooth_plainly(to, limits, is_simple, has_inner, has_above, has_left);
    }
}
