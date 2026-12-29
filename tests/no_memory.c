/* no_memory: lets each request for memory fail in turn, while writing and while reading. Built with malloc, calloc and
 * realloc wrapped by the linker. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "webptrial.h"

static _Atomic int left; /* requests until one fails; below 0 none does */

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *old, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *old, size_t size);

static int fails(void) {
    return atomic_load(&left) >= 0 && atomic_fetch_sub(&left, 1) == 0;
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

int main(void) {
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
        const webptrial_picture picture = {.pixels = p, .stride = WIDTH * 3, .width = WIDTH, .height = HEIGHT};
        uint8_t *file = NULL;
        size_t size = 0;
        atomic_store(&left, -1);
        CHECK(webptrial_write(&picture, NULL, &file, &size) == WEBPTRIAL_OK);
        for (uint32_t threads = 1; threads <= 4U; threads += 3U) {
            const webptrial_options options = {.threads = threads};
            int n = 0;
            for (;; ++n) {
                uint8_t *other = NULL;
                size_t other_size = 0;
                atomic_store(&left, n);
                const webptrial_status status = webptrial_write(&picture, &options, &other, &other_size);
                const int is_over = atomic_load(&left) >= 0;
                atomic_store(&left, -1);
                if (status == WEBPTRIAL_OK) { /* some requests can be done without */
                    CHECK(other_size == size && memcmp(other, file, size) == 0);
                } else {
                    CHECK(status == WEBPTRIAL_NO_MEMORY && other == NULL);
                }
                webptrial_free(other);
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
            const webptrial_status status = webptrial_read_new(file, size, NULL, WEBPTRIAL_RGB, &back, NULL);
            const int is_over = atomic_load(&left) >= 0;
            atomic_store(&left, -1);
            CHECK(status == WEBPTRIAL_OK ? memcmp(back, p, WIDTH * HEIGHT * 3) == 0 : status == WEBPTRIAL_NO_MEMORY);
            webptrial_free(back);
            if (is_over) {
                break;
            }
        }
        printf("reading: %d requests\n", n);
        webptrial_free(file);
    }
    free(p);
    return 0;
}
