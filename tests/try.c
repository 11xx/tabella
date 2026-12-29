/* try [-n rounds] [-l level of libwebp] pictures: writes each, checks it with libwebp and prints size and times. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <webp/decode.h>

#include "webptrial.h"

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    int rounds = 3;
    int first = 1;
    if (argc > 2 && strcmp(argv[1], "-n") == 0) {
        rounds = atoi(argv[2]);
        first = 3;
    }
    int bad = 0;
    webptrial_options options = {.threads = getenv("THREADS") != NULL ? (uint32_t)atoi(getenv("THREADS")) : 1U};
    for (int a = first; a < argc; ++a) {
        FILE *f = fopen(argv[a], "rb");
        uint32_t head[4];
        if (f == NULL || fread(head, 4, 4, f) != 4) {
            return 1;
        }
        size_t bytes = (size_t)head[1] * head[2] * head[3];
        uint8_t *pixels = malloc(bytes);
        if (fread(pixels, 1, bytes, f) != bytes) {
            return 1;
        }
        fclose(f);
        double least = 1e9;
        size_t size = 0;
        uint8_t *file = NULL;
        for (int r = 0; r < rounds; ++r) {
            free(file);
            double t = now();
            webptrial_picture picture = {
                .pixels = pixels,
                .stride = (size_t)head[1] * head[3],
                .width = head[1],
                .height = head[2],
                .layout = head[3] == 4U ? WEBPTRIAL_RGBA : WEBPTRIAL_RGB,
            };
            file = NULL;
            webptrial_write(&picture, &options, &file, &size);
            t = now() - t;
            least = t < least ? t : least;
        }
        const char *name = strrchr(argv[a], '/') != NULL ? strrchr(argv[a], '/') + 1 : argv[a];
        if (file == NULL) {
            printf("%s\t0\t0\tunsupported\t0\t0\n", name);
            continue;
        }
        int w = 0;
        int h = 0;
        double reading = 1e9;
        uint8_t *back = NULL;
        for (int r = 0; r < rounds; ++r) {
            WebPFree(back);
            double t = now();
            back = head[3] == 4U ? WebPDecodeRGBA(file, size, &w, &h) : WebPDecodeRGB(file, size, &w, &h);
            t = now() - t;
            reading = t < reading ? t : reading;
        }
        int same = back != NULL && (uint32_t)w == head[1] && (uint32_t)h == head[2] && memcmp(back, pixels, bytes) == 0;
        bad += !same;
        printf("%s\t%zu\t%.2f\t%s\t%.2f", name, size, least,
               same           ? "same"
               : back == NULL ? "UNREADABLE"
                              : "WRONG",
               reading);
        fflush(stdout);
        if (getenv("KEEP") != NULL) {
            char path[4096];
            snprintf(path, sizeof path, "%s/%s.webp", getenv("KEEP"), name);
            FILE *o = fopen(path, "wb");
            fwrite(file, 1, size, o);
            fclose(o);
        }
        WebPFree(back);
        double mine = 1e9;
        for (int r = 0; r < rounds; ++r) {
            uint8_t *b = NULL;
            double t = now();
            webptrial_status st =
                webptrial_read_new(file, size, NULL, head[3] == 4U ? WEBPTRIAL_RGBA : WEBPTRIAL_RGB, &b, NULL);
            t = now() - t;
            mine = t < mine ? t : mine;
            if (st != WEBPTRIAL_OK || memcmp(b, pixels, bytes) != 0) {
                printf("OWN READER WRONG\n");
                bad = 1;
            }
            free(b);
        }
        printf("\t%.2f\n", mine);
        free(file);
        free(pixels);
    }
    return bad != 0;
}
