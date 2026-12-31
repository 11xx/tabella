#ifndef TAB_ANY_STREAM_H
#define TAB_ANY_STREAM_H

/*
 * Writes random lossless files that follow RFC 9649 and that no encoder would make: all changes in any order, small
 * images with caches, long codes and codes of one symbol, many groups, and some that no tile uses.
 */
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "near.h"
#include "tabella.h"

enum {
    MOST_SYMBOLS = 256 + 24 + 2048,
    CODES = 5,
    ALPHA = 3,
    DISTANCE = 4,
    HEAD = 25, /* bytes before the first bit of the stream */
};

static uint64_t state;

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

typedef struct bits {
    uint8_t *bytes;
    size_t count, room;
} bits;

static void put(bits *b, uint32_t value, uint32_t count) {
    if (b->count / 8U + 8U > b->room) {
        b->bytes = realloc(b->bytes, b->room * 2U + 64U);
        CHECK(b->bytes != NULL);
        memset(b->bytes + b->room, 0, b->room + 64U);
        b->room = b->room * 2U + 64U;
    }
    for (uint32_t i = 0; i < count; ++i, ++b->count) {
        b->bytes[b->count / 8U] |= (uint8_t)((value >> i & 1U) << (b->count % 8U));
    }
}

typedef struct code {
    uint32_t used;
    uint16_t symbol[MOST_SYMBOLS]; /* those that it has */
    uint8_t length[MOST_SYMBOLS]; /* 0 for the others, and for the only one */
    uint16_t word[MOST_SYMBOLS];
} code;

static void put_symbol(bits *b, const code *c, uint32_t symbol) {
    for (uint32_t left = c->length[symbol]; left > 0U; --left) { /* the first bit is the highest */
        put(b, c->word[symbol] >> (left - 1U) & 1U, 1);
    }
}

/* Gives the symbols that has marks a random full code of at most so many bits. */
static void make_code(code *c, const bool *has, uint32_t symbols, uint32_t most) {
    uint8_t leaf[MOST_SYMBOLS] = {0};
    c->used = 0;
    memset(c->length, 0, sizeof c->length);
    for (uint32_t s = 0; s < symbols; ++s) {
        if (has[s]) {
            c->symbol[c->used++] = (uint16_t)s;
        }
    }
    const uint32_t deep = any(3) * 5U; /* how often the last leaf is split, which makes long codes */
    for (uint32_t n = 1; n < c->used; ++n) {
        uint32_t at = (any(11) < deep) ? n - 1U : any(n);
        while (leaf[at] == most) {
            at = any(n);
        }
        leaf[n] = ++leaf[at];
    }
    for (uint32_t n = c->used; n > 0U; --n) {
        const uint32_t at = any(n);
        c->length[c->symbol[n - 1U]] = leaf[at];
        leaf[at] = leaf[n - 1U];
    }
    uint32_t next = 0;
    for (uint32_t length = 1; length <= most; ++length, next *= 2U) {
        for (uint32_t s = 0; s < symbols; ++s) {
            if (c->length[s] == length) {
                c->word[s] = (uint16_t)next++;
            }
        }
    }
}

typedef struct tokens {
    uint32_t count;
    uint8_t item[MOST_SYMBOLS], more[MOST_SYMBOLS]; /* 16 and above repeat, how often says more */
} tokens;

/* Says the lengths of a code in one of many ways. */
static void list_lengths(tokens *t, const uint8_t *length, uint32_t end) {
    const uint32_t lazy = any(4); /* how often a run is not used */
    uint32_t before = 8;
    t->count = 0;
    for (uint32_t s = 0; s < end;) {
        uint32_t run = 1;
        while (s + run < end && length[s + run] == length[s]) {
            run += 1U;
        }
        uint32_t item = length[s];
        uint32_t taken = 1;
        if (run >= 3U && any(4) >= lazy && (item == 0U || item == before)) {
            const bool is_long = item == 0U && run >= 11U && any(8) != 0U;
            const uint32_t least = is_long ? 11U : 3U;
            const uint32_t most = is_long ? 138U : (item == 0U) ? 10U : 6U;
            taken = (run < most) ? run : most;
            taken = (any(4) == 0U) ? least + any(taken - least + 1U) : taken;
            item = (item != 0U) ? 16U : is_long ? 18U : 17U;
            t->more[t->count] = (uint8_t)(taken - least);
        } else {
            before = (item != 0U) ? item : before;
        }
        t->item[t->count++] = (uint8_t)item;
        s += taken;
    }
}

static void put_normal_code(bits *b, const code *c, uint32_t symbols) {
    static const uint8_t order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8_t length[MOST_SYMBOLS];
    memcpy(length, c->length, sizeof length);
    length[c->symbol[0]] = (c->used > 1U) ? length[c->symbol[0]] : (uint8_t)(1U + any(2) * any(15));
    static tokens t;
    const uint32_t last = c->symbol[c->used - 1U] + 1U;
    const bool is_short = last > 1U && last < symbols && any(2) == 0U; /* zeros at the end are left out */
    list_lengths(&t, length, is_short ? last : symbols);
    bool has[19] = {false};
    for (uint32_t i = 0; i < t.count; ++i) {
        has[t.item[i]] = true;
    }
    static code small;
    make_code(&small, has, 19, 7);
    uint32_t listed = 4;
    for (uint32_t i = 0; i < 19U; ++i) {
        listed = (has[order[i]] && i >= listed) ? i + 1U : listed;
    }
    listed += any(20U - listed);
    put(b, 0, 1);
    put(b, listed - 4U, 4);
    for (uint32_t i = 0; i < listed; ++i) {
        const uint32_t only = (small.used == 1U && has[order[i]]) ? 1U + any(7) : 0U;
        put(b, small.length[order[i]] + only, 3);
    }
    const bool is_counted = t.count > 1U && (is_short || any(3) == 0U);
    put(b, is_counted, 1);
    if (is_counted) {
        const uint32_t count = is_short ? t.count : t.count + any(symbols - t.count + 1U);
        uint32_t step = any(8);
        while ((count - 2U) >> (2U + 2U * step) != 0U) {
            step += 1U;
        }
        put(b, step, 3);
        put(b, count - 2U, 2U + 2U * step);
    }
    for (uint32_t i = 0; i < t.count; ++i) {
        put_symbol(b, &small, t.item[i]);
        put(b, (t.item[i] >= 16U) ? t.more[i] : 0U, (t.item[i] < 16U) ? 0U : (t.item[i] == 18U) ? 7U : t.item[i] - 14U);
    }
}

static void put_code(bits *b, const code *c, uint32_t symbols) {
    if (c->used > 2U || c->symbol[c->used - 1U] > 255U || any(3) == 0U) {
        put_normal_code(b, c, symbols);
        return;
    }
    const uint32_t turn = any(c->used);
    const uint32_t first = c->symbol[turn];
    const uint32_t second = c->symbol[c->used - 1U - turn];
    const bool has_two = c->used == 2U || any(4) == 0U; /* the same one twice is allowed */
    const bool is_byte = first > 1U || any(2) == 0U;
    put(b, 1U | (uint32_t)has_two << 1U | (uint32_t)is_byte << 2U, 3);
    put(b, first, is_byte ? 8 : 1);
    put(b, has_two ? second : 0U, has_two ? 8 : 0);
}

/* Marks some of the symbols from first to end. */
static void choose(bool *has, uint32_t first, uint32_t end, uint32_t kind) {
    const uint32_t some = (kind < 2U) ? kind : 1U + any((kind < 5U) ? 9U : end - first);
    for (uint32_t i = 0; i < some; ++i) {
        has[first + any(end - first)] = true;
    }
    memset(has + first, 1, (kind == 9U) ? end - first : 0U);
}

typedef struct image {
    uint32_t width, height;
    uint32_t cache_bits, greens, reds; /* how many symbols there may be for these colours */
    uint32_t opaque; /* of ten groups, those whose alpha is 255 */
    bool is_main;
} image;

typedef struct group {
    code codes[CODES];
} group;

static void put_group(bits *b, const image *m, group *g) {
    const bool is_opaque = any(10) < m->opaque;
    const uint32_t greens = 280U + ((m->cache_bits != 0U) ? 1U << m->cache_bits : 0U);
    for (uint32_t channel = 0; channel < CODES; ++channel) {
        bool has[MOST_SYMBOLS] = {false};
        const uint32_t symbols = (channel == 0U) ? greens : (channel == DISTANCE) ? 40U : 256U;
        if (channel == 0U) {
            const uint32_t cached = (symbols > 280U) ? any(10) : 0U;
            choose(has, 0, m->greens, (cached != 0U) ? any(10) : 1U + any(9));
            choose(has, 256, 280, any(10));
            choose(has, 280, symbols, cached);
        } else if (channel == ALPHA && is_opaque) {
            has[255] = true;
        } else {
            choose(has, 0, (channel == 1U) ? m->reds : symbols, 1U + any(9));
        }
        make_code(&g->codes[channel], has, symbols, 15);
        put_code(b, &g->codes[channel], symbols);
    }
}

/* What a length or distance takes: how many bits follow its symbol, and the least that it stands for. */
static uint32_t least_of(uint32_t symbol, uint32_t *more) {
    *more = (symbol < 4U) ? 0U : (symbol - 2U) >> 1U;
    return (symbol < 4U) ? symbol + 1U : ((2U + (symbol & 1U)) << *more) + 1U;
}

/* Copies something if it can, and returns how many pixels. */
static uint32_t put_copy(bits *b, const image *m, const group *g, uint32_t symbol, uint32_t *p, uint32_t i) {
    const code *c = &g->codes[DISTANCE];
    const uint32_t far = c->symbol[any(c->used)];
    uint32_t length_bits, far_bits;
    const uint32_t least = least_of(symbol - 256U, &length_bits);
    const uint32_t nearest = least_of(far, &far_bits);
    const uint32_t longest = least + (1U << length_bits) - 1U;
    const uint32_t left = m->width * m->height - i;
    const uint32_t most = (longest < left) ? longest : left;
    const uint32_t length = (least < most && any(4) != 0U) ? least + any(most - least) : most;
    for (uint32_t tries = 0; tries < 4U && least <= left; ++tries) {
        const uint32_t more = (tries < 3U) ? any(1U << far_bits) : 0U;
        const uint32_t n = nearest + more;
        int64_t apart = (int64_t)n - TAB_NEAR_CODES;
        if (n <= TAB_NEAR_CODES) {
            apart = tab_near[n - 1U][0] + (int64_t)tab_near[n - 1U][1] * m->width;
            apart = (apart < 1) ? 1 : apart;
        }
        if (apart > i) {
            continue;
        }
        put_symbol(b, &g->codes[0], symbol);
        put(b, length - least, length_bits);
        put_symbol(b, c, far);
        put(b, more, far_bits);
        for (uint32_t k = 0; k < length; ++k) {
            p[i + k] = p[i + k - (uint32_t)apart];
        }
        return length;
    }
    return 0;
}

/* Puts some pixels from i on, in one of the ways that the group has codes for, and returns how many. */
static uint32_t put_pixels(bits *b, const image *m, const group *g, const uint32_t *cache, uint32_t *p, uint32_t i) {
    const code *greens = &g->codes[0];
    for (uint32_t tries = 0;; ++tries) {
        uint32_t s = greens->symbol[(tries < 9U) ? any(greens->used) : (tries - 9U) % greens->used];
        const bool is_copy = s >= 256U && s < 280U;
        const uint32_t length = is_copy ? put_copy(b, m, g, s, p, i) : 0U;
        if (length != 0U) {
            return length;
        }
        if (is_copy) {
            continue;
        }
        put_symbol(b, greens, s);
        p[i] = (s >= 280U) ? cache[s - 280U] : s << 8U;
        for (uint32_t channel = 1; channel < DISTANCE && s < 256U; ++channel) {
            const code *c = &g->codes[channel];
            const uint32_t value = c->symbol[any(c->used)];
            put_symbol(b, c, value);
            p[i] |= value << ((channel == 1U) ? 16U : (channel == 2U) ? 0U : 24U);
        }
        return 1;
    }
}

static uint32_t tiles_of(uint32_t side, uint32_t tile_bits) {
    return (side + (1U << tile_bits) - 1U) >> tile_bits;
}

static uint32_t *put_image(bits *b, const image *m);

/* The groups of the tiles, of which some may be missing. */
static uint32_t *put_tiles(bits *b, const image *m, uint32_t *tile_bits) {
    *tile_bits = 2U + any(8);
    while (tiles_of(m->width, *tile_bits) * tiles_of(m->height, *tile_bits) > 40000U) {
        *tile_bits += 1U;
    }
    put(b, 1U | (*tile_bits - 2U) << 1U, 4);
    const bool has_many = m->width * m->height > 2000U && any(12) == 0U;
    const image tiles = {
        .width = tiles_of(m->width, *tile_bits),
        .height = tiles_of(m->height, *tile_bits),
        .cache_bits = any(12),
        .greens = has_many ? 256U : 1U + any(30),
        .reds = has_many ? 1U + any(3) : 1U,
    };
    return put_image(b, &tiles);
}

/* Writes an image without what says how it was changed, and returns its pixels. */
static uint32_t *put_image(bits *b, const image *m) {
    put(b, (m->cache_bits != 0U) ? 1U | m->cache_bits << 1U : 0U, (m->cache_bits != 0U) ? 5 : 1);
    uint32_t tile_bits = 0;
    uint32_t *tiles = NULL;
    uint32_t groups = 1;
    if (m->is_main) {
        tiles = (any(3) != 0U) ? put_tiles(b, m, &tile_bits) : NULL;
        put(b, 0, (tiles != NULL) ? 0 : 1);
        const uint32_t count = tiles_of(m->width, tile_bits) * tiles_of(m->height, tile_bits);
        for (uint32_t t = 0; t < count && tiles != NULL; ++t) {
            tiles[t] = tiles[t] >> 8U & 0xFFFFU;
            groups = (tiles[t] >= groups) ? tiles[t] + 1U : groups;
        }
    }
    group *g = calloc(groups, sizeof *g);
    const uint32_t size = m->width * m->height;
    uint32_t *p = calloc(size, sizeof *p);
    CHECK(g != NULL && p != NULL);
    for (uint32_t i = 0; i < groups; ++i) {
        put_group(b, m, &g[i]);
    }
    uint32_t cache[2048] = {0};
    for (uint32_t i = 0; i < size;) {
        const uint32_t tile = (i / m->width >> tile_bits) * tiles_of(m->width, tile_bits) + (i % m->width >> tile_bits);
        const uint32_t end = i + put_pixels(b, m, &g[(tiles != NULL) ? tiles[tile] : 0U], cache, p, i);
        for (; i < end; ++i) {
            if (m->cache_bits != 0U) {
                cache[p[i] * 0x1e35a7bdU >> (32U - m->cache_bits)] = p[i];
            }
        }
    }
    free(tiles);
    free(g);
    return p;
}

static void put_changes(bits *b, uint32_t *width, uint32_t height) {
    uint32_t seen = 0;
    for (uint32_t n = any(8); n > 0U; --n) {
        const uint32_t kind = any(4);
        if ((seen >> kind & 1U) != 0U) {
            continue;
        }
        seen |= 1U << kind;
        put(b, 1U | kind << 1U, 3);
        image m = {.width = *width, .height = height, .cache_bits = any(2) * any(12), .greens = 256, .reds = 256};
        if (kind == 3U) {
            static const uint32_t counts[] = {1, 2, 3, 4, 5, 16, 17, 256};
            m.width = (any(2) == 0U) ? counts[any(8)] : 1U + any(256);
            m.height = 1;
            m.opaque = any(3) * 5U;
            put(b, m.width - 1U, 8);
            *width = tiles_of(*width, (m.width <= 2U) ? 3U : (m.width <= 4U) ? 2U : (m.width <= 16U) ? 1U : 0U);
        } else if (kind != 2U) {
            const uint32_t tile_bits = 2U + any(8);
            m.width = tiles_of(*width, tile_bits);
            m.height = tiles_of(height, tile_bits);
            put(b, tile_bits - 2U, 3);
        }
        free((kind != 2U) ? put_image(b, &m) : NULL);
    }
    put(b, 0, 1);
}

/* Writes a file whose last bits stand in its last byte, but for one that makes the number of bytes even. */
static size_t put_file(bits *b, uint32_t width, uint32_t height) {
    put(b, 0, 32); /* the head takes its place at the end */
    b->count = HEAD * 8U;
    image m = {.width = width, .height = height, .greens = 256, .reds = 256, .is_main = true};
    m.cache_bits = (any(3) == 0U) ? 0U : any(12);
    m.opaque = (any(3) == 0U) ? 0U : 10U - any(2);
    put_changes(b, &m.width, height);
    free(put_image(b, &m));
    const size_t end = (b->count + 7U) / 8U;
    const size_t size = end + (end & 1U);
    memcpy(b->bytes, "RIFF\0\0\0\0WEBPVP8L", 16);
    b->count = 32;
    put(b, (uint32_t)size - 8U, 32);
    b->count = 128;
    put(b, (uint32_t)end - 20U, 32);
    put(b, 0x2F, 8);
    put(b, (width - 1U) | (height - 1U) << 14U | any(2) << 28U, 32);
    return size;
}

#endif
