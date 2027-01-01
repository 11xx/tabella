/* calls: what the functions answer to arguments that make no sense, and to files that are not whole. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/encode.h>

#include "check.h"
#include "tabella.h"

enum {
    WIDTH = 70,
    HEIGHT = 50,
};

static uint8_t pixels[WIDTH * HEIGHT * 4];

static void write_calls(void) {
    uint8_t *const before = pixels;
    uint8_t *file = before;
    size_t size = 7;
    const tabella_picture good = {
        .pixels = pixels, .stride = (size_t)WIDTH * 4U, .width = WIDTH, .height = HEIGHT, .layout = TABELLA_RGBA};
    tabella_picture p = good;
    p.width = 0;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_BAD_ARGUMENT);
    p = good;
    p.height = 0;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_BAD_ARGUMENT);
    p = good;
    p.stride -= 1U;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_BAD_ARGUMENT);
    p = good;
    p.pixels = NULL;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_BAD_ARGUMENT);
    p = good;
    p.layout = (tabella_layout)99;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_BAD_ARGUMENT);
    p = good;
    p.height = TABELLA_MOST_SIDE_WRITTEN + 1;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_TOO_LARGE);
    const tabella_extras bad = {.exif_size = 3};
    CHECK(tabella_write(&good, &(tabella_options){.extras = &bad}, &file, &size) == TABELLA_BAD_ARGUMENT);
    /* More than a file can hold, which is refused before anybody looks at it. */
    const size_t much = (size_t)UINT32_MAX / 2U + 1U;
    const tabella_extras large = {.icc = pixels, .icc_size = much, .xmp = pixels, .xmp_size = much};
    const tabella_animation animation = {.width = 1, .height = 1};
    tabella_animation_writer *w = NULL;
    CHECK(tabella_write(&good, &(tabella_options){.extras = &large}, &file, &size) == TABELLA_TOO_LARGE);
    CHECK(tabella_animation_writer_open(&animation, &(tabella_options){.extras = &large}, &w) == TABELLA_TOO_LARGE);
    CHECK(w == NULL);
    CHECK(file == before && size == 7U);
}

static void read_calls(void) {
    const tabella_picture picture = {
        .pixels = pixels, .stride = (size_t)WIDTH * 4U, .width = WIDTH, .height = HEIGHT, .layout = TABELLA_RGBA};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
    CHECK(info.width == WIDTH && info.height == HEIGHT && info.can_read && !info.has_profile);
    static uint8_t back[sizeof pixels];
    const size_t stride = (size_t)WIDTH * 4U;
    CHECK(tabella_read(file, size, NULL, TABELLA_RGBA, back, stride - 1U) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_read(file, size, NULL, (tabella_layout)99, back, stride) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_read(file, size, NULL, TABELLA_RGBA, back, stride) == TABELLA_OK);
    CHECK(memcmp(back, pixels, sizeof back) == 0);
    /* A last byte that only makes the size even is not missed. */
    const size_t end = size - (file[16] & 1U);
    for (size_t cut = 0; cut < end; ++cut) {
        CHECK(tabella_read(file, cut, NULL, TABELLA_RGBA, back, stride) == TABELLA_CUT_OFF);
    }
    uint8_t *made = NULL;
    file[0] = 'X';
    CHECK(tabella_read_new(file, size, NULL, TABELLA_RGBA, &made, NULL) == TABELLA_NOT_WEBP && made == NULL);
    tabella_free(file);
    tabella_free(NULL);
}

/* A picture of one pixel whose header is changed to the widest that the format has. Its codes take no bits. */
static void widest_calls(void) {
    tabella_picture picture = {.pixels = pixels, .stride = 4, .width = 1, .height = 1, .layout = TABELLA_RGBA};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
    file[21] = 0xFF;
    file[22] |= 0x3F;
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
    CHECK(info.width == TABELLA_MOST_SIDE_READ && info.height == 1U && info.can_read);
    static uint8_t row[TABELLA_MOST_SIDE_READ * 4];
    CHECK(tabella_read(file, size, NULL, TABELLA_RGBA, row, sizeof row) == TABELLA_OK);
    CHECK(memcmp(row, row + 4, sizeof row - 4U) == 0 && memcmp(row, pixels, 4) == 0);
    tabella_free(file);
    file = NULL;
    picture = (tabella_picture){.pixels = row, .stride = sizeof row, .width = info.width, .height = 1};
    picture.layout = TABELLA_RGBA;
    CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_TOO_LARGE && file == NULL);
    picture.width = TABELLA_MOST_SIDE_WRITTEN;
    CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
    tabella_free(file);
}

/* A file whose two headers say different things about its alpha, which is there. */
static void alpha_calls(void) {
    enum {
        HINT_AT = 42, /* behind the headers of the file, of the canvas and of the pixels */
    };
    const uint8_t clear[4] = {1, 2, 3, 0};
    const tabella_picture picture = {.pixels = clear, .stride = 4, .width = 1, .height = 1, .layout = TABELLA_RGBA};
    const tabella_extras extras = {.xmp = clear, .xmp_size = 3};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_write(&picture, &(tabella_options){.extras = &extras}, &file, &size) == TABELLA_OK);
    CHECK(memcmp(file + 30, "VP8L", 4) == 0 && (file[HINT_AT] & 0x10U) != 0U);
    file[HINT_AT] ^= 0x10U;
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
    CHECK(info.has_alpha);
    uint8_t back[4];
    CHECK(tabella_read(file, size, NULL, TABELLA_RGBA, back, 4) == TABELLA_OK && memcmp(back, clear, 4) == 0);
    tabella_free(file);
}

static void animation_calls(void) {
    const tabella_picture good = {
        .pixels = pixels, .stride = (size_t)WIDTH * 4U, .width = WIDTH, .height = HEIGHT, .layout = TABELLA_RGBA};
    tabella_animation a = {.width = WIDTH, .height = 0};
    tabella_animation_writer *w = NULL;
    CHECK(tabella_animation_writer_open(&a, NULL, &w) == TABELLA_BAD_ARGUMENT);
    a.height = TABELLA_MOST_SIDE_WRITTEN + 1;
    CHECK(tabella_animation_writer_open(&a, NULL, &w) == TABELLA_TOO_LARGE);
    a.height = HEIGHT;
    a.loops = TABELLA_MOST_LOOPS + 1;
    CHECK(tabella_animation_writer_open(&a, NULL, &w) == TABELLA_BAD_ARGUMENT && w == NULL);
    a.loops = TABELLA_MOST_LOOPS;
    CHECK(tabella_animation_writer_open(&a, NULL, &w) == TABELLA_OK);
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_animation_writer_finish(w, &file, &size) == TABELLA_BAD_ARGUMENT); /* without any picture */
    tabella_picture p = good;
    p.width -= 1U;
    CHECK(tabella_animation_writer_add(w, &p, 10) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_animation_writer_add(w, NULL, 10) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_animation_writer_add(w, &good, 10) == TABELLA_OK); /* wrong arguments do no harm */
    CHECK(tabella_animation_writer_finish(w, &file, &size) == TABELLA_OK);
    CHECK(tabella_animation_writer_add(w, &good, 10) == TABELLA_BAD_ARGUMENT);
    tabella_animation_writer_close(w);
    tabella_animation_writer_close(NULL);

    static uint8_t back[sizeof pixels];
    tabella_player *player = NULL;
    tabella_shown shown;
    CHECK(tabella_player_open(file, size, NULL, (tabella_layout)99, &player) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_player_open(file, size, &(tabella_options){.memory = 1000}, TABELLA_RGBA, &player) ==
          TABELLA_TOO_LARGE);
    CHECK(tabella_player_open(file, size, NULL, TABELLA_RGBA, &player) == TABELLA_OK);
    CHECK(tabella_player_next(player, back, good.stride - 1U, &shown) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_player_next(player, back, good.stride, &shown) == TABELLA_OK && !shown.is_end);
    CHECK(shown.milliseconds == 10U && memcmp(back, pixels, sizeof back) == 0);
    CHECK(tabella_player_next(player, back, good.stride, &shown) == TABELLA_OK && shown.is_end && shown.start == 10U);
    CHECK(tabella_player_next(player, back, good.stride, &shown) == TABELLA_OK && shown.is_end);
    tabella_player_close(player);
    tabella_player_close(NULL);
    tabella_free(file);
}

/* A lossy file of a chunk with alpha and one with the rest: what it says of itself, and each way to cut it off. */
static void lossy_calls(void) {
    uint8_t *file = NULL;
    const size_t size = WebPEncodeRGBA(pixels, WIDTH, HEIGHT, WIDTH * 4, 60, &file);
    CHECK(size != 0U);
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
    CHECK(info.width == WIDTH && info.height == HEIGHT && info.can_read && info.is_lossy && info.has_alpha);
    static uint8_t back[sizeof pixels];
    const size_t stride = (size_t)WIDTH * 4U;
    CHECK(tabella_read(file, size, NULL, TABELLA_BGRA, back, stride - 1U) == TABELLA_BAD_ARGUMENT);
    CHECK(tabella_read(file, size, NULL, TABELLA_BGRA, back, stride) == TABELLA_OK);
    for (size_t cut = 0; cut < size; ++cut) {
        CHECK(tabella_read(file, cut, NULL, TABELLA_BGRA, back, stride) == TABELLA_CUT_OFF);
    }
    for (size_t memory = 1; memory < 1U << 18U; memory = memory * 3U + 1U) {
        const tabella_options options = {.memory = memory};
        const tabella_status status = tabella_read(file, size, &options, TABELLA_BGRA, back, stride);
        CHECK(status == TABELLA_TOO_LARGE || (status == TABELLA_OK && memory > 9999U));
    }
    WebPFree(file);
}

int main(void) {
    for (size_t i = 0; i < sizeof pixels; ++i) {
        pixels[i] = (uint8_t)((i % 7U != 0U) ? i / 40U : i * i / 9U);
    }
    write_calls();
    read_calls();
    widest_calls();
    alpha_calls();
    animation_calls();
    lossy_calls();
    puts("calls answer as they should");
    return 0;
}
