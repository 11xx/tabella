/* no_memory [step]: lets each request for memory fail in turn, while writing and while reading. With a step, only each
 * step-th one fails while large pictures are written, and the next picture or number of threads begins at another one.
 * Built with malloc, calloc and realloc wrapped by the linker. */
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/encode.h>

#include "check.h"
#include "tabella.h"

static _Atomic int left; /* requests until one fails; below 0 none does */

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *old, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *old, size_t size);

static int fails(void) {
    const int is_last = atomic_load(&left) >= 0 && atomic_fetch_sub(&left, 1) == 0;
    errno = is_last ? ENOMEM : errno; /* which the C library itself looks at */
    return is_last;
}

void *__wrap_malloc(size_t size) {
    return fails() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size) {
    return fails() ? NULL : __real_calloc(count, size);
}

void *__wrap_realloc(void *old, size_t size) {
    return fails() ? NULL : __real_realloc(old, size);
}

enum {
    WIDTH = 900,
    HEIGHT = 700,
};

/* Writes and reads what stands beside the pixels. */
static void check_extras(void) {
    static uint8_t pixels[30 * 20 * 3];
    static uint8_t notes[3000];
    const tabella_picture picture = {.pixels = pixels, .stride = 90, .width = 30, .height = 20};
    const tabella_extras extras = {.icc = notes, .icc_size = 2000, .exif = notes, .exif_size = 9, .xmp_size = 0};
    const tabella_options options = {.extras = &extras};
    int is_over = 0;
    for (int n = 0; !is_over; ++n) {
        uint8_t *file = NULL;
        size_t size = 0;
        tabella_extras *back = NULL;
        atomic_store(&left, n);
        tabella_status status = tabella_write(&picture, &options, &file, &size);
        if (status == TABELLA_OK) {
            status = tabella_read_extras(file, size, NULL, &back);
        }
        is_over = atomic_load(&left) >= 0;
        atomic_store(&left, -1);
        CHECK(status == TABELLA_OK ? back->icc_size == 2000U : status == TABELLA_NO_MEMORY && back == NULL);
        tabella_free(back);
        tabella_free(file);
    }
}

/* Writes three pictures, of which the second has holes and the third fills them, and plays them. */
static tabella_status animate(uint8_t *shown) {
    static uint8_t pixels[3][90 * 70 * 4];
    const tabella_animation animation = {.width = 90, .height = 70};
    const tabella_extras extras = {.exif = pixels[0], .exif_size = 100};
    tabella_animation_writer *w = NULL;
    tabella_player *player = NULL;
    uint8_t *file = NULL;
    size_t size = 0;
    tabella_status status = tabella_animation_writer_open(&animation, &(tabella_options){.extras = &extras}, &w);
    for (uint32_t i = 0; i < 3U && status == TABELLA_OK; ++i) {
        for (uint32_t k = 0; k < sizeof pixels[i]; k += 4U) {
            const bool is_hole = i == 1U && k % 360U < 80U && k > 8000U;
            const uint8_t pixel[4] = {(uint8_t)(k / 700U), 7, (uint8_t)(k % 9U), is_hole ? 0 : 255};
            memcpy(pixels[i] + k, pixel, 4);
        }
        const tabella_picture p = {pixels[i], 360, 90, 70, TABELLA_RGBA};
        status = tabella_animation_writer_add(w, &p, 50);
    }
    status = (status == TABELLA_OK) ? tabella_animation_writer_finish(w, &file, &size) : status;
    tabella_animation_writer_close(w);
    status = (status == TABELLA_OK) ? tabella_player_open(file, size, NULL, TABELLA_RGBA, &player) : status;
    for (uint32_t i = 0; i < 3U && status == TABELLA_OK; ++i) {
        tabella_shown s;
        status = tabella_player_next(player, shown, 360, &s);
        CHECK(status != TABELLA_OK || memcmp(shown, pixels[i], sizeof pixels[i]) == 0);
    }
    tabella_player_close(player);
    tabella_free(file);
    return status;
}

static void check_animation(void) {
    static uint8_t shown[90 * 70 * 4];
    int n = 0;
    for (int is_over = 0; !is_over; ++n) {
        atomic_store(&left, n);
        const tabella_status status = animate(shown);
        is_over = atomic_load(&left) >= 0;
        atomic_store(&left, -1);
        CHECK(status == TABELLA_OK || status == TABELLA_NO_MEMORY);
    }
    printf("animation: %d requests\n", n);
}

/* A lossy file with alpha, which takes memory of both ways to read. */
static void read_lossy(const uint8_t *rgb) {
    uint8_t *rgba = __real_malloc(WIDTH * HEIGHT * 4);
    CHECK(rgba != NULL);
    for (uint32_t i = 0; i < WIDTH * HEIGHT; ++i) {
        memcpy(rgba + i * 4U, rgb + i * 3U, 3);
        rgba[i * 4U + 3U] = (uint8_t)(i % WIDTH / 5U);
    }
    uint8_t *file = NULL;
    const size_t size = WebPEncodeRGBA(rgba, WIDTH, HEIGHT, WIDTH * 4, 70, &file);
    uint8_t *whole = NULL;
    CHECK(size != 0U && tabella_read_new(file, size, NULL, TABELLA_RGBA, &whole, NULL) == TABELLA_OK);
    for (uint32_t threads = 1; threads <= 4U; threads += 3U) {
        const tabella_options options = {.threads = threads};
        int n = 0;
        for (;; ++n) {
            uint8_t *back = NULL;
            atomic_store(&left, n);
            const tabella_status status = tabella_read_new(file, size, &options, TABELLA_RGBA, &back, NULL);
            const int is_over = atomic_load(&left) >= 0;
            atomic_store(&left, -1);
            CHECK(status == TABELLA_OK ? memcmp(back, whole, WIDTH * HEIGHT * 4) == 0 : status == TABELLA_NO_MEMORY);
            tabella_free(back);
            if (is_over) {
                break;
            }
        }
        printf("reading a lossy file, %u threads: %d requests\n", threads, n);
    }
    tabella_free(whole);
    WebPFree(file);
    free(rgba);
}

int main(int argc, char **argv) {
    const int step = argc > 1 ? atoi(argv[1]) : 1;
    int round = 0;
    CHECK(step > 0);
    check_extras();
    check_animation();
    uint8_t *p = __real_malloc(WIDTH * HEIGHT * 3);
    CHECK(p != NULL);
    for (int kind = 0; kind < 3; ++kind) {
        for (uint32_t i = 0; i < WIDTH * HEIGHT; ++i) {
            const uint32_t x = i % WIDTH;
            const uint32_t y = i / WIDTH;
            const uint32_t noise = i * 2654435761U >> 29U;
            const int is_photo = kind == 1 || (kind == 2 && x > WIDTH / 2);
            p[i * 3U] = (uint8_t)(is_photo ? x / 4U + noise : x / 9U * (y / 13U) % 200U);
            p[i * 3U + 1U] = (uint8_t)(is_photo ? y / 4U + noise : x / 9U % 50U);
            p[i * 3U + 2U] = (uint8_t)(is_photo ? x + y : 7U);
        }
        const tabella_picture picture = {.pixels = p, .stride = WIDTH * 3, .width = WIDTH, .height = HEIGHT};
        uint8_t *file = NULL;
        size_t size = 0;
        atomic_store(&left, -1);
        CHECK(tabella_write(&picture, NULL, &file, &size) == TABELLA_OK);
        for (uint32_t threads = 1; threads <= 4U; threads += 3U) {
            const tabella_options options = {.threads = threads};
            int n = round++ % step;
            for (;; n += step) {
                uint8_t *other = NULL;
                size_t other_size = 0;
                atomic_store(&left, n);
                const tabella_status status = tabella_write(&picture, &options, &other, &other_size);
                const int is_over = atomic_load(&left) >= 0;
                atomic_store(&left, -1);
                if (status == TABELLA_OK) { /* some requests can be done without */
                    CHECK(other_size == size && memcmp(other, file, size) == 0);
                } else {
                    CHECK(status == TABELLA_NO_MEMORY && other == NULL);
                }
                tabella_free(other);
                if (is_over) {
                    break;
                }
            }
            printf("writing, %u threads: %d requests\n", threads, n);
        }
        int n = 0;
        for (;; ++n) {
            uint8_t *back = NULL;
            atomic_store(&left, n);
            const tabella_options options = {.memory = (n % 2 != 0) ? (size_t)1U << 30U : 0U}; /* never reached */
            const tabella_status status = tabella_read_new(file, size, &options, TABELLA_RGB, &back, NULL);
            const int is_over = atomic_load(&left) >= 0;
            atomic_store(&left, -1);
            CHECK(status == TABELLA_OK ? memcmp(back, p, WIDTH * HEIGHT * 3) == 0 : status == TABELLA_NO_MEMORY);
            tabella_free(back);
            if (is_over) {
                break;
            }
        }
        printf("reading: %d requests\n", n);
        tabella_free(file);
    }
    atomic_store(&left, -1);
    read_lossy(p);
    free(p);
    return 0;
}
