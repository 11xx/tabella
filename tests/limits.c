/* limits: reads large pictures and files that list many codes in little memory, and pictures whose alpha gets lost. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include "check.h"
#include "groups.h"
#include "pool.h"
#include "tabella.h"

enum {
    WIDTH = 2048,
    HEIGHT = 1700, /* more than three times the farthest copy */
    FAR = 511, /* rows between what repeats, which is as far as a copy may look back, but for a row */
    LITTLE = 11 << 20, /* bytes that have to be enough beside file and pixels */
};

static uint32_t noise(uint32_t i) {
    i = (i ^ i >> 15U) * 2654435761U;
    return i ^ i >> 13U;
}

static void compare(const uint8_t *file, size_t size, const uint8_t *p, uint32_t w, uint32_t h, size_t memory) {
    static const tabella_layout layouts[] = {TABELLA_RGB, TABELLA_RGBA, TABELLA_BGR};
    for (int l = 0; l < 3; ++l) {
        const tabella_options options = {.threads = 1U + (uint32_t)l % 2U, .memory = memory};
        uint8_t *back = NULL;
        CHECK(tabella_read_new(file, size, &options, layouts[l], &back, NULL) == TABELLA_OK);
        const uint32_t bytes = layouts[l] == TABELLA_RGBA ? 4U : 3U;
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            const uint8_t *a = p + i * 4U;
            const uint8_t *b = back + i * bytes;
            const int is_blue_first = layouts[l] == TABELLA_BGR;
            CHECK(a[0] == b[is_blue_first ? 2 : 0] && a[1] == b[1] && a[2] == b[is_blue_first ? 0 : 2]);
            CHECK(bytes == 3U || a[3] == b[3]);
        }
        tabella_free(back);
    }
}

static void write_and_compare(const uint8_t *p, uint32_t w, uint32_t h, int level, size_t memory) {
    WebPConfig config;
    WebPPicture picture;
    WebPMemoryWriter to;
    CHECK(WebPConfigInit(&config) && WebPConfigLosslessPreset(&config, level) && WebPPictureInit(&picture));
    config.exact = 1;
    picture.use_argb = 1;
    picture.width = (int)w;
    picture.height = (int)h;
    WebPMemoryWriterInit(&to);
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &to;
    CHECK(WebPPictureImportRGBA(&picture, p, (int)(w * 4U)) && WebPEncode(&config, &picture));
    compare(to.mem, to.size, p, w, h, memory);
    WebPPictureFree(&picture);
    WebPMemoryWriterClear(&to);

    const tabella_picture own = {
        .pixels = p, .stride = (size_t)w * 4U, .width = w, .height = h, .layout = TABELLA_RGBA};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_write(&own, NULL, &file, &size) == TABELLA_OK);
    compare(file, size, p, w, h, memory);
    tabella_free(file);
}

typedef struct bits {
    uint8_t bytes[8192];
    uint32_t count;
} bits;

static void put(bits *b, uint32_t value, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i, ++b->count) {
        b->bytes[b->count / 8U] |= (uint8_t)((value >> i & 1U) << (b->count % 8U));
    }
}

static void begin_file(bits *b, uint32_t width, uint32_t height) {
    memcpy(b->bytes, "RIFF\0\0\0\0WEBPVP8L", 16);
    b->count = 20U * 8U;
    put(b, 0x2F, 8);
    put(b, (width - 1U) | (height - 1U) << 14U, 32);
}

static uint32_t end_file(bits *b) {
    const uint32_t size = (b->count + 15U) / 16U * 2U;
    b->bytes[4] = (uint8_t)(size - 8U);
    b->bytes[5] = (uint8_t)((size - 8U) >> 8U);
    b->bytes[16] = (uint8_t)(size - 20U);
    b->bytes[17] = (uint8_t)((size - 20U) >> 8U);
    return size;
}

/* Five codes with one symbol each, so that a pixel takes no bits. */
static void put_group(bits *b, uint32_t red, uint32_t green, uint32_t blue, uint32_t alpha) {
    const uint32_t symbols[] = {green, red, blue, alpha};
    for (int i = 0; i < 4; ++i) {
        put(b, 5U | symbols[i] << 3U, 11);
    }
    put(b, 1, 4);
}

/* A picture whose only tile uses the last of many groups: the others are not worth any memory. */
static void read_many_groups(void) {
    enum {
        GROUPS = 1000,
        SIDE = 13,
    };
    static bits b;
    begin_file(&b, SIDE, SIDE);
    put(&b, 0, 2); /* nothing was changed, and there is no cache */
    put(&b, 1U | 2U << 1U, 4); /* tiles of 16 pixels, whose groups follow */
    put(&b, 0, 1);
    put_group(&b, (GROUPS - 1U) >> 8U, (GROUPS - 1U) & 255U, 0, 0);
    for (uint32_t g = 0; g < GROUPS; ++g) {
        put_group(&b, g & 255U, 17, 34, 255);
    }
    const uint32_t size = end_file(&b);
    const tabella_options options = {.memory = 1 << 16};
    uint8_t *back = NULL;
    CHECK(tabella_read_new(b.bytes, size, &options, TABELLA_RGB, &back, NULL) == TABELLA_OK);
    for (int i = 0; i < SIDE * SIDE; ++i) {
        CHECK(back[i * 3] == ((GROUPS - 1U) & 255U) && back[i * 3 + 1] == 17 && back[i * 3 + 2] == 34);
    }
    tabella_free(back);
}

/* A picture of one colour, in rows with a byte between them, which must not ask for memory that it can do without. */
static void read_with_gaps(uint32_t width, uint32_t height, size_t memory) {
    static const uint8_t pixel[4] = {10, 20, 30, 40};
    static bits b;
    memset(&b, 0, sizeof b);
    begin_file(&b, width, height);
    put(&b, 0, 3); /* nothing was changed, and there is neither a cache nor a group for each tile */
    put_group(&b, pixel[0], pixel[1], pixel[2], pixel[3]);
    const uint32_t size = end_file(&b);
    const size_t stride = (size_t)width * 4U + 1U;
    const size_t all = stride * height - 1U;
    uint8_t *back = malloc(all);
    CHECK(back != NULL);
    memset(back, 99, all);
    const tabella_options options = {.threads = 1, .memory = memory};
    CHECK(tabella_read(b.bytes, size, &options, TABELLA_RGBA, back, stride) == TABELLA_OK);
    for (size_t i = 0; i < all; ++i) {
        const size_t x = i % stride;
        CHECK(back[i] == ((x == stride - 1U) ? 99 : pixel[x % 4U]));
    }
    free(back);
}

/* A file that says it is large and ends with its first pixel. Its end has to be noticed before all pixels are read. */
static void read_early_end(void) {
    static bits b;
    memset(&b, 0, sizeof b);
    begin_file(&b, 8192, 8192);
    put(&b, 0, 3); /* nothing was changed, and there is neither a cache nor a group for each tile */
    put(&b, 7U | 1U << 3U | 2U << 11U, 19); /* green is 1 or 2 */
    for (int i = 0; i < 4; ++i) {
        put(&b, 5U | 7U << 3U, 11);
    }
    const uint32_t size = end_file(&b);
    uint8_t *back = NULL;
    const clock_t start = clock();
    CHECK(tabella_read_new(b.bytes, size, NULL, TABELLA_RGB, &back, NULL) == TABELLA_DAMAGED);
    CHECK(clock() - start < CLOCKS_PER_SEC / 4);
}

/* A code for green in which 0, 1, two short copies and the four places of a small cache take three bits each. */
static void put_greens(bits *b) {
    enum {
        ZERO = 1, /* the bits for a symbol that is not used, for one of three bits, and for a run without any */
        THREE = 3,
        RUN = 0,
    };
    put(b, 2U << 1U, 5); /* a full code, whose lengths are given for 17, 18, 0, 1, 2 and 3 */
    put(b, 1U << 3U | 2U << 6U | 2U << 15U, 18);
    put(b, 0, 1);
    put(b, THREE | THREE << 2U, 4);
    put(b, RUN | (138U - 11U) << 1U, 8);
    put(b, RUN | (116U - 11U) << 1U, 8);
    put(b, THREE | THREE << 2U, 4);
    put(b, RUN | (21U - 11U) << 1U, 8);
    put(b, ZERO, 2);
    put(b, 255, 8);
}

/*
 * A place of the cache that nothing was put into holds black without alpha, and reading it puts that black into the
 * cache as well. Encoders make no such files, so these are made by hand, and libwebp says what is in them.
 */
static void read_empty_places(uint32_t seed) {
    enum {
        SIDE = 40,
        LEFT = 1, /* the symbol for the distance to the pixel before */
    };
    static bits b;
    memset(&b, 0, sizeof b);
    begin_file(&b, SIDE, SIDE);
    put(&b, 0, 1);
    put(&b, 1U | 2U << 1U, 5); /* a cache of four places */
    put(&b, 0, 1);
    put_greens(&b);
    put(&b, 7U | 0U << 3U | 9U << 11U, 19); /* red is 0 or 9, blue 0 or 200, and alpha always 255 */
    put(&b, 7U | 0U << 3U | 200U << 11U, 19);
    put(&b, 5U | 255U << 3U, 11);
    put(&b, 5U | LEFT << 3U, 11);
    for (uint32_t i = 0; i < SIDE * SIDE;) {
        const uint32_t n = noise(seed + i);
        const uint32_t kind = (i == 0U || i + 2U > SIDE * SIDE) ? n % 2U : n % 8U;
        put(&b, kind >> 2U | (kind & 2U) | (kind & 1U) << 2U, 3); /* codes begin with their highest bit */
        if (kind < 2U) {
            put(&b, n >> 8U, 2);
        }
        i += (kind == 3U) ? 2U : 1U;
    }
    const uint32_t size = end_file(&b);
    int width = 0;
    int height = 0;
    uint8_t *right = WebPDecodeRGBA(b.bytes, size, &width, &height);
    CHECK(right != NULL && width == SIDE && height == SIDE);
    compare(b.bytes, size, right, SIDE, SIDE, 0);
    WebPFree(right);
}

/*
 * A group that no tile needs must not stay, however much the others hold: a file with its codes at the end cannot be
 * read. Here the others are those of 64 and more million pixels of noise, whose costs are far too large for a float to
 * show what the codes of an empty group take.
 */
static void drop_empty_groups(void) {
    enum { GROUPS = 5 };
    tab_pool *pool = tab_pool_open(1);
    tab_counts *c = calloc(GROUPS, sizeof *c);
    CHECK(pool != NULL && c != NULL);
    for (uint32_t full = 1; full < 1U << GROUPS; ++full) { /* a bit for each group that has tokens */
        memset(c, 0, GROUPS * sizeof *c);
        uint64_t before = 0;
        for (uint32_t g = 0; g < GROUPS; ++g) {
            for (uint32_t s = 0; s < 256U && (full >> g & 1U) != 0U; ++s) {
                const uint32_t often = 1U << 18U;
                c[g].green[s] = c[g].red[s] = c[g].blue[s] = c[g].alpha[s] = often + noise(g * 256U + s) % 1000U;
                before += c[g].green[s];
            }
        }
        uint8_t renamed[TAB_MOST_GROUPS];
        const uint32_t left = tab_groups_join(pool, c, GROUPS, TAB_FIRST_CACHED, renamed);
        CHECK(left >= 1U && left <= GROUPS);
        uint64_t after = 0;
        for (uint32_t g = 0; g < left; ++g) {
            uint64_t tokens = 0;
            for (uint32_t s = 0; s < 256U; ++s) {
                tokens += c[g].green[s];
            }
            CHECK(tokens != 0U);
            after += tokens;
        }
        CHECK(after == before);
        for (uint32_t g = 0; g < GROUPS; ++g) {
            CHECK(renamed[g] < left);
        }
    }
    free(c);
    tab_pool_close(pool);
}

int main(void) {
    drop_empty_groups();
    read_many_groups();
    read_early_end();
    read_with_gaps(2048, 2048, 10 << 20); /* less than all pixels, which are 16 MiB */
    read_with_gaps(16384, 1, 50000);
    uint8_t *p = malloc((size_t)WIDTH * HEIGHT * 4U);
    CHECK(p != NULL);
    for (uint32_t i = 0; i < WIDTH * HEIGHT; ++i) { /* slopes on the left, and on the right noise that comes again */
        const uint32_t x = i % WIDTH;
        const uint32_t y = i / WIDTH;
        const uint32_t n = noise(y % FAR * WIDTH + x);
        const int is_slope = x < WIDTH / 2;
        p[i * 4U] = (uint8_t)(is_slope ? x / 8U + y / 4U + n % 2U : n);
        p[i * 4U + 1U] = (uint8_t)(is_slope ? x / 4U + y / 8U : n >> 8U);
        p[i * 4U + 2U] = (uint8_t)(is_slope ? y / 2U : n >> 16U);
        p[i * 4U + 3U] = 255;
    }
    write_and_compare(p, WIDTH, HEIGHT, 1, LITTLE);

    for (uint32_t first = 0; first < 4000U; first += 1300U) { /* few colours, and alpha from some pixel on */
        for (uint32_t i = 0; i < 90U * 60U; ++i) {
            const uint32_t n = noise(i / 3U) % 600U;
            p[i * 4U] = (uint8_t)n;
            p[i * 4U + 1U] = (uint8_t)(n / 2U);
            p[i * 4U + 2U] = (uint8_t)(n * 7U);
            p[i * 4U + 3U] = (uint8_t)(i < first ? 255U : 255U - n % 3U * 60U);
        }
        write_and_compare(p, 90, 60, 6, 0);
        write_and_compare(p, 90, 60, 1, 0);
    }
    for (uint32_t seed = 0; seed < 100U; ++seed) {
        read_empty_places(seed * 5000U);
    }
    free(p);
    printf("large pictures, many groups and lost alpha: all as they should be\n");
    return 0;
}
