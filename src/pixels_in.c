#include "pixels_in.h"

#include <string.h>

#include "near.h"

/* The end of a length or a distance: its symbol says how many bits follow. */
static inline uint32_t take_value(wt_in *in, uint32_t symbol) {
    if (symbol < 4U) {
        return symbol + 1U;
    }
    const uint32_t bits = (symbol - 2U) >> 1U;
    const uint32_t value = ((2U + (symbol & 1U)) << bits) + (uint32_t)(in->held & ((1U << bits) - 1U)) + 1U;
    wt_in_drop(in, bits);
    return value;
}

static inline uint32_t distance_of(uint32_t code, uint32_t width) {
    if (code > WT_NEAR_CODES) {
        return code - WT_NEAR_CODES;
    }
    const int64_t distance = wt_near[code - 1U][0] + (int64_t)wt_near[code - 1U][1] * width;
    return (distance < 1) ? 1U : (uint32_t)distance;
}

/* Takes the rest of a copy whose green symbol has been taken. */
static inline void take_copy(wt_in *in, const uint32_t *entries, const wt_group *g, uint32_t symbol, uint32_t width,
                             uint32_t *length, uint32_t *distance) {
    *length = take_value(in, symbol - WT_FIRST_LENGTH);
    wt_in_refill(in);
    *distance = distance_of(take_value(in, wt_take_symbol(in, entries, g->distance)), width);
}

static inline uint32_t take_rest(wt_in *in, const uint32_t *entries, const wt_group *g, uint32_t green) {
    if (g->is_green_only) {
        return g->rest | green << 8U;
    }
    const uint32_t red = wt_take_symbol(in, entries, g->red);
    const uint32_t blue = wt_take_symbol(in, entries, g->blue);
    if (g->alpha.mask != 0U) {
        wt_in_refill(in);
    }
    const uint32_t alpha = wt_take_symbol(in, entries, g->alpha);
    return alpha << 24U | red << 16U | green << 8U | blue;
}

/* Copies pixels to where they may overlap those behind them. */
static inline void copy_pixels(uint8_t *to, uint32_t distance, uint32_t count, uint32_t bytes, const uint8_t *end) {
    size_t left = (size_t)count * bytes;
    size_t apart = (size_t)distance * bytes;
    const uint8_t *from = to - apart;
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

static inline const wt_group *group_at(const wt_stream *s, place p) {
    if (s->tiles == NULL) {
        return s->groups.at;
    }
    const uint32_t across = (s->width + (1U << s->tile_bits) - 1U) >> s->tile_bits;
    return &s->groups.at[s->tiles[(size_t)(p.y >> s->tile_bits) * across + (p.x >> s->tile_bits)]];
}

/* How many pixels follow with the same group for sure. */
static inline uint32_t stay_at(const wt_stream *s, place p) {
    if (s->tiles == NULL) {
        return UINT32_MAX;
    }
    const uint32_t tile = 1U << s->tile_bits;
    const uint32_t in_tile = tile - (p.x & (tile - 1U));
    return (in_tile < s->width - p.x) ? in_tile : s->width - p.x;
}

static inline void remember(uint32_t *cache, uint32_t shift, const uint32_t *p, uint32_t count) {
    uint32_t before = p[0];
    cache[before * 0x1e35a7bdU >> shift] = before;
    for (uint32_t i = 1; i < count; ++i) {
        if (p[i] != before) {
            before = p[i];
            cache[before * 0x1e35a7bdU >> shift] = before;
        }
    }
}

wt_result wt_read_pixels(wt_in *stream, const wt_stream *s, uint32_t *cache, uint32_t *done, uint32_t most,
                         uint32_t *out) {
    wt_in in = *stream;
    const uint32_t *entries = s->groups.entries;
    const uint32_t size = s->width * s->height;
    const uint32_t shift = 32U - s->cache_bits;
    const bool has_cache = s->cache_bits != 0U;
    uint32_t i = *done;
    place p = {.x = i % s->width, .y = i / s->width};
    while (i < most) {
        const wt_group *g = group_at(s, p);
        const uint32_t stay = stay_at(s, p);
        const uint32_t stop = (stay < most - i) ? i + stay : most;
        const uint32_t begin = i;
        while (i < stop) {
            wt_in_refill(&in);
            const uint32_t symbol = wt_take_symbol(&in, entries, g->green);
            if (symbol < WT_FIRST_LENGTH) {
                const uint32_t pixel = take_rest(&in, entries, g, symbol);
                out[i++] = pixel;
                if (has_cache) {
                    cache[pixel * 0x1e35a7bdU >> shift] = pixel;
                }
            } else if (symbol >= WT_FIRST_CACHED) {
                out[i++] = cache[symbol - WT_FIRST_CACHED];
            } else {
                uint32_t length;
                uint32_t distance;
                take_copy(&in, entries, g, symbol, s->width, &length, &distance);
                if (distance > i || length > size - i) {
                    return WT_BROKEN;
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
        if (wt_in_is_over(&in)) {
            return WT_BROKEN;
        }
    }
    *stream = in;
    *done = i;
    return WT_FINE;
}

static inline __attribute__((always_inline)) wt_result read_painted(wt_in *stream, const wt_stream *s,
                                                                    const wt_paint *paint, uint8_t *out,
                                                                    uint32_t bytes) {
    wt_in in = *stream;
    const uint32_t *entries = s->groups.entries;
    const uint32_t size = s->width * s->height;
    const uint8_t *end = out + (size_t)size * bytes;
    uint32_t i = 0;
    place p = {0};
    while (i < size) {
        const wt_group *g = group_at(s, p);
        const uint32_t stay = stay_at(s, p);
        const uint32_t stop = (stay < size - i) ? i + stay : size;
        const uint32_t begin = i;
        uint8_t *to = out + (size_t)i * bytes;
        while (i < stop) {
            wt_in_refill(&in);
            const uint32_t symbol = wt_take_symbol(&in, entries, g->green);
            if (symbol < WT_FIRST_LENGTH) {
                const uint32_t colour = wt_paint_of(paint, take_rest(&in, entries, g, symbol));
                if (bytes == 4U || end - to >= 4) {
                    memcpy(to, &colour, 4);
                } else {
                    memcpy(to, &colour, 3);
                }
                to += bytes;
                i += 1U;
                continue;
            }
            uint32_t length;
            uint32_t distance;
            take_copy(&in, entries, g, symbol, s->width, &length, &distance);
            if (distance > i || length > size - i) {
                return WT_BROKEN;
            }
            copy_pixels(to, distance, length, bytes, end);
            to += (size_t)length * bytes;
            i += length;
        }
        move(&p, i - begin, s->width);
        if (wt_in_is_over(&in)) {
            return WT_BROKEN;
        }
    }
    *stream = in;
    return WT_FINE;
}

wt_result wt_read_painted(wt_in *in, const wt_stream *s, const wt_paint *paint, uint8_t *out) {
    return (paint->bytes == 3U) ? read_painted(in, s, paint, out, 3) : read_painted(in, s, paint, out, 4);
}
