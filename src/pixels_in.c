#include "pixels_in.h"

#include <string.h>

#include "cpu.h"
#include "little.h"
#include "near.h"

#if TAB_X86
#include <immintrin.h>
#endif

static TAB_INLINE uint32_t distance_of(uint32_t code, uint32_t width) {
    if (code > TAB_NEAR_CODES) {
        return code - TAB_NEAR_CODES;
    }
    const int64_t distance = tab_near[code - 1U][0] + (int64_t)tab_near[code - 1U][1] * width;
    return (distance < 1) ? 1U : (uint32_t)distance;
}

/* Takes a red, a blue or an alpha. */
static TAB_INLINE uint32_t take_byte(tab_in *in, const uint32_t *parts, const tab_group *g, tab_code code,
                                     const uint16_t *entries) {
    return tab_take_symbol(in, parts, g, code, TAB_BYTE_BITS, entries[in->held & ((1U << TAB_BYTE_BITS) - 1U)]);
}

/* Takes the rest of a copy whose green symbol has been taken. */
static TAB_INLINE void take_copy(tab_in *in, const uint32_t *parts, const tab_group *g, uint32_t symbol, uint32_t width,
                                 uint32_t *length, uint32_t *distance) {
    *length = tab_take_value(in, symbol - TAB_FIRST_LENGTH);
    tab_in_refill(in);
    const uint32_t e = g->distance[in->held & ((1U << TAB_DISTANCE_BITS) - 1U)];
    const uint32_t code = tab_take_symbol(in, parts, g, TAB_DISTANCE_CODE, TAB_DISTANCE_BITS, e);
    *distance = distance_of(tab_take_value(in, code), width);
}

static TAB_INLINE uint32_t take_rest(tab_in *in, const uint32_t *parts, const tab_group *g, uint32_t green) {
    if (g->is_green_only) {
        return g->rest | green << 8U;
    }
    const uint32_t red = take_byte(in, parts, g, TAB_RED_CODE, g->red);
    const uint32_t blue = take_byte(in, parts, g, TAB_BLUE_CODE, g->blue);
    if (g->has_one_alpha) {
        return g->rest | red << 16U | green << 8U | blue;
    }
    tab_in_refill(in);
    return take_byte(in, parts, g, TAB_ALPHA_CODE, g->alpha) << 24U | red << 16U | green << 8U | blue;
}

#if TAB_X86
#define PATTERN_8(D, FROM)                                                                                             \
    (FROM) % (D), (FROM + 1) % (D), (FROM + 2) % (D), (FROM + 3) % (D), (FROM + 4) % (D), (FROM + 5) % (D),            \
        (FROM + 6) % (D), (FROM + 7) % (D)
#define PATTERN(D) [D] = {PATTERN_8(D, 0), PATTERN_8(D, 8), PATTERN_8(D, 16), PATTERN_8(D, 24)}

/* Repeats what stands in the bytes before, which are fewer than 16. There is room for 32 bytes more. */
static TAB_AVX2 inline void repeat_quickly(uint8_t *to, size_t apart, size_t left) {
    static const uint8_t patterns[16][32] = {PATTERN(3), PATTERN(4),  PATTERN(6), PATTERN(8),
                                             PATTERN(9), PATTERN(12), PATTERN(15)};
    static const uint8_t steps[16] = {[3] = 30, [4] = 32, [6] = 30, [8] = 32, [9] = 27, [12] = 24, [15] = 30};
    const __m256i order = _mm256_loadu_si256((const __m256i *)(const void *)patterns[apart]);
    const __m128i from = _mm_loadu_si128((const __m128i *)(const void *)(to - apart));
    const __m256i v = _mm256_shuffle_epi8(_mm256_broadcastsi128_si256(from), order);
    const size_t step = steps[apart];
    for (const uint8_t *stop = to + left; to < stop; to += step) {
        _mm256_storeu_si256((__m256i *)(void *)to, v);
    }
}
#endif

/* Copies pixels to where they may overlap those behind them. */
static TAB_INLINE void copy_pixels(uint8_t *to, uint32_t distance, uint32_t count, uint32_t bytes, const uint8_t *end,
                                   bool has_avx2) {
    size_t left = (size_t)count * bytes;
    size_t apart = (size_t)distance * bytes;
    const uint8_t *from = to - apart;
    if ((size_t)(end - to) >= left + 32U) {
        const uint8_t *stop = to + left;
        if (apart >= 32U) {
            for (; to < stop; to += 32, from += 32) {
                memcpy(to, from, 32);
            }
            return;
        }
        if (apart >= 16U) {
            for (; to < stop; to += 16, from += 16) {
                memcpy(to, from, 16);
            }
            return;
        }
#if TAB_X86
        if (has_avx2) {
            repeat_quickly(to, apart, left);
            return;
        }
#endif
    }
    (void)has_avx2;
    while (left > apart) { /* what repeats grows with each part */
        memcpy(to, from, apart);
        to += apart;
        left -= apart;
        apart *= 2U;
    }
    memcpy(to, from, left);
}

enum {
    MOST_UNCHECKED = 1 << 16, /* pixels that are read before a look whether the stream is over */
};

typedef struct place {
    uint32_t x, y;
} place;

/* Moves over pixels without a division, since most steps stay in their row. */
static TAB_INLINE void move(place *p, uint32_t pixels, uint32_t width) {
    p->x += pixels;
    while (p->x >= width) {
        p->x -= width;
        p->y += 1U;
    }
}

static TAB_INLINE const tab_group *group_at(const tab_stream *s, place p) {
    if (s->tiles == NULL) {
        return s->groups.at;
    }
    const uint32_t across = (s->width + (1U << s->tile_bits) - 1U) >> s->tile_bits;
    return &s->groups.at[s->tiles[(size_t)(p.y >> s->tile_bits) * across + (p.x >> s->tile_bits)]];
}

/* How many pixels follow with the same group for sure, or fewer, as a stream may end long before its pixels do. */
static TAB_INLINE uint32_t stay_at(const tab_stream *s, place p) {
    if (s->tiles == NULL) {
        return MOST_UNCHECKED;
    }
    const uint32_t tile = 1U << s->tile_bits;
    const uint32_t in_tile = tile - (p.x & (tile - 1U));
    return (in_tile < s->width - p.x) ? in_tile : s->width - p.x;
}

enum {
    HASH = 0x1e35a7bd, /* the format's, by which a pixel finds its place in the cache */
};

/* Whether the 16 bytes from p on are those that begin a pixel before. */
static inline bool goes_on(const uint8_t *p, uint32_t bytes) {
#if TAB_X86
    const __m128i a = _mm_loadu_si128((const __m128i *)(const void *)p);
    const __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(p - bytes));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(a, b)) == 0xFFFF;
#else
    return memcmp(p, p - bytes, 16) == 0;
#endif
}

/* The same for 64 bytes. */
static inline bool goes_on_long(const uint8_t *p, uint32_t bytes) {
#if TAB_X86
    __m128i all = _mm_set1_epi8(-1);
    for (uint32_t i = 0; i < 64U; i += 16U) {
        const __m128i a = _mm_loadu_si128((const __m128i *)(const void *)(p + i));
        const __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(p + i - bytes));
        all = _mm_and_si128(all, _mm_cmpeq_epi8(a, b));
    }
    return _mm_movemask_epi8(all) == 0xFFFF;
#else
    return memcmp(p, p - bytes, 64) == 0;
#endif
}

static inline uint32_t slot_of(uint32_t pixel, uint32_t shift) {
    return pixel * (uint32_t)HASH >> shift;
}

static inline void remember_stored(uint32_t *cache, uint32_t shift, const tab_paint *paint, const uint8_t *p,
                                   uint32_t bytes) {
    uint32_t stored;
    if (bytes == 4U) {
        memcpy(&stored, p, 4);
        stored = paint->is_coded ? stored : tab_little32(stored);
    } else { /* the byte before is there for sure, the one behind is not */
        memcpy(&stored, p - 1, 4);
        stored = tab_little32(stored) >> 8U | paint->always;
    }
    cache[slot_of(tab_paint_undo(paint, stored), shift)] = stored;
}

/*
 * Puts pixels that were copied into the cache, which has them as they are stored, but for stretches that repeat the
 * pixel before. There is one before p.
 */
static inline void remember_painted(uint32_t *cache, uint32_t shift, const tab_paint *paint, const uint8_t *p,
                                    uint32_t count, uint32_t bytes) {
    const uint32_t each = 16U / bytes;
    remember_stored(cache, shift, paint, p, bytes);
    uint32_t i = 1;
    for (; (count - i) * bytes >= 16U; i += each) {
        while ((count - i) * bytes >= 64U + 16U && goes_on_long(p + (size_t)i * bytes, bytes)) {
            i += 64U / bytes;
        }
        if (goes_on(p + (size_t)i * bytes, bytes)) {
            continue;
        }
        for (uint32_t k = i; k < i + each; ++k) {
            remember_stored(cache, shift, paint, p + (size_t)k * bytes, bytes);
        }
    }
    for (; i < count; ++i) {
        remember_stored(cache, shift, paint, p + (size_t)i * bytes, bytes);
    }
}

#if TAB_X86
/* How eight stored pixels are taken apart. */
typedef struct eight {
    __m256i wide; /* spreads stored pixels to 4 bytes each */
    __m256i coded; /* the same as they are coded, but for the green that was added */
    __m256i green; /* green below red and blue, and 0 elsewhere */
    __m256i always;
    __m128i shift;
} eight;

static TAB_AVX2 inline eight eight_of(const tab_paint *paint, uint32_t bytes, uint32_t shift) {
    const int8_t b = (int8_t)bytes;
    const int8_t red = (int8_t)(paint->red_at / 8U);
    const int8_t blue = (int8_t)(paint->blue_at / 8U);
    const int8_t alpha = (bytes == 4U) ? 3 : -128;
    __m128i wide = _mm_setr_epi8(0, 1, 2, alpha, b, b, b, b, 0, 0, 0, 0, 0, 0, 0, 0);
    __m128i coded = _mm_setr_epi8(blue, 1, red, alpha, b, b, b, b, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m128i ones = _mm_set1_epi32((bytes == 4U) ? 0x04040404 : 0x00030303);
    const __m128i steps = _mm_mullo_epi32(ones, _mm_setr_epi32(0, 1, 2, 3));
    wide = _mm_add_epi8(_mm_shuffle_epi32(wide, 0), steps);
    coded = _mm_add_epi8(_mm_shuffle_epi32(coded, 0), steps);
    const int green = paint->adds_green ? (int)0x80018001U : (int)0x80808080U;
    return (eight){
        .wide = _mm256_broadcastsi128_si256(wide),
        .coded = _mm256_broadcastsi128_si256(coded),
        .green = _mm256_broadcastsi128_si256(
            _mm_add_epi32(_mm_set1_epi32(green), _mm_setr_epi32(0, 0x00040004, 0x00080008, 0x000C000C))),
        .always = _mm256_set1_epi32((int)paint->always),
        .shift = _mm_cvtsi32_si128((int)shift),
    };
}

/* Puts eight stored pixels into the cache, unless each is the one before it. */
static TAB_AVX2 inline void remember_eight(uint32_t *cache, const eight *e, const uint8_t *p, uint32_t bytes) {
    const __m128i low = _mm_loadu_si128((const __m128i *)(const void *)p);
    const __m128i high = _mm_loadu_si128((const __m128i *)(const void *)(p + (size_t)8U * bytes - 16U));
    const __m128i low_before = _mm_loadu_si128((const __m128i *)(const void *)(p - bytes));
    const __m128i high_before = _mm_loadu_si128((const __m128i *)(const void *)(p + (size_t)7U * bytes - 16U));
    const __m128i same = _mm_and_si128(_mm_cmpeq_epi8(low, low_before), _mm_cmpeq_epi8(high, high_before));
    if (_mm_movemask_epi8(same) == 0xFFFF) {
        return;
    }
    const __m128i upper = (bytes == 4U) ? high : _mm_srli_si128(high, 4);
    const __m256i v = _mm256_inserti128_si256(_mm256_castsi128_si256(low), upper, 1);
    const __m256i stored = _mm256_or_si256(_mm256_shuffle_epi8(v, e->wide), e->always);
    __m256i coded = _mm256_or_si256(_mm256_shuffle_epi8(v, e->coded), e->always);
    coded = _mm256_sub_epi8(coded, _mm256_shuffle_epi8(coded, e->green));
    const __m256i slots = _mm256_srl_epi32(_mm256_mullo_epi32(coded, _mm256_set1_epi32(HASH)), e->shift);
    uint32_t value[8];
    uint32_t slot[8];
    _mm256_storeu_si256((__m256i *)(void *)value, stored);
    _mm256_storeu_si256((__m256i *)(void *)slot, slots);
    for (uint32_t i = 0; i < 8U; ++i) {
        cache[slot[i]] = value[i];
    }
}

/*
 * The same as remember_painted for pixels that end at p, of which there are count and 8 more before. To put the last
 * ones into the cache again changes nothing, so a rest is done with those before it.
 */
static TAB_AVX2 inline void remember_quickly(uint32_t *cache, const eight *e, const uint8_t *p, uint32_t count,
                                             uint32_t bytes) {
    for (; count > 8U; count -= 8U) {
        const uint8_t *from = p - (size_t)count * bytes;
        while (count * bytes >= 64U + 32U && goes_on_long(from, bytes)) {
            from += (size_t)(64U / bytes) * bytes;
            count -= 64U / bytes;
        }
        remember_eight(cache, e, from, bytes);
    }
    remember_eight(cache, e, p - (size_t)8U * bytes, bytes);
}
#endif

/* What the compiler shall know about a picture, to make code for each case. */
typedef struct traits {
    uint32_t bytes;
    bool has_cache;
    bool is_coded; /* pixels are stored as they are coded */
    bool has_avx2;
} traits;

static TAB_INLINE void remember(uint32_t *cache, uint32_t shift, const tab_paint *paint, const uint8_t *end,
                                uint32_t count, uint32_t there, traits is) {
#if TAB_X86
    if (is.has_avx2 && there > 8U) {
        const eight e = eight_of(paint, is.bytes, shift);
        remember_quickly(cache, &e, end, count, is.bytes);
        return;
    }
#endif
    (void)there;
    remember_painted(cache, shift, paint, end - (size_t)count * is.bytes, count, is.bytes);
}

static TAB_INLINE tab_result read_pixels(tab_in *stream, const tab_stream *s, const tab_paint *paint, uint32_t *cache,
                                         tab_span *span, uint32_t most, traits is) {
    tab_in in = *stream;
    const uint32_t *parts = s->groups.parts;
    const uint32_t size = s->width * s->height;
    const uint32_t shift = 32U - s->cache_bits;
    const uint32_t least = (is.has_cache && !is.is_coded && paint->always != 0U) ? 0xFF000000U : 0U;
    const uint8_t *end = span->end;
    uint8_t *to = span->next;
    uint32_t i = span->done;
    place p = {.x = i % s->width, .y = i / s->width};
    tab_in_refill(&in);
    while (i < most) {
        const tab_group *g = group_at(s, p);
        const uint32_t stay = stay_at(s, p);
        const uint32_t stop = (stay < most - i) ? i + stay : most;
        const uint32_t begin = i;
        while (i < stop) {
            const uint32_t e = g->green[in.held & ((1U << TAB_GREEN_BITS) - 1U)];
            tab_in_refill(&in);
            const uint32_t symbol = tab_take_symbol(&in, parts, g, TAB_GREEN_CODE, TAB_GREEN_BITS, e);
            if (symbol < TAB_FIRST_LENGTH || symbol >= TAB_KEPT_CACHED) {
                uint32_t stored;
                if (symbol < TAB_FIRST_LENGTH) {
                    const uint32_t pixel = take_rest(&in, parts, g, symbol);
                    if (pixel < least) {
                        return TAB_UNFIT;
                    }
                    stored = is.is_coded                                 ? pixel
                             : (!is.has_cache && paint->colours != NULL) ? paint->colours[symbol]
                                                                         : tab_paint_of(paint, pixel);
                    if (is.has_cache) {
                        cache[slot_of(pixel, shift)] = stored;
                    }
                } else {
                    const uint32_t at = symbol - TAB_KEPT_CACHED;
                    stored = cache[at];
                    if (stored < least) { /* a place that is still empty stands for black without alpha */
                        return TAB_UNFIT;
                    }
                    cache[(stored != 0U) ? at : 0U] = stored; /* that black belongs into the first place */
                }
                stored = is.is_coded ? stored : tab_little32(stored); /* coded ones are read back as numbers */
                memcpy(to, &stored, (is.bytes == 4U || end - to >= 4) ? 4 : 3);
                to += is.bytes;
                i += 1U;
                continue;
            }
            uint32_t length;
            uint32_t distance;
            take_copy(&in, parts, g, symbol, s->width, &length, &distance);
            if (distance > i || length > size - i) {
                return TAB_BROKEN;
            }
            copy_pixels(to, distance, length, is.bytes, end, is.has_avx2);
            to += (size_t)length * is.bytes;
            i += length;
            if (is.has_cache && distance > 1U) {
                remember(cache, shift, paint, to, (distance < length) ? distance : length, i, is);
            }
        }
        move(&p, i - begin, s->width);
        if (tab_in_is_over(&in)) {
            return TAB_BROKEN;
        }
    }
    *stream = in;
    span->next = to;
    span->done = i;
    return TAB_FINE;
}

/* The same code for each kind of picture, which compilers make faster when they know the kind and the processor. */
static TAB_INLINE tab_result read_any(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache,
                                      tab_span *span, uint32_t most, bool has_avx2) {
#define READ(BYTES, CACHED, CODED)                                                                                     \
    read_pixels(in, s, paint, cache, span, most,                                                                       \
                (traits){.bytes = (BYTES), .has_cache = (CACHED), .is_coded = (CODED), .has_avx2 = has_avx2})
    const bool has_cache = s->cache_bits != 0U;
    if (paint->is_coded) {
        return has_cache ? READ(4U, true, true) : READ(4U, false, true);
    }
    if (paint->bytes == 3U) {
        return has_cache ? READ(3U, true, false) : READ(3U, false, false);
    }
    return has_cache ? READ(4U, true, false) : READ(4U, false, false);
#undef READ
}

#if TAB_X86
static TAB_AVX2 tab_result read_quickly(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache,
                                        tab_span *span, uint32_t most) {
    return read_any(in, s, paint, cache, span, most, true);
}
#endif

tab_result tab_read_pixels(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache, tab_span *span,
                           uint32_t most) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return read_quickly(in, s, paint, cache, span, most);
    }
#endif
    return read_any(in, s, paint, cache, span, most, false);
}
