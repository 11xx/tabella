#include "pixels_in.h"

#include <string.h>

#include "cpu.h"
#include "near.h"

#if TAB_X86
#include <emmintrin.h>
#endif

/* The end of a length or a distance: its symbol says how many bits follow. */
static inline uint32_t take_value(tab_in *in, uint32_t symbol) {
    if (symbol < 4U) {
        return symbol + 1U;
    }
    const uint32_t bits = (symbol - 2U) >> 1U;
    const uint32_t value = ((2U + (symbol & 1U)) << bits) + (uint32_t)(in->held & ((1U << bits) - 1U)) + 1U;
    tab_in_drop(in, bits);
    return value;
}

static inline uint32_t distance_of(uint32_t code, uint32_t width) {
    if (code > TAB_NEAR_CODES) {
        return code - TAB_NEAR_CODES;
    }
    const int64_t distance = tab_near[code - 1U][0] + (int64_t)tab_near[code - 1U][1] * width;
    return (distance < 1) ? 1U : (uint32_t)distance;
}

/* Takes the rest of a copy whose green symbol has been taken. */
static inline void take_copy(tab_in *in, const uint32_t *entries, const tab_group *g, uint32_t symbol, uint32_t width,
                             uint32_t *length, uint32_t *distance) {
    *length = take_value(in, symbol - TAB_FIRST_LENGTH);
    tab_in_refill(in);
    *distance = distance_of(take_value(in, tab_take_symbol(in, entries, g->distance)), width);
}

static inline uint32_t take_rest(tab_in *in, const uint32_t *entries, const tab_group *g, uint32_t green) {
    if (g->is_green_only) {
        return g->rest | green << 8U;
    }
    if (g->pairs != NULL) {
        const uint32_t pair = g->pairs[in->held & ((1U << TAB_PAIR_BITS) - 1U)];
        const uint32_t bits = pair >> 8U & 255U;
        if (__builtin_expect(bits != 0U, 1)) {
            tab_in_drop(in, bits);
            return g->rest | (pair & 0x00FF00FFU) | green << 8U;
        }
    }
    const uint32_t red = tab_take_symbol(in, entries, g->red);
    const uint32_t blue = tab_take_symbol(in, entries, g->blue);
    if (g->alpha.mask != 0U) {
        tab_in_refill(in);
    }
    const uint32_t alpha = tab_take_symbol(in, entries, g->alpha);
    return alpha << 24U | red << 16U | green << 8U | blue;
}

/* Copies pixels to where they may overlap those behind them. */
static inline void copy_pixels(uint8_t *to, uint32_t distance, uint32_t count, uint32_t bytes, const uint8_t *end) {
    size_t left = (size_t)count * bytes;
    size_t apart = (size_t)distance * bytes;
    const uint8_t *from = to - apart;
    if (apart >= 32U && (size_t)(end - to) >= left + 32U) {
        for (const uint8_t *stop = to + left; to < stop; to += 32, from += 32) {
            memcpy(to, from, 32);
        }
        return;
    }
    if (apart >= 16U && (size_t)(end - to) >= left + 16U) {
        for (const uint8_t *stop = to + left; to < stop; to += 16, from += 16) {
            memcpy(to, from, 16);
        }
        return;
    }
    while (left > apart) { /* what repeats grows with each part */
        memcpy(to, from, apart);
        to += apart;
        left -= apart;
        apart *= 2U;
    }
    memcpy(to, from, left);
}

typedef struct place {
    uint32_t x, y;
} place;

/* Moves over pixels without a division, since most steps stay in their row. */
static inline void move(place *p, uint32_t pixels, uint32_t width) {
    p->x += pixels;
    while (p->x >= width) {
        p->x -= width;
        p->y += 1U;
    }
}

static inline const tab_group *group_at(const tab_stream *s, place p) {
    if (s->tiles == NULL) {
        return s->groups.at;
    }
    const uint32_t across = (s->width + (1U << s->tile_bits) - 1U) >> s->tile_bits;
    return &s->groups.at[s->tiles[(size_t)(p.y >> s->tile_bits) * across + (p.x >> s->tile_bits)]];
}

/* How many pixels follow with the same group for sure. */
static inline uint32_t stay_at(const tab_stream *s, place p) {
    if (s->tiles == NULL) {
        return UINT32_MAX;
    }
    const uint32_t tile = 1U << s->tile_bits;
    const uint32_t in_tile = tile - (p.x & (tile - 1U));
    return (in_tile < s->width - p.x) ? in_tile : s->width - p.x;
}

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
    return pixel * 0x1e35a7bdU >> shift;
}

/*
 * Puts pixels that were copied into the cache, but for stretches that repeat the pixel before. Whether single ones do
 * is not asked, as putting them there costs less than a wrong guess about the answer.
 */
static inline void remember(uint32_t *cache, uint32_t shift, const uint32_t *p, uint32_t count) {
    cache[slot_of(p[0], shift)] = p[0];
    uint32_t i = 1;
    for (; i + 8U <= count; i += 8U) {
        if (goes_on((const uint8_t *)(const void *)(p + i), 4) &&
            goes_on((const uint8_t *)(const void *)(p + i + 4), 4)) {
            continue;
        }
        for (uint32_t k = i; k < i + 8U; ++k) {
            cache[slot_of(p[k], shift)] = p[k];
        }
    }
    for (; i < count; ++i) {
        cache[slot_of(p[i], shift)] = p[i];
    }
}

static inline void remember_stored(uint32_t *cache, uint32_t shift, const tab_paint *paint, const uint8_t *p,
                                   uint32_t bytes) {
    uint32_t stored;
    if (bytes == 4U) {
        memcpy(&stored, p, 4);
    } else { /* the byte before is there for sure, the one behind is not */
        memcpy(&stored, p - 1, 4);
        stored = stored >> 8U | paint->always;
    }
    cache[slot_of(tab_paint_undo(paint, stored), shift)] = stored;
}

/* The same for stored pixels, of which there is one before p. The cache has them as they are stored. */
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

static inline __attribute__((always_inline)) tab_result read_pixels(tab_in *stream, const tab_stream *s,
                                                                    uint32_t *cache, uint32_t *done, uint32_t most,
                                                                    uint32_t *out, bool has_cache) {
    tab_in in = *stream;
    const uint32_t *entries = s->groups.entries;
    const uint32_t size = s->width * s->height;
    const uint32_t shift = 32U - s->cache_bits;
    uint32_t i = *done;
    place p = {.x = i % s->width, .y = i / s->width};
    while (i < most) {
        const tab_group *g = group_at(s, p);
        const uint32_t stay = stay_at(s, p);
        const uint32_t stop = (stay < most - i) ? i + stay : most;
        const uint32_t begin = i;
        while (i < stop) {
            tab_in_refill(&in);
            const uint32_t symbol = tab_take_symbol(&in, entries, g->green);
            if (symbol < TAB_FIRST_LENGTH) {
                const uint32_t pixel = take_rest(&in, entries, g, symbol);
                out[i++] = pixel;
                if (has_cache) {
                    cache[slot_of(pixel, shift)] = pixel;
                }
            } else if (symbol >= TAB_FIRST_CACHED) {
                out[i++] = cache[symbol - TAB_FIRST_CACHED];
            } else {
                uint32_t length;
                uint32_t distance;
                take_copy(&in, entries, g, symbol, s->width, &length, &distance);
                if (distance > i || length > size - i) {
                    return TAB_BROKEN;
                }
                copy_pixels((uint8_t *)(void *)(out + i), distance, length, 4,
                            (const uint8_t *)(const void *)(out + size));
                if (has_cache) {
                    const uint32_t fresh = (distance < length) ? distance : length;
                    remember(cache, shift, out + i + length - fresh, fresh);
                }
                i += length;
            }
        }
        move(&p, i - begin, s->width);
        if (tab_in_is_over(&in)) {
            return TAB_BROKEN;
        }
    }
    *stream = in;
    *done = i;
    return TAB_FINE;
}

static inline __attribute__((always_inline)) tab_result read_painted(tab_in *stream, const tab_stream *s,
                                                                     const tab_paint *paint, uint32_t *cache,
                                                                     uint8_t *out, uint32_t bytes, bool has_cache) {
    tab_in in = *stream;
    const uint32_t *entries = s->groups.entries;
    const uint32_t size = s->width * s->height;
    const uint32_t shift = 32U - s->cache_bits;
    const uint8_t *end = out + (size_t)size * bytes;
    uint32_t i = 0;
    place p = {0};
    while (i < size) {
        const tab_group *g = group_at(s, p);
        const uint32_t stay = stay_at(s, p);
        const uint32_t stop = (stay < size - i) ? i + stay : size;
        const uint32_t begin = i;
        uint8_t *to = out + (size_t)i * bytes;
        while (i < stop) {
            tab_in_refill(&in);
            const uint32_t symbol = tab_take_symbol(&in, entries, g->green);
            if (symbol < TAB_FIRST_LENGTH || symbol >= TAB_FIRST_CACHED) {
                uint32_t stored;
                if (symbol < TAB_FIRST_LENGTH) {
                    const uint32_t pixel = take_rest(&in, entries, g, symbol);
                    stored = tab_paint_of(paint, pixel);
                    if (has_cache) {
                        cache[slot_of(pixel, shift)] = stored;
                    }
                } else {
                    stored = cache[symbol - TAB_FIRST_CACHED];
                }
                memcpy(to, &stored, (bytes == 4U || end - to >= 4) ? 4 : 3);
                to += bytes;
                i += 1U;
                continue;
            }
            uint32_t length;
            uint32_t distance;
            take_copy(&in, entries, g, symbol, s->width, &length, &distance);
            if (distance > i || length > size - i) {
                return TAB_BROKEN;
            }
            copy_pixels(to, distance, length, bytes, end);
            to += (size_t)length * bytes;
            i += length;
            if (has_cache) {
                const uint32_t fresh = (distance < length) ? distance : length;
                remember_painted(cache, shift, paint, to - (size_t)fresh * bytes, fresh, bytes);
            }
        }
        move(&p, i - begin, s->width);
        if (tab_in_is_over(&in)) {
            return TAB_BROKEN;
        }
    }
    *stream = in;
    return TAB_FINE;
}

#define READ_PIXELS(CACHED) read_pixels(in, s, cache, done, most, out, CACHED)
#define READ_PAINTED(BYTES, CACHED) read_painted(in, s, paint, cache, out, BYTES, CACHED)

/* The same code, which compilers make faster when they know the processor. */
#if TAB_X86
static TAB_AVX2 tab_result read_pixels_avx2(tab_in *in, const tab_stream *s, uint32_t *cache, uint32_t *done,
                                            uint32_t most, uint32_t *out) {
    return (s->cache_bits != 0U) ? READ_PIXELS(true) : READ_PIXELS(false);
}

static TAB_AVX2 tab_result read_painted_avx2(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache,
                                             uint8_t *out) {
    if (paint->bytes == 3U) {
        return (s->cache_bits != 0U) ? READ_PAINTED(3, true) : READ_PAINTED(3, false);
    }
    return (s->cache_bits != 0U) ? READ_PAINTED(4, true) : READ_PAINTED(4, false);
}
#endif

tab_result tab_read_pixels(tab_in *in, const tab_stream *s, uint32_t *cache, uint32_t *done, uint32_t most,
                           uint32_t *out) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return read_pixels_avx2(in, s, cache, done, most, out);
    }
#endif
    return (s->cache_bits != 0U) ? READ_PIXELS(true) : READ_PIXELS(false);
}

tab_result tab_read_painted(tab_in *in, const tab_stream *s, const tab_paint *paint, uint32_t *cache, uint8_t *out) {
#if TAB_X86
    if (tab_cpu_has_avx2()) {
        return read_painted_avx2(in, s, paint, cache, out);
    }
#endif
    if (paint->bytes == 3U) {
        return (s->cache_bits != 0U) ? READ_PAINTED(3, true) : READ_PAINTED(3, false);
    }
    return (s->cache_bits != 0U) ? READ_PAINTED(4, true) : READ_PAINTED(4, false);
}
