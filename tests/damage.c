/* damage first count: breaks files of two writers in many ways and reads them, with exact memory behind the file and the
 * pixels, so that the sanitizers see any step outside. Whole files behind a limit of memory are read too. */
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

static void draw(uint8_t *p, uint32_t w, uint32_t h) {
    const uint32_t kind = any(5);
    const uint32_t colours = 1U + any(any(2) != 0U ? 20 : 300);
    for (uint32_t i = 0; i < w * h; ++i) {
        const uint32_t x = i % w;
        const uint32_t y = i / w;
        uint32_t v = any(colours) * 2654435761U;
        if (kind == 0U) {
            v = (x / 5U + y / 7U * 3U) % colours * 2654435761U;
        } else if (kind == 1U) {
            v = (x * 3U + any(4)) << 16U | (y * 2U + any(3)) << 8U | (x + y);
        } else if (kind == 2U && any(12) != 0U) {
            v = 0x203040U;
        } else if (kind == 3U && y > 9U) {
            memcpy(p + (size_t)i * 4U, p + (size_t)(i - 9U * w) * 4U, 4);
            continue;
        }
        const uint8_t made[4] = {(uint8_t)(v >> 16U), (uint8_t)(v >> 8U), (uint8_t)v,
                                 any(9) != 0U ? 255 : (uint8_t)(v >> 24U)};
        memcpy(p + (size_t)i * 4U, made, 4);
    }
}

/* Plays as many frames as there are, into exactly as much memory as they need. */
static void play_once(const uint8_t *file, size_t size, const tabella_info *info, tabella_layout layout,
                      const tabella_options *options) {
    const size_t stride = (size_t)info->width * ((layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U);
    tabella_player *player = NULL;
    if (tabella_player_open(file, size, options, layout, &player) != TABELLA_OK) {
        return;
    }
    uint8_t *shown = malloc(stride * info->height);
    CHECK(shown != NULL);
    tabella_shown s;
    while (tabella_player_next(player, shown, stride, &s) == TABELLA_OK && !s.is_end) {
    }
    free(shown);
    tabella_player_close(player);
}

static void read_once(const uint8_t *file, size_t size, size_t memory) {
    uint8_t *exact = malloc(size != 0U ? size : 1U);
    CHECK(exact != NULL);
    memcpy(exact, file, size);
    tabella_info info;
    const tabella_status status = tabella_read_info(exact, size, &info);
    if (status == TABELLA_OK && (uint64_t)info.width * info.height < 1U << 22U) {
        const tabella_options options = {.memory = memory, .threads = 1U + any(4)};
        const tabella_layout layout = (tabella_layout)any(6);
        uint8_t *pixels = NULL;
        const tabella_status read = tabella_read_new(exact, size, &options, layout, &pixels, NULL);
        CHECK((read == TABELLA_OK) == (pixels != NULL));
        CHECK(info.can_read || info.is_animation);
        tabella_free(pixels);
        play_once(exact, size, &info, layout, &options);
    }
    free(exact);
}

static void break_file(const uint8_t *file, size_t size) {
    uint8_t *broken = malloc(size + 64U);
    CHECK(broken != NULL);
    for (int round = 0; round < 24; ++round) {
        memcpy(broken, file, size);
        size_t length = size;
        const uint32_t early = any(3) != 0U && size > 80U ? 80U : (uint32_t)size; /* most is decided at the start */
        for (uint32_t n = 1U + any(4); n > 0U; --n) {
            const uint32_t at = any(5) == 0U ? any((uint32_t)size) : 20U + any(early - 20U);
            switch (any(4)) {
            case 0:
                broken[at] ^= (uint8_t)(1U << any(8));
                break;
            case 1:
                broken[at] = (uint8_t)any(256);
                break;
            case 2:
                broken[at] = any(2) != 0U ? 255 : 0;
                break;
            default:
                length = (at < length) ? at : length;
                break;
            }
        }
        read_once(broken, length, any(4) == 0U ? 1000U + any(200000) : 0U);
    }
    free(broken);
}

/* Breaks an animation that turns a picture around. */
static void break_animation(const uint8_t *p, uint32_t w, uint32_t h) {
    const tabella_animation animation = {.width = w, .height = h};
    tabella_animation_writer *writer = NULL;
    CHECK(tabella_animation_writer_open(&animation, NULL, &writer) == TABELLA_OK);
    uint8_t *turned = malloc((size_t)w * h * 4U);
    CHECK(turned != NULL);
    memcpy(turned, p, (size_t)w * h * 4U);
    for (uint32_t n = 1U + any(4); n > 0U; --n) {
        const uint32_t from = any(w * h);
        for (uint32_t i = from; i < w * h && i < from + 9U * w; ++i) {
            memcpy(turned + (size_t)i * 4U, p + (size_t)(w * h - 1U - i) * 4U, 4);
        }
        const tabella_picture picture = {turned, (size_t)w * 4U, w, h, TABELLA_RGBA};
        CHECK(tabella_animation_writer_add(writer, &picture, any(200)) == TABELLA_OK);
    }
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_animation_writer_finish(writer, &file, &size) == TABELLA_OK);
    tabella_animation_writer_close(writer);
    break_file(file, size);
    tabella_free(file);
    free(turned);
}

static void encode(const WebPConfig *config, bool is_lossless, const uint8_t *p, uint32_t w, uint32_t h) {
    WebPPicture picture;
    WebPMemoryWriter to;
    CHECK(WebPValidateConfig(config) && WebPPictureInit(&picture));
    picture.use_argb = is_lossless;
    picture.width = (int)w;
    picture.height = (int)h;
    WebPMemoryWriterInit(&to);
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &to;
    CHECK(WebPPictureImportRGBA(&picture, p, (int)(w * 4U)) && WebPEncode(config, &picture));
    break_file(to.mem, to.size);
    WebPPictureFree(&picture);
    WebPMemoryWriterClear(&to);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 500;
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 99U;
        const uint32_t w = 1U + any(any(3) == 0U ? 400 : 40);
        const uint32_t h = 1U + any(any(3) == 0U ? 200 : 40);
        uint8_t *p = malloc((size_t)w * h * 4U);
        CHECK(p != NULL);
        draw(p, w, h);
        const tabella_picture picture = {
            .pixels = p, .stride = (size_t)w * 4U, .width = w, .height = h, .layout = TABELLA_RGBA};
        uint8_t *file = NULL;
        size_t size = 0;
        CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
        break_file(file, size);
        tabella_free(file);

        WebPConfig config;
        CHECK(WebPConfigInit(&config) && WebPConfigLosslessPreset(&config, (int)any(10)));
        config.exact = 1;
        encode(&config, true, p, w, h);
        CHECK(WebPConfigInit(&config));
        config.quality = (float)any(101);
        config.method = (int)any(3);
        config.partitions = (int)any(4);
        config.filter_type = (int)any(2);
        config.alpha_compression = (int)any(2);
        encode(&config, false, p, w, h);
        break_animation(p, w, h);
        free(p);
    }
    printf("%u pictures from %u broken: nothing went outside\n", count, first);
    return 0;
}
