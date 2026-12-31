/* streams first count [folder]: makes lossy files of random choices, with every mode, coefficient and setting wherever
 * the format allows them, and compares what libwebp reads with what this library reads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>

#include "check.h"
#include "lossy_tables.h"
#include "tabella.h"

enum {
    ROOM = 1 << 22,
};

static uint64_t state;

/* Where the streams of the last file begin: that of the modes, and those of the tokens. */
static size_t starts[9];

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

static bool one_in(uint32_t n) {
    return any(n) == 0U;
}

/* Writes bits with chances, as in section 7 of RFC 6386. */
typedef struct bools {
    uint8_t *bytes;
    size_t size;
    uint32_t bottom; /* the bits that follow the bytes, and 8 more */
    uint32_t range;
    uint32_t bits; /* of bottom before those 8 */
} bools;

static bools open_bools(uint8_t *memory) {
    return (bools){.bytes = memory, .range = 255};
}

static bool put(bools *b, uint32_t chance, bool bit) {
    const uint32_t split = 1U + (((b->range - 1U) * chance) >> 8U);
    b->bottom += bit ? split : 0U;
    b->range = bit ? b->range - split : split;
    for (; b->range < 128U; b->range <<= 1U) {
        b->bottom <<= 1U;
        b->bits += 1U;
        if (b->bits < 8U) {
            continue;
        }
        if (b->bottom >> 16U != 0U) { /* a carry */
            size_t at = b->size;
            while (b->bytes[--at] == 255U) {
                b->bytes[at] = 0;
            }
            b->bytes[at] += 1U;
        }
        CHECK(b->size < ROOM);
        b->bytes[b->size++] = (uint8_t)(b->bottom >> 8U);
        b->bottom &= 255U;
        b->bits = 0;
    }
    return bit;
}

static uint32_t put_number(bools *b, uint32_t value, uint32_t bits) {
    for (uint32_t i = bits; i > 0U; --i) {
        put(b, 128, (value >> (i - 1U) & 1U) != 0U);
    }
    return value;
}

/* A number with its sign that is only there now and then. */
static void put_maybe(bools *b, uint32_t value, uint32_t bits, bool is_there) {
    if (put(b, 128, is_there)) {
        put_number(b, value, bits);
        put(b, 128, one_in(2));
    }
}

static size_t close_bools(bools *b) {
    for (uint32_t i = 0; i < 40U; ++i) {
        put(b, 128, false);
    }
    return b->size;
}

typedef struct choices {
    uint8_t chances[4][8][3][TAB_TOKEN_CHANCES];
    uint8_t segment_chances[3];
    bool has_segments, has_empty;
    bool is_fine; /* small steps, and large coefficients */
    uint32_t empty_chance;
    uint32_t parts;
    uint32_t busy; /* one in so many blocks has large coefficients */
    uint32_t most; /* the largest one, so that no sum needs more than the 16 bits of the format */
} choices;

static void put_head(bools *b, choices *c) {
    put(b, 128, one_in(2));
    put(b, 128, one_in(2));
    c->has_segments = false;
    memset(c->segment_chances, 255, 3);
    if (put(b, 128, one_in(2))) {
        c->has_segments = put(b, 128, !one_in(4));
        if (put(b, 128, !one_in(4))) {
            put(b, 128, one_in(2));
            for (uint32_t i = 0; i < 4U; ++i) {
                put_maybe(b, any(c->is_fine ? 10 : 128), 7, one_in(2));
            }
            for (uint32_t i = 0; i < 4U; ++i) {
                put_maybe(b, any(64), 6, one_in(2));
            }
        }
        for (uint32_t i = 0; c->has_segments && i < 3U; ++i) {
            if (put(b, 128, !one_in(4))) {
                c->segment_chances[i] = (uint8_t)put_number(b, any(256), 8);
            }
        }
    }
    put(b, 128, one_in(3));
    put_number(b, one_in(4) ? 0U : any(64), 6);
    put_number(b, any(8), 3);
    if (put(b, 128, one_in(2)) && put(b, 128, one_in(2))) {
        for (uint32_t i = 0; i < 8U; ++i) {
            put_maybe(b, any(64), 6, one_in(2));
        }
    }
    c->parts = 1U << put_number(b, any(4), 2);
    put_number(b, any(c->is_fine ? 10 : 128), 7);
    for (uint32_t i = 0; i < 5U; ++i) {
        put_maybe(b, any(16), 4, one_in(3) && !c->is_fine);
    }
    put(b, 128, one_in(2));
    memcpy(c->chances, tab_lossy_usual_chances, sizeof c->chances);
    const bool changes = one_in(2);
    for (uint32_t i = 0; i < sizeof c->chances; ++i) {
        if (put(b, (&tab_lossy_change_chances[0][0][0][0])[i], changes && one_in(40))) {
            (&c->chances[0][0][0][0])[i] = (uint8_t)put_number(b, any(256), 8);
        }
    }
    c->has_empty = put(b, 128, one_in(2));
    c->empty_chance = c->has_empty ? put_number(b, any(256), 8) : 0U;
}

/* Follows a tree whose forks lead to other forks or, with 16 added, to an end that is any one of them. */
static uint32_t put_any(bools *b, const uint8_t forks[][2], const uint8_t *chances) {
    uint32_t at = 0;
    while (at < 16U) {
        at = forks[at][put(b, chances[at], one_in(2))];
    }
    return at - 16U;
}

/* Gives whether the block is empty, and *has_means whether its means have a block of their own. */
static bool put_modes(bools *b, const choices *c, uint8_t *above, uint8_t *left, bool *has_means) {
    static const uint8_t large[4][2] = {{4 + 16, 1}, {2, 3}, {16, 2 + 16}, {3 + 16, 1 + 16}};
    static const uint8_t large_chances[4] = {145, 156, 163, 128};
    static const uint8_t chroma[3][2] = {{16, 1}, {17, 2}, {18, 19}};
    static const uint8_t chroma_chances[3] = {142, 114, 183};
    static const uint8_t small[9][2] = {{16, 1},  {17, 2}, {18, 3}, {4, 6},  {19, 5},
                                        {21, 22}, {20, 7}, {23, 8}, {24, 25}};
    if (c->has_segments) {
        const bool is_later = put(b, c->segment_chances[0], one_in(2));
        put(b, c->segment_chances[is_later ? 2 : 1], one_in(2));
    }
    const bool is_empty = c->has_empty && put(b, c->empty_chance, one_in(3));
    const uint32_t mode = put_any(b, large, large_chances);
    *has_means = mode != 4U;
    for (uint32_t i = 0; i < 16U; ++i) {
        const uint8_t *chances = tab_lossy_mode_chances[above[i % 4U]][left[i / 4U]];
        const uint8_t own = (uint8_t)((mode == 4U) ? put_any(b, small, chances) : mode);
        above[i % 4U] = own;
        left[i / 4U] = own;
    }
    put_any(b, chroma, chroma_chances);
    return is_empty;
}

static void put_large(bools *b, const uint8_t *chances, uint32_t value) {
    static const uint8_t more[6][12] = {
        {159},
        {165, 145},
        {173, 148, 140},
        {176, 155, 140, 135},
        {180, 157, 141, 134, 130},
        {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129},
    };
    if (!put(b, chances[3], value > 4U)) {
        if (put(b, chances[4], value > 2U)) {
            put(b, chances[5], value > 3U);
        }
        return;
    }
    uint32_t class = 0;
    while (class < 5U && value >= 3U + (4U << class)) {
        class += 1U;
    }
    if (put(b, chances[6], class >= 2U)) {
        put(b, chances[9U + (uint32_t)put(b, chances[8], class >= 4U)], class % 2U != 0U);
    } else {
        put(b, chances[7], class == 1U);
    }
    const uint32_t extra = value - 3U - (2U << class);
    const uint32_t bits = (class == 5U) ? 11U : class + 1U;
    for (uint32_t i = 0; i < bits; ++i) {
        put(b, more[class][i], (extra >> (bits - 1U - i) & 1U) != 0U);
    }
}

static bool put_block(bools *b, const choices *c, uint32_t kind, uint32_t near) {
    static const uint8_t bands[16] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7};
    const uint32_t first = (kind == 0U) ? 1U : 0U;
    const uint32_t end = one_in(3) ? first : one_in(2) ? first + any(17U - first) : first + any(3);
    const bool is_large = one_in(c->busy);
    bool was_zero = false;
    for (uint32_t i = first; i < 16U; ++i) {
        const uint8_t *chances = c->chances[kind][bands[i]][near];
        if (!was_zero && !put(b, chances[0], i < end)) {
            return i > first;
        }
        const uint32_t value = (was_zero && i >= end) ? 1U
                               : one_in(3)            ? 0U
                               : is_large             ? any(any(c->most) + 1U)
                                                      : any(3);
        was_zero = !put(b, chances[1], value != 0U);
        near = (value > 2U) ? 2U : value;
        if (value != 0U) {
            if (put(b, chances[2], value > 1U)) {
                put_large(b, chances, value);
            }
            put(b, 128, one_in(2));
        }
    }
    return true;
}

typedef struct near {
    uint8_t luma[4], chroma[4], means;
} near;

static void put_coefficients(bools *b, const choices *c, bool has_means, near *above, near *left) {
    if (has_means) {
        above->means = left->means = put_block(b, c, 1, (uint32_t)above->means + left->means);
    }
    for (uint32_t i = 0; i < 16U; ++i) {
        uint8_t *up = &above->luma[i % 4U];
        uint8_t *side = &left->luma[i / 4U];
        *up = *side = put_block(b, c, has_means ? 0 : 3, (uint32_t)*up + *side);
    }
    for (uint32_t i = 0; i < 8U; ++i) {
        uint8_t *up = &above->chroma[i / 4U * 2U + i % 2U];
        uint8_t *side = &left->chroma[i / 2U];
        *up = *side = put_block(b, c, 2, (uint32_t)*up + *side);
    }
}

static uint8_t *add_little(uint8_t *p, size_t value, uint32_t bytes) {
    for (uint32_t i = 0; i < bytes; ++i) {
        *p++ = (uint8_t)(value >> (8U * i));
    }
    return p;
}

static size_t join(uint8_t *file, uint32_t width, uint32_t height, const bools *modes, const bools *tokens,
                   uint32_t parts) {
    uint8_t *p = file + 20;
    p = add_little(p, any(4) << 1U | 1U << 4U | modes->size << 5U, 3);
    p = add_little(p, 0x2A019DU, 3);
    p = add_little(p, width | any(4) << 14U, 2);
    p = add_little(p, height | any(4) << 14U, 2);
    starts[0] = (size_t)(p - file);
    memcpy(p, modes->bytes, modes->size);
    p += modes->size;
    for (uint32_t i = 0; i + 1U < parts; ++i) {
        p = add_little(p, tokens[i].size, 3);
    }
    for (uint32_t i = 0; i < parts; ++i) {
        starts[i + 1U] = (size_t)(p - file);
        memcpy(p, tokens[i].bytes, tokens[i].size);
        p += tokens[i].size;
    }
    const size_t size = (size_t)(p - file) - 20U;
    p = add_little(p, 0, size % 2U);
    memset(starts + parts + 1U, 0, (8U - parts) * sizeof *starts);
    memcpy(file, "RIFF", 4);
    add_little(file + 4, (size_t)(p - file) - 8U, 4);
    memcpy(file + 8, "WEBPVP8 ", 8);
    add_little(file + 16, size, 4);
    return (size_t)(p - file);
}

/* No writer makes a stream that begins with 255. Such a file is damaged, unless no row uses that stream. */
static void read_wrong_start(uint8_t *file, size_t size, const uint8_t *right, uint32_t width, uint32_t height) {
    const uint32_t stream = any(3);
    if (stream > 1U && starts[stream] == 0U) {
        return;
    }
    file[starts[stream]] = 255;
    uint8_t *mine = NULL;
    const tabella_status status = tabella_read_new(file, size, NULL, TABELLA_RGBA, &mine, NULL);
    if (stream <= (height + 15U) / 16U) {
        CHECK(status == TABELLA_DAMAGED);
    } else {
        CHECK(status == TABELLA_OK && memcmp(right, mine, (size_t)width * height * 4U) == 0);
    }
    tabella_free(mine);
}

static size_t make_file(uint8_t *file, uint32_t width, uint32_t height) {
    const uint32_t across = (width + 15U) / 16U;
    const uint32_t down = (height + 15U) / 16U;
    choices c = {.is_fine = one_in(3), .busy = one_in(2) ? 3U : 40U};
    c.most = c.is_fine ? 300U : 24U;
    uint8_t *memory = malloc((size_t)9U * ROOM);
    uint8_t *modes_above = calloc(across, 4);
    near *above = calloc(across, sizeof *above);
    CHECK(memory != NULL && modes_above != NULL && above != NULL);
    bools modes = open_bools(memory);
    bools tokens[8];
    put_head(&modes, &c);
    for (uint32_t i = 0; i < 8U; ++i) {
        tokens[i] = open_bools(memory + (size_t)(i + 1U) * ROOM);
    }
    for (uint32_t y = 0; y < down; ++y) {
        uint8_t modes_left[4] = {0};
        near left = {0};
        for (uint32_t x = 0; x < across; ++x) {
            bool has_means;
            if (put_modes(&modes, &c, modes_above + (size_t)x * 4U, modes_left, &has_means)) {
                above[x] = (near){.means = has_means ? 0U : above[x].means};
                left = (near){.means = has_means ? 0U : left.means};
            } else {
                put_coefficients(&tokens[y % c.parts], &c, has_means, &above[x], &left);
            }
        }
    }
    (void)close_bools(&modes);
    for (uint32_t i = 0; i < c.parts; ++i) {
        (void)close_bools(&tokens[i]);
    }
    const size_t size = join(file, width, height, &modes, tokens, c.parts);
    free(memory);
    free(modes_above);
    free(above);
    return size;
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 500;
    uint8_t *file = malloc(ROOM);
    CHECK(file != NULL);
    uint32_t wrong = 0;
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 3U;
        const uint32_t width = 1U + any(one_in(4) ? 200 : 50);
        const uint32_t height = 1U + any(one_in(4) ? 200 : 50);
        const size_t size = make_file(file, width, height);
        int w = 0;
        int h = 0;
        uint8_t *theirs = WebPDecodeRGBA(file, size, &w, &h);
        uint8_t *mine = NULL;
        const tabella_options options = {.threads = 1U + n % 5U};
        CHECK(theirs != NULL && (uint32_t)w == width && (uint32_t)h == height);
        CHECK(tabella_read_new(file, size, &options, TABELLA_RGBA, &mine, NULL) == TABELLA_OK);
        if (memcmp(theirs, mine, (size_t)width * height * 4U) != 0) {
            printf("stream %u, %u by %u: not what libwebp reads\n", n, width, height);
            wrong += 1U;
        }
        tabella_free(mine);
        if (argc > 3) {
            char path[4096];
            CHECK(snprintf(path, sizeof path, "%s/%u.webp", argv[3], n) < (int)sizeof path);
            FILE *f = fopen(path, "wb");
            CHECK(f != NULL && fwrite(file, 1, size, f) == size && fclose(f) == 0);
        }
        read_wrong_start(file, size, theirs, width, height);
        WebPFree(theirs);
    }
    free(file);
    CHECK(wrong == 0U);
    printf("%u lossy streams from %u: read like libwebp does\n", count, first);
    return 0;
}
