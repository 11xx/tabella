/* time_read rounds files: times only reading. With LIBWEBP set, libwebp reads. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <webp/decode.h>

#include "../include/webptrial.h"

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    int rounds = atoi(argv[1]);
    for (int a = 2; a < argc; ++a) {
        FILE *f = fopen(argv[a], "rb");
        static uint8_t file[1 << 26];
        size_t size = fread(file, 1, sizeof file, f);
        fclose(f);
        double least = 1e9;
        for (int r = 0; r < rounds; ++r) {
            uint8_t *p = NULL;
            int w;
            int h;
            double t = now();
            if (getenv("LIBWEBP") != NULL) {
                p = WebPDecodeRGB(file, size, &w, &h);
            } else {
                webptrial_read_new(file, size, NULL, WEBPTRIAL_RGB, &p, NULL);
            }
            t = now() - t;
            least = t < least ? t : least;
            free(p);
        }
        printf("%s %.2f\n", argv[a], least);
    }
    return 0;
}
