#include "lossy_colours.h"

#include <stddef.h>
#include <string.h>

#include "cpu.h"

#if TAB_X86
#include <immintrin.h>
#endif

/*
 * Recommendation 601 with luma from 16 to 235: what a step of luma, and of chroma for red, green and blue, adds in
 * 64ths of a step of colour, times 256. The rest makes up for 16 and 128, and rounds.
 */
enum {
    LUMA = 19077,
    V_RED = 26149,
    U_GREEN = 6419,
    V_GREEN = 13320,
    U_BLUE = 33050,
    RED = -14234,
    GREEN = 8708,
    BLUE = -17685,
};

static uint8_t byte_of(int32_t value) {
    return (uint8_t)((value < 0) ? 0 : (value > 255 * 64 + 63) ? 255 : value >> 6);
}

/* The value for pixel x between the nearest four, which count 9, 3, 3 and 1. */
static int32_t between(const uint8_t *const lines[2], uint32_t x, uint32_t last) {
    const uint32_t near = x / 2U;
    const uint32_t far = (x % 2U != 0U) ? (near < last ? near + 1U : near) : (near > 0U ? near - 1U : near);
    return (9 * lines[0][near] + 3 * lines[0][far] + 3 * lines[1][near] + lines[1][far] + 8) >> 4;
}

static void paint(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out) {
    const uint32_t last = (line->width - 1U) / 2U;
    for (uint32_t x = 0; x < line->width; ++x, out += bytes) {
        const int32_t light = line->luma[x] * LUMA >> 8;
        const int32_t u = between(line->u, x, last);
        const int32_t v = between(line->v, x, last);
        out[is_blue_first ? 2 : 0] = byte_of(light + (v * V_RED >> 8) + RED);
        out[1] = byte_of(light - (u * U_GREEN >> 8) - (v * V_GREEN >> 8) + GREEN);
        out[is_blue_first ? 0 : 2] = byte_of(light + (u * U_BLUE >> 8) + BLUE);
        if (bytes == 4U) {
            out[3] = (line->alpha != NULL) ? line->alpha[x] : 255U;
        }
    }
}

#if TAB_X86

enum {
    AT_ONCE = 32, /* pixels */
};

/* From two lines of chroma, the near one counting 3, the 16 values from k on. */
static inline TAB_AVX2 __m256i mix_lines(const uint8_t *const lines[2], ptrdiff_t k) {
    const __m256i near = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)(const void *)(lines[0] + k)));
    const __m256i far = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)(const void *)(lines[1] + k)));
    return _mm256_add_epi16(_mm256_add_epi16(near, far), _mm256_slli_epi16(near, 1));
}

/* The chroma of 32 pixels, times 256. The lines begin with the value of the first two pixels, and go on around them. */
static inline TAB_AVX2 void spread(const uint8_t *const lines[2], __m256i out[2]) {
    const __m256i middle = mix_lines(lines, 0);
    const __m256i mask = _mm256_set1_epi16(-16);
    const __m256i three =
        _mm256_add_epi16(_mm256_add_epi16(middle, _mm256_slli_epi16(middle, 1)), _mm256_set1_epi16(8));
    const __m256i even = _mm256_add_epi16(three, mix_lines(lines, -1));
    const __m256i odd = _mm256_add_epi16(three, mix_lines(lines, 1));
    const __m256i left = _mm256_slli_epi16(_mm256_and_si256(even, mask), 4);
    const __m256i right = _mm256_slli_epi16(_mm256_and_si256(odd, mask), 4);
    const __m256i low = _mm256_unpacklo_epi16(left, right);
    const __m256i high = _mm256_unpackhi_epi16(left, right);
    out[0] = _mm256_permute2x128_si256(low, high, 0x20);
    out[1] = _mm256_permute2x128_si256(low, high, 0x31);
}

/* The colours of 32 pixels, each packed in the order 0 to 7, 16 to 23, 8 to 15, 24 to 31. */
typedef struct colours {
    __m256i red, green, blue;
} colours;

static inline TAB_AVX2 colours mix_colours(__m256i luma, const __m256i u[2], const __m256i v[2]) {
    const __m256i light[2] = {
        _mm256_mulhi_epu16(_mm256_slli_epi16(_mm256_cvtepu8_epi16(_mm256_castsi256_si128(luma)), 8),
                           _mm256_set1_epi16(LUMA)),
        _mm256_mulhi_epu16(_mm256_slli_epi16(_mm256_cvtepu8_epi16(_mm256_extracti128_si256(luma, 1)), 8),
                           _mm256_set1_epi16(LUMA)),
    };
    __m256i red[2];
    __m256i green[2];
    __m256i blue[2];
    for (uint32_t i = 0; i < 2U; ++i) {
        const __m256i for_red = _mm256_mulhi_epu16(v[i], _mm256_set1_epi16(V_RED));
        const __m256i for_blue = _mm256_mulhi_epu16(u[i], _mm256_set1_epi16((int16_t)(U_BLUE - 65536)));
        const __m256i for_green = _mm256_add_epi16(_mm256_mulhi_epu16(u[i], _mm256_set1_epi16(U_GREEN)),
                                                   _mm256_mulhi_epu16(v[i], _mm256_set1_epi16(V_GREEN)));
        red[i] = _mm256_add_epi16(_mm256_add_epi16(light[i], for_red), _mm256_set1_epi16(RED));
        green[i] = _mm256_sub_epi16(_mm256_add_epi16(light[i], _mm256_set1_epi16(GREEN)), for_green);
        /* Blue needs all 16 bits, and what would be below 0 stays there. */
        blue[i] = _mm256_subs_epu16(_mm256_add_epi16(light[i], for_blue), _mm256_set1_epi16(-BLUE));
        red[i] = _mm256_srai_epi16(red[i], 6);
        green[i] = _mm256_srai_epi16(green[i], 6);
        blue[i] = _mm256_srli_epi16(blue[i], 6);
    }
    return (colours){_mm256_packus_epi16(red[0], red[1]), _mm256_packus_epi16(green[0], green[1]),
                     _mm256_packus_epi16(blue[0], blue[1])};
}

/* Stores 32 pixels. With 3 bytes a pixel, 8 bytes behind them change too. */
static inline TAB_AVX2 void store(colours c, __m256i alpha, uint32_t bytes, bool is_blue_first, uint8_t *out) {
    const __m256i first = is_blue_first ? c.blue : c.red;
    const __m256i third = is_blue_first ? c.red : c.blue;
    const __m256i a = _mm256_unpacklo_epi8(first, c.green);
    const __m256i b = _mm256_unpackhi_epi8(first, c.green);
    const __m256i d = _mm256_unpacklo_epi8(third, alpha);
    const __m256i e = _mm256_unpackhi_epi8(third, alpha);
    const __m256i parts[4] = {_mm256_unpacklo_epi16(a, d), _mm256_unpackhi_epi16(a, d), _mm256_unpacklo_epi16(b, e),
                              _mm256_unpackhi_epi16(b, e)};
    for (uint32_t i = 0; i < 4U; ++i) {
        const __m256i low = parts[i & 2U];
        const __m256i high = parts[(i & 2U) + 1U];
        __m256i row =
            (i % 2U == 0U) ? _mm256_permute2x128_si256(low, high, 0x20) : _mm256_permute2x128_si256(low, high, 0x31);
        if (bytes == 3U) {
            const __m256i tight = _mm256_setr_epi8(0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1, 0, 1, 2, 4,
                                                   5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1);
            row =
                _mm256_permutevar8x32_epi32(_mm256_shuffle_epi8(row, tight), _mm256_setr_epi32(0, 1, 2, 4, 5, 6, 3, 7));
        }
        _mm256_storeu_si256((__m256i *)(void *)(out + (size_t)i * 8U * bytes), row);
    }
}

static inline TAB_AVX2 void paint_32(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out) {
    __m256i u[2];
    __m256i v[2];
    spread(line->u, u);
    spread(line->v, v);
    const __m256i luma = _mm256_loadu_si256((const __m256i *)(const void *)line->luma);
    __m256i alpha = _mm256_set1_epi8(-1);
    if (bytes == 4U && line->alpha != NULL) {
        alpha = _mm256_loadu_si256((const __m256i *)(const void *)line->alpha);
        alpha = _mm256_permute4x64_epi64(alpha, 0xD8);
    }
    store(mix_colours(luma, u, v), alpha, bytes, is_blue_first, out);
}

/* The next 32 pixels, or fewer, where nothing may be read or stored behind the line. */
static TAB_AVX2 void paint_end(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out) {
    uint8_t in[4][AT_ONCE / 2 + 2];
    uint8_t luma[AT_ONCE] = {0};
    uint8_t alpha[AT_ONCE] = {0};
    uint8_t made[AT_ONCE * 4 + 8];
    const uint32_t pixels = (line->width < AT_ONCE) ? line->width : AT_ONCE;
    const uint32_t left = (line->width + 1U) / 2U;
    const uint32_t count = (left > AT_ONCE / 2 + 1) ? AT_ONCE / 2 + 1 : left;
    const uint8_t *const from[4] = {line->u[0], line->u[1], line->v[0], line->v[1]};
    for (uint32_t i = 0; i < 4U; ++i) {
        memcpy(in[i], from[i] - 1, count + 1U);
        memset(in[i] + count + 1U, from[i][count - 1U], sizeof in[i] - count - 1U);
    }
    memcpy(luma, line->luma, pixels);
    if (line->alpha != NULL) {
        memcpy(alpha, line->alpha, pixels);
    }
    const tab_lossy_line whole = {
        .luma = luma,
        .u = {in[0] + 1, in[1] + 1},
        .v = {in[2] + 1, in[3] + 1},
        .alpha = (line->alpha != NULL) ? alpha : NULL,
    };
    paint_32(&whole, bytes, is_blue_first, made);
    memcpy(out, made, (size_t)pixels * bytes);
}

static inline __attribute__((always_inline)) TAB_AVX2 void paint_any(tab_lossy_line line, uint32_t bytes,
                                                                     bool is_blue_first, uint8_t *out) {
    while (line.width > 0U) {
        if (line.width < AT_ONCE + 3U) { /* a value of chroma has to follow, and room for 8 bytes */
            paint_end(&line, bytes, is_blue_first, out);
        } else {
            paint_32(&line, bytes, is_blue_first, out);
        }
        const uint32_t done = (line.width < AT_ONCE) ? line.width : AT_ONCE;
        line.width -= done;
        line.luma += done;
        line.alpha = (line.alpha != NULL) ? line.alpha + done : NULL;
        for (uint32_t i = 0; i < 2U; ++i) {
            line.u[i] += done / 2U;
            line.v[i] += done / 2U;
        }
        out += (size_t)done * bytes;
    }
}

static TAB_AVX2 void paint_quickly(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out) {
    if (bytes == 3U) {
        paint_any(*line, 3, is_blue_first, out);
    } else {
        paint_any(*line, 4, is_blue_first, out);
    }
}

#endif

void tab_lossy_paint(const tab_lossy_line *line, uint32_t bytes, bool is_blue_first, uint8_t *out) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        paint_quickly(line, bytes, is_blue_first, out);
        return;
    }
#endif
    paint(line, bytes, is_blue_first, out);
}
