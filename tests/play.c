/* play first count: lets libwebp join random frames to animations, and plays them as its own decoder does. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>

#include "check.h"
#include "tabella.h"

enum {
    SIDE = 50,
    MOST_FRAMES = 9,
};

static uint64_t state;
static uint64_t sum = UINT64_C(0xCBF29CE484222325); /* of all that is shown */

/* Where the highest byte comes first, libwebp shifts by a wrong number when it lays such pixels over others. */
static bool has_translucent;

static bool is_judge(void) {
    return *(const uint8_t *)&(const uint16_t){1} == 1U || !has_translucent;
}

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

/* Pixels of which many are transparent, with colours all the same, or partly so. */
static void draw(uint8_t *p, uint32_t pixels) {
    const uint32_t kind = any(3);
    const uint32_t run = 1U + any(9);
    has_translucent = has_translucent || kind == 2U;
    for (uint32_t i = 0; i < pixels; ++i) {
        const uint32_t what = (i / run) * 2654435761U >> 30U;
        const uint8_t alpha = (kind == 0U) ? 255 : (kind == 1U) ? (what > 1U ? 255 : 0) : (uint8_t)any(256);
        const uint8_t made[4] = {(uint8_t)any(256), (uint8_t)(any(3) * 90U), (uint8_t)i, alpha};
        memcpy(p + (size_t)i * 4U, made, 4);
    }
}

static WebPData make_lossy_frame(const uint8_t *pixels, uint32_t width, uint32_t height) {
    WebPConfig config;
    WebPPicture picture;
    WebPMemoryWriter to;
    CHECK(WebPConfigInit(&config) && WebPPictureInit(&picture));
    config.quality = (float)any(101);
    config.method = (int)any(3);
    config.alpha_quality = (int)any(2) * 100;
    config.alpha_compression = (int)any(2);
    config.exact = 1;
    picture.width = (int)width;
    picture.height = (int)height;
    WebPMemoryWriterInit(&to);
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &to;
    CHECK(WebPPictureImportRGBA(&picture, pixels, (int)(width * 4U)) && WebPEncode(&config, &picture));
    WebPPictureFree(&picture);
    return (WebPData){.bytes = to.mem, .size = to.size};
}

static WebPData make_frame(uint32_t width, uint32_t height) {
    static uint8_t pixels[SIDE * SIDE * 4];
    draw(pixels, width * height);
    if (any(3) == 0U) {
        return make_lossy_frame(pixels, width, height);
    }
    const tabella_picture picture = {
        .pixels = pixels, .stride = (size_t)width * 4U, .width = width, .height = height, .layout = TABELLA_RGBA};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
    if (any(9) == 0U) {
        file[24] ^= 0x10U; /* the header says the opposite about alpha */
    }
    return (WebPData){.bytes = file, .size = size};
}

static WebPData make_animation(uint32_t width, uint32_t height) {
    WebPMux *mux = WebPMuxNew();
    CHECK(mux != NULL && WebPMuxSetCanvasSize(mux, (int)width, (int)height) == WEBP_MUX_OK);
    for (uint32_t n = 1U + any(MOST_FRAMES); n > 0U; --n) {
        const bool is_all = any(3) == 0U;
        const uint32_t left = is_all ? 0U : any(width) & ~1U;
        const uint32_t top = is_all ? 0U : any(height) & ~1U;
        /* One after the other, as compilers differ in which argument they take first. */
        const uint32_t frame_width = is_all ? width : 1U + any(width - left);
        const uint32_t frame_height = is_all ? height : 1U + any(height - top);
        WebPMuxFrameInfo f = {
            .bitstream = make_frame(frame_width, frame_height),
            .x_offset = (int)left,
            .y_offset = (int)top,
            .duration = (int)any(any(2) == 0U ? 100 : 1U << 24U),
            .id = WEBP_CHUNK_ANMF,
            .dispose_method = any(2) == 0U ? WEBP_MUX_DISPOSE_NONE : WEBP_MUX_DISPOSE_BACKGROUND,
            .blend_method = any(3) == 0U ? WEBP_MUX_NO_BLEND : WEBP_MUX_BLEND,
        };
        CHECK(WebPMuxPushFrame(mux, &f, 1) == WEBP_MUX_OK);
        tabella_free((void *)(uintptr_t)f.bitstream.bytes);
    }
    const WebPMuxAnimParams params = {.bgcolor = 0x11223344U, .loop_count = (int)any(5)};
    CHECK(WebPMuxSetAnimationParams(mux, &params) == WEBP_MUX_OK);
    WebPData file;
    CHECK(WebPMuxAssemble(mux, &file) == WEBP_MUX_OK);
    WebPMuxDelete(mux);
    return file;
}

static void add_to_sum(const uint8_t *pixels, size_t stride, size_t row, uint32_t height) {
    for (uint32_t y = 0; y < height; ++y) {
        for (size_t i = 0; i < row; ++i) {
            sum = (sum ^ pixels[y * stride + i]) * UINT64_C(0x100000001B3);
        }
    }
}

/* Whether pixels in some layout are those of libwebp. */
static bool is_same(const uint8_t *mine, size_t stride, const uint8_t *theirs, tabella_layout layout, uint32_t width,
                    uint32_t height) {
    const uint32_t bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    const bool is_blue_first = layout >= TABELLA_BGRA;
    const bool has_alpha = layout == TABELLA_RGBA || layout == TABELLA_BGRA;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *a = theirs + ((size_t)y * width + x) * 4U;
            const uint8_t *b = mine + y * stride + (size_t)x * bytes;
            if (a[0] != b[is_blue_first ? 2 : 0] || a[1] != b[1] || a[2] != b[is_blue_first ? 0 : 2] ||
                (bytes == 4U && b[3] != (has_alpha ? a[3] : 255))) {
                return false;
            }
        }
    }
    return true;
}

static uint32_t compare(WebPData file, uint32_t width, uint32_t height) {
    WebPAnimDecoderOptions options;
    CHECK(WebPAnimDecoderOptionsInit(&options));
    options.color_mode = MODE_RGBA;
    WebPAnimDecoder *d = WebPAnimDecoderNew(&file, &options);
    WebPAnimInfo theirs;
    CHECK(d != NULL && WebPAnimDecoderGetInfo(d, &theirs));
    tabella_info info;
    CHECK(tabella_read_info(file.bytes, file.size, &info) == TABELLA_OK && info.can_read);
    CHECK(info.is_animation || info.frames == 1U); /* libwebp makes a still picture of some */
    CHECK(info.width == width && info.height == height && info.frames == theirs.frame_count);
    CHECK(!info.is_animation || info.loops == theirs.loop_count);
    CHECK(!info.is_animation || (info.background[0] == 0x22 && info.background[1] == 0x33));
    CHECK(!info.is_animation || (info.background[2] == 0x44 && info.background[3] == 0x11));

    const tabella_layout layout = (tabella_layout)any(6);
    const size_t row = (size_t)width * ((layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U);
    const size_t stride = row + any(5);
    uint8_t *mine = malloc(stride * height);
    uint8_t *still = malloc(stride * height);
    CHECK(mine != NULL && still != NULL);
    CHECK(tabella_read(file.bytes, file.size, NULL, layout, still, stride) == TABELLA_OK);
    tabella_player *player = NULL;
    CHECK(tabella_player_open(file.bytes, file.size, NULL, layout, &player) == TABELLA_OK);
    tabella_shown shown;
    uint32_t frames = 0;
    for (; tabella_player_next(player, mine, stride, &shown) == TABELLA_OK && !shown.is_end; ++frames) {
        uint8_t *canvas = NULL;
        int end = 0;
        CHECK(WebPAnimDecoderGetNext(d, &canvas, &end));
        CHECK((uint32_t)end == (uint32_t)(shown.start + shown.milliseconds));
        add_to_sum(mine, stride, row, height);
        CHECK(!is_judge() || is_same(mine, stride, canvas, layout, width, height));
        CHECK(frames != 0U || !is_judge() || is_same(still, stride, canvas, layout, width, height));
    }
    CHECK(shown.is_end && frames == info.frames && !WebPAnimDecoderHasMoreFrames(d));
    tabella_player_close(player);
    WebPAnimDecoderDelete(d);
    free(mine);
    free(still);
    return frames;
}

/* All frames of a file that ends early can be played before the player says so. */
static void play_cut(WebPData file, size_t size) {
    uint8_t *exact = malloc(size + 1U);
    CHECK(exact != NULL);
    memcpy(exact + 1, file.bytes, size);
    static uint8_t pixels[SIDE * SIDE * 4];
    tabella_info info;
    tabella_player *player = NULL;
    if (tabella_read_info(exact + 1, size, &info) == TABELLA_OK) {
        CHECK(tabella_player_open(exact + 1, size, NULL, TABELLA_RGBA, &player) == TABELLA_OK);
        tabella_shown shown = {0};
        uint32_t frames = 0;
        tabella_status status;
        do {
            status = tabella_player_next(player, pixels, (size_t)info.width * 4U, &shown);
            frames += (status == TABELLA_OK) ? 1U : 0U;
        } while (status == TABELLA_OK && !shown.is_end);
        CHECK(status == TABELLA_OK ||
              (status == TABELLA_CUT_OFF && frames <= info.frames && frames + 1U >= info.frames));
        CHECK(status == tabella_player_next(player, pixels, (size_t)info.width * 4U, &shown));
    }
    tabella_player_close(player);
    free(exact);
}

/* Two frames of one pixel, the second laid over the first, and what is shown then. */
typedef struct pair {
    uint8_t under[4], over[4], shown[4];
    bool is_denied; /* the header of the second one says that it has no alpha */
} pair;

static WebPData join_pair(const pair *p) {
    WebPMux *mux = WebPMuxNew();
    CHECK(mux != NULL);
    for (uint32_t i = 0; i < 2U; ++i) {
        const tabella_picture picture = {
            .pixels = (i == 0U) ? p->under : p->over, .stride = 4, .width = 1, .height = 1, .layout = TABELLA_RGBA};
        uint8_t *file = NULL;
        size_t size = 0;
        CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
        if (i == 1U && p->is_denied) {
            file[24] &= 0xEFU;
        }
        const WebPMuxFrameInfo f = {
            .bitstream = {.bytes = file, .size = size},
            .duration = 10,
            .id = WEBP_CHUNK_ANMF,
            .blend_method = (i == 0U) ? WEBP_MUX_NO_BLEND : WEBP_MUX_BLEND,
        };
        CHECK(WebPMuxPushFrame(mux, &f, 1) == WEBP_MUX_OK);
        tabella_free(file);
    }
    const WebPMuxAnimParams params = {.loop_count = 1};
    CHECK(WebPMuxSetAnimationParams(mux, &params) == WEBP_MUX_OK);
    WebPData file;
    CHECK(WebPMuxAssemble(mux, &file) == WEBP_MUX_OK);
    WebPMuxDelete(mux);
    return file;
}

/*
 * What the header promises where RFC 9649 says something else or leaves the rounding open. libwebp is asked as well, so
 * that a later version which shows something else does not go unnoticed.
 */
static void show_pairs(void) {
    static const pair pairs[] = {
        {{255, 0, 0, 255}, {0, 0, 255, 0}, {255, 0, 0, 255}, false},
        {{255, 0, 0, 255}, {0, 0, 255, 0}, {0, 0, 255, 0}, true}, /* takes the place of what was there */
        {{19, 20, 21, 0}, {0, 0, 255, 0}, {19, 20, 21, 0}, false}, /* clear over clear changes nothing */
        {{250, 250, 250, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, false}, /* parts of less than 1 are dropped */
        {{255, 255, 255, 255}, {255, 255, 255, 128}, {254, 254, 254, 255}, false},
    };
    for (uint32_t i = 0; i < sizeof pairs / sizeof *pairs; ++i) {
        WebPData file = join_pair(&pairs[i]);
        uint8_t mine[4];
        tabella_shown shown;
        tabella_player *player = NULL;
        CHECK(tabella_player_open(file.bytes, file.size, NULL, TABELLA_RGBA, &player) == TABELLA_OK);
        CHECK(tabella_player_next(player, mine, 4, &shown) == TABELLA_OK && memcmp(mine, pairs[i].under, 4) == 0);
        CHECK(tabella_player_next(player, mine, 4, &shown) == TABELLA_OK && !shown.is_end);
        CHECK(memcmp(mine, pairs[i].shown, 4) == 0);
        tabella_player_close(player);
        has_translucent = pairs[i].over[3] % 255U != 0U;
        WebPAnimDecoderOptions options;
        CHECK(WebPAnimDecoderOptionsInit(&options));
        options.color_mode = MODE_RGBA;
        WebPAnimDecoder *d = WebPAnimDecoderNew(&file, &options);
        uint8_t *theirs = NULL;
        int end = 0;
        CHECK(d != NULL && WebPAnimDecoderGetNext(d, &theirs, &end) && WebPAnimDecoderGetNext(d, &theirs, &end));
        CHECK(!is_judge() || memcmp(theirs, pairs[i].shown, 4) == 0);
        WebPAnimDecoderDelete(d);
        WebPDataClear(&file);
    }
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 1000;
    uint32_t frames = 0;
    show_pairs();
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 3U;
        const uint32_t width = 1U + any(SIDE);
        const uint32_t height = 1U + any(SIDE);
        has_translucent = false;
        WebPData file = make_animation(width, height);
        frames += compare(file, width, height);
        play_cut(file, any((uint32_t)file.size));
        WebPDataClear(&file);
    }
    printf("%u animations from %u with %u frames: played as libwebp does, sum %016" PRIx64 "\n", count, first, frames,
           sum);
    return 0;
}
