/* race rounds pictures: the trial, libwebp and titellus take turns, each call in a new process, all on one thread. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <titellus.h>
#include <unistd.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include "../src/webp.h"

typedef struct result {
    double write, read;
    size_t size;
    int same;
} result;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static result call(int who, const uint8_t *p, uint32_t w, uint32_t h, uint32_t n) {
    result r = {0};
    uint8_t *file = NULL;
    uint8_t *back = NULL;
    WebPMemoryWriter to;
    int rw = 0;
    int rh = 0;
    titellus_layout layout = n == 4U ? TITELLUS_RGBA : TITELLUS_RGB;
    titellus_options one = {.threads = 1};
    titellus_info info;
    double t = now();
    if (who == 0) {
        file = wt_write(p, w, h, n, &r.size);
    } else if (who == 1) {
        titellus_picture picture = {.pixels = p, .stride = (size_t)w * n, .width = w, .height = h, .layout = layout};
        if (titellus_write(&picture, &one, &file, &r.size) != TITELLUS_OK) {
            return r;
        }
    } else {
        WebPConfig c;
        WebPPicture a;
        WebPConfigInit(&c);
        WebPConfigLosslessPreset(&c, who == 2 ? 0 : who == 3 ? 3 : 6);
        c.exact = 1;
        WebPPictureInit(&a);
        a.use_argb = 1;
        a.width = (int)w;
        a.height = (int)h;
        WebPMemoryWriterInit(&to);
        a.writer = WebPMemoryWrite;
        a.custom_ptr = &to;
        (n == 4U ? WebPPictureImportRGBA : WebPPictureImportRGB)(&a, p, (int)(w * n));
        if (!WebPEncode(&c, &a)) {
            return r;
        }
        WebPPictureFree(&a);
        file = to.mem;
        r.size = to.size;
    }
    r.write = now() - t;
    t = now();
    if (who == 1) {
        if (titellus_read_new(file, r.size, &one, layout, &back, &info) != TITELLUS_OK) {
            return r;
        }
    } else {
        back = n == 4U ? WebPDecodeRGBA(file, r.size, &rw, &rh) : WebPDecodeRGB(file, r.size, &rw, &rh);
    }
    r.read = now() - t;
    r.same = back != NULL && memcmp(back, p, (size_t)w * h * n) == 0;
    return r;
}

static int by_size(const void *a, const void *b) {
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv) {
    static const char *const names[] = {"trial", "titellus", "webp-0", "webp-3", "webp-6"};
    int rounds = atoi(argv[1]);
    for (int a = 2; a < argc; ++a) {
        FILE *f = fopen(argv[a], "rb");
        uint32_t head[4];
        if (f == NULL || fread(head, 4, 4, f) != 4) {
            return 1;
        }
        size_t bytes = (size_t)head[1] * head[2] * head[3];
        uint8_t *p = malloc(bytes);
        if (fread(p, 1, bytes, f) != bytes) {
            return 1;
        }
        fclose(f);
        double writes[5][64];
        double reads[5][64];
        result last[5];
        int turns[5] = {0};
        for (int r = 0; r < rounds; ++r) {
            for (int who = 0; who < 5; ++who) {
                if (who >= 3 && r > 0 && last[who].write > 200) {
                    continue; /* slow ones are steady enough */
                }
                int ends[2];
                if (pipe(ends) != 0) {
                    return 1;
                }
                if (fork() == 0) {
                    result one = call(who, p, head[1], head[2], head[3]);
                    _exit(write(ends[1], &one, sizeof one) != sizeof one);
                }
                close(ends[1]);
                last[who] = (result){0};
                if (read(ends[0], &last[who], sizeof last[who]) < 0) {
                    return 1;
                }
                close(ends[0]);
                wait(NULL);
                writes[who][turns[who]] = last[who].write;
                reads[who][turns[who]++] = last[who].read;
            }
        }
        for (int who = 0; who < 5; ++who) {
            qsort(writes[who], (size_t)turns[who], sizeof(double), by_size);
            qsort(reads[who], (size_t)turns[who], sizeof(double), by_size);
            printf("%s\t%s\t%zu\t%.3f\t%.3f\t%d\n", strrchr(argv[a], '/') + 1, names[who], last[who].size,
                   writes[who][turns[who] / 2], reads[who][turns[who] / 2], last[who].same);
        }
        fflush(stdout);
        free(p);
    }
    return 0;
}
