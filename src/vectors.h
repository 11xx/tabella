#ifndef TAB_VECTORS_H
#define TAB_VECTORS_H

#include "cpu.h"

/*
 * Vector code is written once, with the names that Intel gave its operations. For ARM this file says what they mean
 * there: a register of 256 bits is two of 128. Only the operations and the constants that are in use are there.
 */
#if TAB_X86
#include <immintrin.h>

/* Whether every byte is 0xFF, for the outcome of a comparison. */
static inline bool tab_all_set(__m128i a) {
    return _mm_movemask_epi8(a) == 0xFFFF;
}

#elif TAB_ARM
#include <arm_neon.h>

typedef uint8x16_t __m128i;
typedef struct __m256i {
    __m128i low, high;
} __m256i;
typedef __m128i __m128;
typedef __m256i __m256;

#define TAB_OF_TWO(NAME, WIDE, EXPRESSION)                                                                             \
    static inline __m128i _mm_##NAME(__m128i a, __m128i b) {                                                           \
        return (__m128i)(EXPRESSION);                                                                                  \
    }                                                                                                                  \
    static inline __m256i _mm256_##WIDE(__m256i a, __m256i b) {                                                        \
        return (__m256i){_mm_##NAME(a.low, b.low), _mm_##NAME(a.high, b.high)};                                        \
    }
#define TAB_SHIFT(NAME, EXPRESSION)                                                                                    \
    static inline __m128i _mm_##NAME(__m128i a, int n) {                                                               \
        return (__m128i)(EXPRESSION);                                                                                  \
    }                                                                                                                  \
    static inline __m256i _mm256_##NAME(__m256i a, int n) {                                                            \
        return (__m256i){_mm_##NAME(a.low, n), _mm_##NAME(a.high, n)};                                                 \
    }
#define TAB_ALL(NAME, KIND, EXPRESSION)                                                                                \
    static inline __m128i _mm_set1_##NAME(KIND v) {                                                                    \
        return (__m128i)(EXPRESSION);                                                                                  \
    }                                                                                                                  \
    static inline __m256i _mm256_set1_##NAME(KIND v) {                                                                 \
        return (__m256i){_mm_set1_##NAME(v), _mm_set1_##NAME(v)};                                                      \
    }

TAB_ALL(epi8, int, vdupq_n_s8((int8_t)v))
TAB_ALL(epi16, int, vdupq_n_s16((int16_t)v))
TAB_ALL(epi32, int, vdupq_n_s32(v))
TAB_ALL(ps, float, vdupq_n_f32(v))

TAB_OF_TWO(and_si128, and_si256, a &b)
TAB_OF_TWO(andnot_si128, andnot_si256, vbicq_u8(b, a))
TAB_OF_TWO(or_si128, or_si256, a | b)
TAB_OF_TWO(xor_si128, xor_si256, a ^ b)
TAB_OF_TWO(add_epi8, add_epi8, a + b)
TAB_OF_TWO(add_epi16, add_epi16, (uint16x8_t)a + (uint16x8_t)b)
TAB_OF_TWO(add_epi32, add_epi32, (uint32x4_t)a + (uint32x4_t)b)
TAB_OF_TWO(sub_epi8, sub_epi8, a - b)
TAB_OF_TWO(sub_epi16, sub_epi16, (uint16x8_t)a - (uint16x8_t)b)
TAB_OF_TWO(adds_epu8, adds_epu8, vqaddq_u8(a, b))
TAB_OF_TWO(adds_epi8, adds_epi8, vqaddq_s8((int8x16_t)a, (int8x16_t)b))
TAB_OF_TWO(subs_epu8, subs_epu8, vqsubq_u8(a, b))
TAB_OF_TWO(subs_epi8, subs_epi8, vqsubq_s8((int8x16_t)a, (int8x16_t)b))
TAB_OF_TWO(subs_epu16, subs_epu16, vqsubq_u16((uint16x8_t)a, (uint16x8_t)b))
TAB_OF_TWO(avg_epu8, avg_epu8, vrhaddq_u8(a, b))
TAB_OF_TWO(max_epu8, max_epu8, vmaxq_u8(a, b))
TAB_OF_TWO(cmpeq_epi8, cmpeq_epi8, vceqq_u8(a, b))
TAB_OF_TWO(sub_epi32, sub_epi32, (uint32x4_t)a - (uint32x4_t)b)
TAB_OF_TWO(add_epi64, add_epi64, (uint64x2_t)a + (uint64x2_t)b)
TAB_OF_TWO(hadd_epi32, hadd_epi32, vpaddq_u32((uint32x4_t)a, (uint32x4_t)b))
TAB_OF_TWO(cmpeq_epi32, cmpeq_epi32, vceqq_u32((uint32x4_t)a, (uint32x4_t)b))
TAB_OF_TWO(cmpgt_epi32, cmpgt_epi32, vcgtq_s32((int32x4_t)a, (int32x4_t)b))
TAB_OF_TWO(mullo_epi32, mullo_epi32, (uint32x4_t)a *(uint32x4_t)b)
TAB_OF_TWO(sad_epu8, sad_epu8, vpaddlq_u32(vpaddlq_u16(vpaddlq_u8(vabdq_u8(a, b)))))

/* Each rounds by itself, as it does on other processors. */
TAB_OF_TWO(add_ps, add_ps, vaddq_f32((float32x4_t)a, (float32x4_t)b))
TAB_OF_TWO(sub_ps, sub_ps, vsubq_f32((float32x4_t)a, (float32x4_t)b))
TAB_OF_TWO(mul_ps, mul_ps, vmulq_f32((float32x4_t)a, (float32x4_t)b))
#define _mm256_or_ps _mm256_or_si256
#define _mm256_andnot_ps _mm256_andnot_si256
#define _mm256_setzero_ps _mm256_setzero_si256
#define _mm256_extractf128_ps _mm256_extracti128_si256
#define _mm256_castps256_ps128 _mm256_castsi256_si128
#define _mm_add_ss _mm_add_ps /* only the first sum is in use */
#define _mm_movehl_ps(A, B) _mm_unpackhi_epi64((B), (A))
#define _mm_movehdup_ps(A) _mm_shuffle_epi32((A), 0xB1) /* and here the first and the third number */
#define _mm_cvtss_f32(A) vgetq_lane_f32((float32x4_t)(A), 0)

static inline __m256i _mm256_cvtepi32_ps(__m256i a) {
    return (__m256i){(__m128i)vcvtq_f32_s32((int32x4_t)a.low), (__m128i)vcvtq_f32_s32((int32x4_t)a.high)};
}

/* The upper halves of products, and sums of two products of bytes, the second ones with a sign. */
TAB_OF_TWO(mulhi_epi16, mulhi_epi16,
           vuzp2q_s16((int16x8_t)vmull_s16(vget_low_s16((int16x8_t)a), vget_low_s16((int16x8_t)b)),
                      (int16x8_t)vmull_high_s16((int16x8_t)a, (int16x8_t)b)))
TAB_OF_TWO(mulhi_epu16, mulhi_epu16,
           vuzp2q_u16((uint16x8_t)vmull_u16(vget_low_u16((uint16x8_t)a), vget_low_u16((uint16x8_t)b)),
                      (uint16x8_t)vmull_high_u16((uint16x8_t)a, (uint16x8_t)b)))
TAB_OF_TWO(maddubs_epi16, maddubs_epi16,
           vqaddq_s16((int16x8_t)(a & (__m128i)vdupq_n_u16(255)) * ((int16x8_t)((uint16x8_t)b << 8) >> 8),
                      (int16x8_t)((uint16x8_t)a >> 8) * ((int16x8_t)b >> 8)))

TAB_OF_TWO(madd_epi16, madd_epi16,
           vpaddq_s32(vmull_s16(vget_low_s16((int16x8_t)a), vget_low_s16((int16x8_t)b)),
                      vmull_high_s16((int16x8_t)a, (int16x8_t)b)))

/* A place from 128 on gives 0, and any other one counts by its last four bits. */
TAB_OF_TWO(shuffle_epi8, shuffle_epi8, vqtbl1q_u8(a, b &vdupq_n_u8(0x8F)))
TAB_OF_TWO(packs_epi16, packs_epi16, vqmovn_high_s16(vqmovn_s16((int16x8_t)a), (int16x8_t)b))
TAB_OF_TWO(packus_epi16, packus_epi16, vqmovun_high_s16(vqmovun_s16((int16x8_t)a), (int16x8_t)b))
TAB_OF_TWO(unpacklo_epi8, unpacklo_epi8, vzip1q_u8(a, b))
TAB_OF_TWO(unpackhi_epi8, unpackhi_epi8, vzip2q_u8(a, b))
TAB_OF_TWO(unpacklo_epi16, unpacklo_epi16, vzip1q_u16((uint16x8_t)a, (uint16x8_t)b))
TAB_OF_TWO(unpackhi_epi16, unpackhi_epi16, vzip2q_u16((uint16x8_t)a, (uint16x8_t)b))
TAB_OF_TWO(unpacklo_epi32, unpacklo_epi32, vzip1q_u32((uint32x4_t)a, (uint32x4_t)b))
TAB_OF_TWO(unpackhi_epi32, unpackhi_epi32, vzip2q_u32((uint32x4_t)a, (uint32x4_t)b))
TAB_OF_TWO(unpacklo_epi64, unpacklo_epi64, vzip1q_u64((uint64x2_t)a, (uint64x2_t)b))
TAB_OF_TWO(unpackhi_epi64, unpackhi_epi64, vzip2q_u64((uint64x2_t)a, (uint64x2_t)b))

TAB_SHIFT(slli_epi16, (uint16x8_t)a << n)
TAB_SHIFT(srli_epi16, (uint16x8_t)a >> n)
TAB_SHIFT(srai_epi16, (int16x8_t)a >> n)
TAB_SHIFT(slli_epi32, (uint32x4_t)a << n)
TAB_SHIFT(srai_epi32, (int32x4_t)a >> n)
TAB_SHIFT(srli_epi32, (uint32x4_t)a >> n)

/* By bytes. The numbers have to be constants, which only macros pass on. */
#define _mm_slli_si128(A, N) vextq_u8(vdupq_n_u8(0), (A), 16 - (N))
#define _mm_srli_si128(A, N) vextq_u8((A), vdupq_n_u8(0), (N))
#define _mm256_srli_si256(A, N) ((__m256i){_mm_srli_si128((A).low, (N)), _mm_srli_si128((A).high, (N))})
#define _mm_alignr_epi8(A, B, N) vextq_u8((B), (A), (N))
#define _mm_insert_epi8(A, V, N) vsetq_lane_u8((uint8_t)(V), (A), (N))
#define _mm_extract_epi32(A, N) vgetq_lane_s32((int32x4_t)(A), (N))
#define _mm_extract_epi16(A, N) vgetq_lane_u16((uint16x8_t)(A), (N))
#define _mm_setr_epi8(...) ((__m128i)(int8x16_t){__VA_ARGS__})
#define _mm_setr_epi32(...) ((__m128i)(int32x4_t){__VA_ARGS__})
#define _mm256_setr_epi8(...) tab_bytes_of((const int8_t[32]){__VA_ARGS__})
#define _mm256_setr_epi32(...) tab_bytes_of((const int8_t *)(const int32_t[8]){__VA_ARGS__})

static inline __m256i tab_bytes_of(const int8_t *p) {
    return (__m256i){(__m128i)vld1q_s8(p), (__m128i)vld1q_s8(p + 16)};
}

/* For the first or the last place, and for 0x00 and 0xFF: all that is in use. */
static inline __m128i _mm_blend_epi32(__m128i a, __m128i b, int n) {
    const uint32x4_t x = (uint32x4_t)a;
    const uint32x4_t y = (uint32x4_t)b;
    return (__m128i)((n == 1) ? vcopyq_laneq_u32(x, 0, y, 0) : vcopyq_laneq_u32(x, 3, y, 3));
}

/* For four times the first place or the last one, for halves that change places, and for neighbours that do. */
static inline __m128i _mm_shuffle_epi32(__m128i a, int n) {
    const uint32x4_t v = (uint32x4_t)a;
    return (__m128i)((n == 0)      ? vdupq_laneq_u32(v, 0)
                     : (n == 0x4E) ? vextq_u32(v, v, 2)
                     : (n == 0xB1) ? vrev64q_u32(v)
                                   : vdupq_laneq_u32(v, 3));
}

/* For even numbers. */
static inline __m256i _mm256_shuffle_ps(__m256i a, __m256i b, int n) {
    (void)n;
    return (__m256i){(__m128i)vuzp1q_u32((uint32x4_t)a.low, (uint32x4_t)b.low),
                     (__m128i)vuzp1q_u32((uint32x4_t)a.high, (uint32x4_t)b.high)};
}

static inline __m256i _mm256_abs_epi8(__m256i a) {
    return (__m256i){(__m128i)vabsq_s8((int8x16_t)a.low), (__m128i)vabsq_s8((int8x16_t)a.high)};
}

/* A bit for every byte, which is 0x00 or 0xFF. */
static inline int _mm256_movemask_epi8(__m256i a) {
    const uint8x16_t bit = (uint8x16_t)vdupq_n_u64(0x8040201008040201U);
    const uint8x16_t pairs = vpaddq_u8(a.low & bit, a.high & bit);
    const uint8x16_t fours = vpaddq_u8(pairs, pairs);
    return vgetq_lane_s32((int32x4_t)vpaddq_u8(fours, fours), 0);
}

/* The upper bit of each number. */
static inline int _mm_movemask_ps(__m128i a) {
    return (int)vaddvq_u32(vshlq_u32((uint32x4_t)a >> 31, (int32x4_t){0, 1, 2, 3}));
}

static inline int _mm256_movemask_ps(__m256i a) {
    return _mm_movemask_ps(a.low) | _mm_movemask_ps(a.high) << 4;
}

static inline void _mm256_maskstore_epi32(int *p, __m256i mask, __m256i a) {
    const uint32x4x2_t masks = {{(uint32x4_t)mask.low, (uint32x4_t)mask.high}};
    const uint32x4x2_t from = {{(uint32x4_t)a.low, (uint32x4_t)a.high}};
    for (int i = 0; i < 8; ++i) { /* what is masked may not be there */
        if (masks.val[i / 4][i % 4] != 0U) {
            p[i] = (int)from.val[i / 4][i % 4];
        }
    }
}

static inline __m128i _mm_cmplt_epi32(__m128i a, __m128i b) {
    return _mm_cmpgt_epi32(b, a);
}

static inline __m128i _mm_blendv_epi8(__m128i a, __m128i b, __m128i mask) {
    return vbslq_u8((__m128i)((int8x16_t)mask >> 7), b, a);
}

static inline __m256i _mm256_blendv_epi8(__m256i a, __m256i b, __m256i mask) {
    return (__m256i){_mm_blendv_epi8(a.low, b.low, mask.low), _mm_blendv_epi8(a.high, b.high, mask.high)};
}

static inline __m128i _mm_broadcastb_epi8(__m128i a) {
    return vdupq_laneq_u8(a, 0);
}

static inline bool tab_all_set(__m128i a) {
    return vminvq_u8(a) == 255U;
}

static inline __m128i _mm_setzero_si128(void) {
    return vdupq_n_u8(0);
}

static inline __m128i _mm_cvtsi32_si128(int v) {
    return (__m128i)vsetq_lane_s32(v, vdupq_n_s32(0), 0);
}

static inline int _mm_cvtsi128_si32(__m128i a) {
    return vgetq_lane_s32((int32x4_t)a, 0);
}

static inline __m128i _mm_loadu_si128(const __m128i *p) {
    return vld1q_u8((const uint8_t *)p);
}

static inline void _mm_storeu_si128(__m128i *p, __m128i a) {
    vst1q_u8((uint8_t *)p, a);
}

static inline __m128i _mm_loadl_epi64(const __m128i *p) {
    return vcombine_u8(vld1_u8((const uint8_t *)p), vdup_n_u8(0));
}

static inline void _mm_storel_epi64(__m128i *p, __m128i a) {
    vst1_u8((uint8_t *)p, vget_low_u8(a));
}

#define _mm_castsi128_ps(A) (A)
#define _mm_castsi128_pd(A) (A)
static inline void _mm_storeh_pd(double *p, __m128i a) {
    vst1_u8((uint8_t *)p, vget_high_u8(a));
}

static inline __m256i _mm256_loadu_si256(const __m256i *p) {
    return tab_bytes_of((const int8_t *)p);
}

static inline void _mm256_storeu_si256(__m256i *p, __m256i a) {
    vst1q_u8((uint8_t *)p, a.low);
    vst1q_u8((uint8_t *)p + 16, a.high);
}
#define _mm256_store_si256 _mm256_storeu_si256

static inline __m256i _mm256_setzero_si256(void) {
    return (__m256i){vdupq_n_u8(0), vdupq_n_u8(0)};
}

/* Between halves and wholes. What is not said about the upper half may be anything. */
static inline __m256i _mm256_setr_m128i(__m128i low, __m128i high) {
    return (__m256i){low, high};
}

static inline __m256i _mm256_broadcastsi128_si256(__m128i a) {
    return (__m256i){a, a};
}
#define _mm256_castsi128_si256 _mm256_broadcastsi128_si256
#define _mm256_castsi256_si128(A) ((A).low)
#define _mm256_castsi256_ps(A) (A)
#define _mm256_castps_si256(A) (A)

static inline __m128i _mm256_extracti128_si256(__m256i a, int n) {
    return (n == 0) ? a.low : a.high;
}

static inline __m256i _mm256_inserti128_si256(__m256i a, __m128i b, int n) {
    return (n == 0) ? (__m256i){b, a.high} : (__m256i){a.low, b};
}

static inline __m256i _mm256_broadcastd_epi32(__m128i a) {
    return _mm256_broadcastsi128_si256(_mm_shuffle_epi32(a, 0));
}

static inline __m256i _mm256_cvtepu8_epi16(__m128i a) {
    return (__m256i){(__m128i)vmovl_u8(vget_low_u8(a)), (__m128i)vmovl_high_u8(a)};
}

static inline __m256i _mm256_permute2x128_si256(__m256i a, __m256i b, int n) {
    const __m256i low = (n & 2) != 0 ? b : a;
    const __m256i high = (n & 32) != 0 ? b : a;
    return (__m256i){(n & 1) != 0 ? low.high : low.low, (n & 16) != 0 ? high.high : high.low};
}

static inline uint64x1_t tab_part(__m256i a, int n) {
    const uint64x2_t half = (uint64x2_t)((n & 2) != 0 ? a.high : a.low);
    return (n & 1) != 0 ? vget_high_u64(half) : vget_low_u64(half);
}

static inline __m256i _mm256_permute4x64_epi64(__m256i a, int n) {
    return (__m256i){(__m128i)vcombine_u64(tab_part(a, n), tab_part(a, n >> 2)),
                     (__m128i)vcombine_u64(tab_part(a, n >> 4), tab_part(a, n >> 6))};
}

/* Picks any of eight numbers for each place. */
static inline __m256i _mm256_permutevar8x32_epi32(__m256i a, __m256i places) {
    const uint8x16x2_t from = {{a.low, a.high}};
    const uint32x4_t step = vdupq_n_u32(0x04040404);
    const uint32x4_t first = vdupq_n_u32(0x03020100);
    const uint32x4_t low = ((uint32x4_t)places.low & 7U) * step + first;
    const uint32x4_t high = ((uint32x4_t)places.high & 7U) * step + first;
    return (__m256i){vqtbl2q_u8(from, (__m128i)low), vqtbl2q_u8(from, (__m128i)high)};
}

static inline __m256i _mm256_blendv_ps(__m256i a, __m256i b, __m256i mask) {
    return (__m256i){vbslq_u8((__m128i)((int32x4_t)mask.low >> 31), b.low, a.low),
                     vbslq_u8((__m128i)((int32x4_t)mask.high >> 31), b.high, a.high)};
}

static inline __m256i _mm256_srlv_epi32(__m256i a, __m256i by) {
    return (__m256i){(__m128i)((uint32x4_t)a.low >> (uint32x4_t)by.low),
                     (__m128i)((uint32x4_t)a.high >> (uint32x4_t)by.high)};
}

static inline __m256i _mm256_srl_epi32(__m256i a, __m128i by) {
    return _mm256_srli_epi32(a, _mm_cvtsi128_si32(by));
}

#endif

#endif
