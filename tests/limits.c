/* limits: reads large pictures and files that list many codes in little memory, and pictures whose alpha gets lost. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/encode.h>

#include "check.h"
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
    memcpy(b.bytes, "RIFF\0\0\0\0WEBPVP8L", 16);
    b.count = 20U * 8U;
    put(&b, 0x2F, 8);
    put(&b, (SIDE - 1U) | (SIDE - 1U) << 14U, 32);
    put(&b, 0, 2); /* nothing was changed, and there is no cache */
    put(&b, 1U | 2U << 1U, 4); /* tiles of 16 pixels, whose groups follow */
    put(&b, 0, 1);
    put_group(&b, (GROUPS - 1U) >> 8U, (GROUPS - 1U) & 255U, 0, 0);
    for (uint32_t g = 0; g < GROUPS; ++g) {
        put_group(&b, g & 255U, 17, 34, 255);
    }
    const uint32_t size = (b.count + 15U) / 16U * 2U;
    b.bytes[4] = (uint8_t)(size - 8U);
    b.bytes[5] = (uint8_t)((size - 8U) >> 8U);
    b.bytes[16] = (uint8_t)(size - 20U);
    b.bytes[17] = (uint8_t)((size - 20U) >> 8U);
    const tabella_options options = {.memory = 1 << 16};
    uint8_t *back = NULL;
    CHECK(tabella_read_new(b.bytes, size, &options, TABELLA_RGB, &back, NULL) == TABELLA_OK);
    for (int i = 0; i < SIDE * SIDE; ++i) {
        CHECK(back[i * 3] == ((GROUPS - 1U) & 255U) && back[i * 3 + 1] == 17 && back[i * 3 + 2] == 34);
    }
    tabella_free(back);
}

/*
 * A cache that nothing was put into holds black without alpha, so files need no code for such an alpha. Here one other
 * colour has the place in the cache that opaque black has, and is lost if one is taken for the other.
 */
static void read_empty_places(uint8_t *p) {
    enum {
        BITS = 10, /* of the cache that both libraries use for such pictures */
        SIDE = 64,
    };
    const uint32_t place = 0xFF000000U * 0x1E35A7BDU >> (32 - BITS);
    uint32_t rival = 0xFF000001U; /* as it is coded: green was taken from red and blue */
    while (rival * 0x1E35A7BDU >> (32 - BITS) != place) {
        rival += 1U;
    }
    for (uint32_t i = 0; i < SIDE * SIDE; ++i) {
        const uint32_t n = noise(i);
        const uint32_t coded = (i == 0U || n % 8U < 3U) ? 0U
                               : (n % 8U < 5U)          ? rival
                                                        : 0xFF000000U | (noise(n >> 8U & 511U) & 0xFFFFFFU);
        const uint32_t green = coded >> 8U & 255U;
        p[i * 4U] = (uint8_t)((coded >> 16U) + green);
        p[i * 4U + 1U] = (uint8_t)green;
        p[i * 4U + 2U] = (uint8_t)(coded + green);
        p[i * 4U + 3U] = (uint8_t)(coded >> 24U);
    }
    for (int level = 0; level < 10; level += 3) {
        write_and_compare(p, SIDE, SIDE, level, 0);
    }
}

int main(void) {
    read_many_groups();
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
    read_empty_places(p);
    free(p);
    printf("large pictures, many groups and lost alpha: all as they should be\n");
    return 0;
}
