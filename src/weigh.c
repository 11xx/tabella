#include "weigh.h"

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

/* Eight symbols are summed up side by side, so that vector code gives the same. */
static tab_weights weigh_plainly(const uint32_t *a, const uint32_t *b, uint32_t symbols) {
    tab_weights w = {0};
    float lanes[8] = {0};
    for (uint32_t s = 0; s < symbols; ++s) {
        const uint32_t n = a[s] + ((b != NULL) ? b[s] : 0U);
        if (n != 0U) {
            w.total += n;
            w.used += 1U;
            lanes[s & 7U] += (float)n * tab_log2((float)n);
        }
    }
    w.weighed = ((lanes[0] + lanes[4]) + (lanes[2] + lanes[6])) + ((lanes[1] + lanes[5]) + (lanes[3] + lanes[7]));
    return w;
}

#if TAB_X86
static inline TAB_AVX2 __m256 log2_quickly(__m256 f) {
    const __m256 one = _mm256_set1_ps(1.0F);
    const __m256i bits = _mm256_castps_si256(f);
    const __m256 whole = _mm256_cvtepi32_ps(_mm256_sub_epi32(_mm256_srli_epi32(bits, 23), _mm256_set1_epi32(127)));
    const __m256i rest = _mm256_and_si256(bits, _mm256_set1_epi32(0x7FFFFF));
    const __m256 x = _mm256_sub_ps(_mm256_or_ps(_mm256_castsi256_ps(rest), one), one);
    __m256 y = _mm256_sub_ps(_mm256_mul_ps(_mm256_set1_ps(0.08212F), x), _mm256_set1_ps(0.23904F));
    y = _mm256_add_ps(_mm256_set1_ps(0.43872F), _mm256_mul_ps(x, y));
    y = _mm256_mul_ps(_mm256_mul_ps(x, _mm256_sub_ps(one, x)), y);
    return _mm256_add_ps(whole, _mm256_add_ps(x, y));
}

static TAB_AVX2 tab_weights weigh_quickly(const uint32_t *a, const uint32_t *b, uint32_t symbols) {
    __m256 weighed = _mm256_setzero_ps();
    __m256i total = _mm256_setzero_si256();
    __m256i unused = total;
    for (uint32_t s = 0; s < symbols; s += 8U) {
        __m256i n = _mm256_loadu_si256((const __m256i *)(const void *)(a + s));
        if (b != NULL) {
            n = _mm256_add_epi32(n, _mm256_loadu_si256((const __m256i *)(const void *)(b + s)));
        }
        const __m256i none = _mm256_cmpeq_epi32(n, _mm256_setzero_si256());
        unused = _mm256_add_epi32(unused, none);
        if (_mm256_movemask_epi8(none) == -1) {
            continue;
        }
        total = _mm256_add_epi32(total, n);
        const __m256 f = _mm256_cvtepi32_ps(n);
        const __m256 bits = _mm256_mul_ps(f, log2_quickly(f));
        weighed = _mm256_add_ps(weighed, _mm256_andnot_ps(_mm256_castsi256_ps(none), bits));
    }
    const __m128 four = _mm_add_ps(_mm256_castps256_ps128(weighed), _mm256_extractf128_ps(weighed, 1));
    const __m128 two = _mm_add_ps(four, _mm_movehl_ps(four, four));
    const __m128i t = _mm_add_epi32(_mm256_castsi256_si128(total), _mm256_extracti128_si256(total, 1));
    const __m128i u = _mm_add_epi32(_mm256_castsi256_si128(unused), _mm256_extracti128_si256(unused, 1));
    const __m128i both = _mm_hadd_epi32(_mm_hadd_epi32(t, u), _mm_setzero_si128());
    return (tab_weights){
        .total = (uint32_t)_mm_cvtsi128_si32(both),
        .used = symbols + (uint32_t)_mm_extract_epi32(both, 1),
        .weighed = _mm_cvtss_f32(_mm_add_ss(two, _mm_movehdup_ps(two))),
    };
}
#endif

tab_weights tab_weigh(const uint32_t *a, const uint32_t *b, uint32_t symbols) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return weigh_quickly(a, b, symbols);
    }
#endif
    return weigh_plainly(a, b, symbols);
}
