/* calls: what the functions answer to arguments that make no sense, and to files that are not whole. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "webptrial.h"

enum {
    WIDTH = 70,
    HEIGHT = 50,
};

static uint8_t pixels[WIDTH * HEIGHT * 4];

static void write_calls(void) {
    uint8_t *const before = pixels;
    uint8_t *file = before;
    size_t size = 7;
    const webptrial_picture good = {
        .pixels = pixels, .stride = (size_t)WIDTH * 4U, .width = WIDTH, .height = HEIGHT, .layout = WEBPTRIAL_RGBA};
    webptrial_picture p = good;
    p.width = 0;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_BAD_ARGUMENT);
    p = good;
    p.height = 0;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_BAD_ARGUMENT);
    p = good;
    p.stride -= 1U;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_BAD_ARGUMENT);
    p = good;
    p.pixels = NULL;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_BAD_ARGUMENT);
    p = good;
    p.layout = (webptrial_layout)99;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_BAD_ARGUMENT);
    p = good;
    p.height = WEBPTRIAL_MOST_SIDE + 1;
    CHECK(webptrial_write(&p, NULL, &file, &size) == WEBPTRIAL_TOO_LARGE);
    CHECK(file == before && size == 7U);
}

static void read_calls(void) {
    const webptrial_picture picture = {
        .pixels = pixels, .stride = (size_t)WIDTH * 4U, .width = WIDTH, .height = HEIGHT, .layout = WEBPTRIAL_RGBA};
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(webptrial_write(&picture, NULL, &file, &size) == WEBPTRIAL_OK);
    webptrial_info info;
    CHECK(webptrial_read_info(file, size, &info) == WEBPTRIAL_OK);
    CHECK(info.width == WIDTH && info.height == HEIGHT && info.can_read && !info.has_profile);
    static uint8_t back[sizeof pixels];
    const size_t stride = (size_t)WIDTH * 4U;
    CHECK(webptrial_read(file, size, NULL, WEBPTRIAL_RGBA, back, stride - 1U) == WEBPTRIAL_BAD_ARGUMENT);
    CHECK(webptrial_read(file, size, NULL, (webptrial_layout)99, back, stride) == WEBPTRIAL_BAD_ARGUMENT);
    CHECK(webptrial_read(file, size, NULL, WEBPTRIAL_RGBA, back, stride) == WEBPTRIAL_OK);
    CHECK(memcmp(back, pixels, sizeof back) == 0);
    for (size_t cut = 0; cut < size; ++cut) {
        CHECK(webptrial_read(file, cut, NULL, WEBPTRIAL_RGBA, back, stride) == WEBPTRIAL_CUT_OFF);
    }
    uint8_t *made = NULL;
    file[0] = 'X';
    CHECK(webptrial_read_new(file, size, NULL, WEBPTRIAL_RGBA, &made, NULL) == WEBPTRIAL_NOT_WEBP && made == NULL);
    webptrial_free(file);
    webptrial_free(NULL);
}

int main(void) {
    for (size_t i = 0; i < sizeof pixels; ++i) {
        pixels[i] = (uint8_t)((i % 7U != 0U) ? i / 40U : i * i / 9U);
    }
    write_calls();
    read_calls();
    puts("calls answer as they should");
    return 0;
}
