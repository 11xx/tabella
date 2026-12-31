/* lossy first count: lets libwebp write random pictures as lossy files with settings of all kinds, and compares what it
 * reads with what this library reads, in all layouts and with several threads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include "check.h"
#include "tabella.h"

static uint64_t state;

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

/* Slopes, waves, noise and flat areas side by side, so that all ways to guess blocks are of use somewhere. */
static void draw(uint8_t *p, uint32_t w, uint32_t h) {
    const uint32_t cell = 5U + any(60);
    const uint32_t first = any(1000);
    const uint32_t opaque = any(3);
    for (uint32_t i = 0; i < w * h; ++i, p += 4) {
        const uint32_t x = i % w;
        const uint32_t y = i / w;
        const uint32_t mix = ((x / cell + first) * 2654435761U) ^ ((y / cell) * 2246822519U);
        const uint32_t noise = (mix >> 4U & 3U) == 0U ? any(1U + (mix >> 9U & 127U)) : 0U;
        const uint32_t run = (mix >> 6U & 1U) != 0U ? x + y : x * 2U - y;
        const uint32_t wave = (run * (1U + (mix >> 16U & 7U)) & 255U) ^ ((mix >> 20U & 1U) != 0U ? 255U : 0U);
        const uint32_t base = (mix >> 7U & 3U) == 0U ? mix >> 24U : wave;
        p[0] = (uint8_t)((base + noise) & 255U);
        p[1] = (uint8_t)((base * (mix >> 12U & 3U) + noise) & 255U);
        p[2] = (uint8_t)((mix >> 14U) + base / 2U);
        p[3] = (opaque == 0U) ? 255U : (opaque == 1U) ? (uint8_t)((mix >> 5U & 1U) * 255U) : (uint8_t)(base + noise);
    }
}

static void choose(WebPConfig *c) {
    CHECK(WebPConfigInit(c));
    c->quality = (float)any(101);
    c->method = (int)(any(3) == 0U ? any(7) : any(4));
    c->segments = 1 + (int)any(4);
    c->sns_strength = (int)any(101);
    c->filter_strength = any(4) == 0U ? 0 : (int)any(101);
    c->filter_sharpness = (int)any(8);
    c->filter_type = (int)any(2);
    c->autofilter = any(4) == 0U;
    c->partitions = (int)any(4);
    c->preprocessing = (int)any(3);
    c->use_sharp_yuv = any(6) == 0U;
    c->alpha_compression = any(4) != 0U;
    c->alpha_filtering = (int)any(3);
    c->alpha_quality = any(2) != 0U ? 100 : (int)any(100);
    c->exact = any(2) != 0U;
    CHECK(WebPValidateConfig(c));
}

static uint8_t *write_lossy(const uint8_t *p, uint32_t w, uint32_t h, size_t *size) {
    WebPConfig config;
    WebPPicture picture;
    WebPMemoryWriter to;
    choose(&config);
    CHECK(WebPPictureInit(&picture));
    picture.use_argb = config.use_sharp_yuv;
    picture.width = (int)w;
    picture.height = (int)h;
    WebPMemoryWriterInit(&to);
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &to;
    CHECK(WebPPictureImportRGBA(&picture, p, (int)(w * 4U)) && WebPEncode(&config, &picture));
    WebPPictureFree(&picture);
    *size = to.size;
    return to.mem;
}

static void compare(const uint8_t *file, size_t size, const uint8_t *theirs, uint32_t w, uint32_t h,
                    tabella_layout layout, uint32_t threads) {
    const uint32_t bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    const bool is_blue_first = layout >= TABELLA_BGRA;
    const bool has_alpha = layout == TABELLA_RGBA || layout == TABELLA_BGRA;
    const size_t stride = (size_t)w * bytes + (any(2) != 0U ? 0U : any(9));
    uint8_t *mine = malloc(stride * (h - 1U) + (size_t)w * bytes); /* nothing behind the last pixel */
    CHECK(mine != NULL);
    const tabella_options options = {.threads = threads};
    CHECK(tabella_read(file, size, &options, layout, mine, stride) == TABELLA_OK);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t *a = theirs + ((size_t)y * w + x) * 4U;
            const uint8_t *b = mine + y * stride + (size_t)x * bytes;
            CHECK(a[0] == b[is_blue_first ? 2 : 0] && a[1] == b[1] && a[2] == b[is_blue_first ? 0 : 2]);
            CHECK(bytes == 3U || b[3] == (has_alpha ? a[3] : 255U));
        }
    }
    free(mine);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 500;
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 7U;
        const uint32_t most = any(50) == 0U ? 1500 : any(6) == 0U ? 400 : 80;
        const uint32_t w = (n < 1600U) ? n % 40U + 1U : 1U + any(most); /* the first ones have all small sizes */
        const uint32_t h = (n < 1600U) ? n / 40U + 1U : 1U + any(most);
        uint8_t *p = malloc((size_t)w * h * 4U);
        CHECK(p != NULL);
        draw(p, w, h);
        size_t size = 0;
        uint8_t *file = write_lossy(p, w, h, &size);
        tabella_info info;
        CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
        CHECK(info.is_lossy && info.can_read && info.width == w && info.height == h);
        int their_w = 0;
        int their_h = 0;
        uint8_t *theirs = WebPDecodeRGBA(file, size, &their_w, &their_h);
        CHECK(theirs != NULL && (uint32_t)their_w == w && (uint32_t)their_h == h);
        compare(file, size, theirs, w, h, (tabella_layout)any(6), 1);
        compare(file, size, theirs, w, h, (tabella_layout)any(6), 2U + any(7));
        WebPFree(theirs);
        WebPFree(file);
        free(p);
    }
    printf("%u lossy pictures from %u: read like libwebp does\n", count, first);
    return 0;
}
