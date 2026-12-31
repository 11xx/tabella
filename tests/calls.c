/* calls: what the functions answer to arguments that make no sense, and to files that are not whole. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    p.height = TABELLA_MOST_SIDE + 1;
    CHECK(tabella_write(&p, NULL, &file, &size) == TABELLA_TOO_LARGE);
    const tabella_extras bad = {.exif_size = 3};
    CHECK(tabella_write(&good, &(tabella_options){.extras = &bad}, &file, &size) == TABELLA_BAD_ARGUMENT);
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
    for (size_t cut = 0; cut < size; ++cut) {
        CHECK(tabella_read(file, cut, NULL, TABELLA_RGBA, back, stride) == TABELLA_CUT_OFF);
    }
    uint8_t *made = NULL;
    file[0] = 'X';
    CHECK(tabella_read_new(file, size, NULL, TABELLA_RGBA, &made, NULL) == TABELLA_NOT_WEBP && made == NULL);
    tabella_free(file);
    tabella_free(NULL);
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
