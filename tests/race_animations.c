/* race_animations rounds files...: writes the pictures of animations in WebP files again, with this library and with
 * libwebp's animation encoder, which img2webp, gif2webp and FFmpeg use too. Prints bytes and the least time of all
 * rounds in milliseconds, wall and processor. The first line says which settings stand in which column. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>

#include "check.h"
#include "tabella.h"

enum {
    MOST_PICTURES = 600,
    MOST_BYTES = 1 << 28, /* of all pictures of a file */
    WAYS = 4,
};

typedef struct film {
    uint32_t width, height, count;
    uint8_t *pictures[MOST_PICTURES];
    uint32_t milliseconds[MOST_PICTURES];
} film;

typedef struct result {
    size_t size;
    double wall, processor;
} result;

static double now(clockid_t clock) {
    struct timespec t;
    CHECK(clock_gettime(clock, &t) == 0);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

static uint8_t *load(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL && fseek(f, 0, SEEK_END) == 0);
    *size = (size_t)ftell(f);
    rewind(f);
    uint8_t *bytes = malloc(*size);
    CHECK(bytes != NULL && fread(bytes, 1, *size, f) == *size);
    (void)fclose(f);
    return bytes;
}

static void read_film(const uint8_t *file, size_t size, film *f) {
    tabella_info info;
    tabella_player *p = NULL;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK);
    CHECK(tabella_player_open(file, size, NULL, TABELLA_RGBA, &p) == TABELLA_OK);
    f->width = info.width;
    f->height = info.height;
    const size_t bytes = (size_t)f->width * f->height * 4U;
    uint8_t *canvas = malloc(bytes);
    CHECK(canvas != NULL);
    tabella_shown shown;
    while (f->count < MOST_PICTURES && (f->count + 1U) * bytes <= MOST_BYTES &&
           tabella_player_next(p, canvas, (size_t)f->width * 4U, &shown) == TABELLA_OK && !shown.is_end) {
        f->pictures[f->count] = malloc(bytes);
        CHECK(f->pictures[f->count] != NULL);
        memcpy(f->pictures[f->count], canvas, bytes);
        f->milliseconds[f->count++] = shown.milliseconds;
    }
    free(canvas);
    tabella_player_close(p);
}

static size_t write_mine(const film *f, uint32_t threads) {
    tabella_animation_writer *w = NULL;
    const tabella_animation a = {.width = f->width, .height = f->height};
    CHECK(tabella_animation_writer_open(&a, &(tabella_options){.threads = threads}, &w) == TABELLA_OK);
    for (uint32_t i = 0; i < f->count; ++i) {
        const tabella_picture p = {f->pictures[i], (size_t)f->width * 4U, f->width, f->height, TABELLA_RGBA};
        CHECK(tabella_animation_writer_add(w, &p, f->milliseconds[i]) == TABELLA_OK);
    }
    uint8_t *file = NULL;
    size_t size = 0;
    CHECK(tabella_animation_writer_finish(w, &file, &size) == TABELLA_OK);
    tabella_animation_writer_close(w);
    tabella_free(file);
    return size;
}

static size_t write_theirs(const film *f, bool is_small) {
    WebPAnimEncoderOptions options;
    WebPConfig config;
    CHECK(WebPAnimEncoderOptionsInit(&options) && WebPConfigInit(&config));
    config.lossless = 1;
    config.exact = 1;
    options.minimize_size = is_small ? 1 : 0;
    options.kmin = is_small ? 0 : 9; /* as gif2webp */
    options.kmax = is_small ? 0 : 17;
    WebPAnimEncoder *e = WebPAnimEncoderNew((int)f->width, (int)f->height, &options);
    CHECK(e != NULL);
    int time = 0;
    for (uint32_t i = 0; i < f->count; ++i) {
        WebPPicture p;
        CHECK(WebPPictureInit(&p));
        p.use_argb = 1;
        p.width = (int)f->width;
        p.height = (int)f->height;
        CHECK(WebPPictureImportRGBA(&p, f->pictures[i], (int)f->width * 4) && WebPAnimEncoderAdd(e, &p, time, &config));
        WebPPictureFree(&p);
        time += (int)f->milliseconds[i];
    }
    WebPData file;
    CHECK(WebPAnimEncoderAdd(e, NULL, time, NULL) && WebPAnimEncoderAssemble(e, &file));
    const size_t size = file.size;
    WebPDataClear(&file);
    WebPAnimEncoderDelete(e);
    return size;
}

static void measure(const film *f, uint32_t way, result *r) {
    const double wall = now(CLOCK_MONOTONIC);
    const double processor = now(CLOCK_PROCESS_CPUTIME_ID);
    r->size = (way < 2U) ? write_mine(f, (way == 0U) ? 1U : 8U) : write_theirs(f, way == 3U);
    const double took = now(CLOCK_MONOTONIC) - wall;
    const double worked = now(CLOCK_PROCESS_CPUTIME_ID) - processor;
    r->wall = (r->wall == 0.0 || took < r->wall) ? took : r->wall;
    r->processor = (r->processor == 0.0 || worked < r->processor) ? worked : r->processor;
}

int main(int argc, char **argv) {
    CHECK(argc > 2);
    const int rounds = atoi(argv[1]);
    const uint32_t ways = (rounds > 0) ? WAYS : 1U; /* 0 is a quick look at this library alone */
    puts("file\tpictures\ttabella 1 thread\twall\tcpu\ttabella 8 threads\twall\tcpu\tlibwebp\twall\tcpu\tlibwebp "
         "smallest"
         "\twall\tcpu");
    for (int i = 2; i < argc; ++i) {
        size_t size = 0;
        uint8_t *file = load(argv[i], &size);
        static film f;
        f = (film){0};
        read_film(file, size, &f);
        result r[WAYS] = {0};
        for (int k = 0; k == 0 || k < rounds; ++k) {
            for (uint32_t way = 0; way < ways; ++way) {
                if (k == 0 || way < 2U) { /* the slow ones run once */
                    measure(&f, way, &r[way]);
                }
            }
        }
        const char *name = strrchr(argv[i], '/');
        printf("%s\t%u", (name != NULL) ? name + 1 : argv[i], f.count);
        for (uint32_t way = 0; way < ways; ++way) {
            printf("\t%zu\t%.2f\t%.2f", r[way].size, r[way].wall, r[way].processor);
        }
        puts("");
        (void)fflush(stdout);
        for (uint32_t k = 0; k < f.count; ++k) {
            free(f.pictures[k]);
        }
        free(file);
    }
    return 0;
}
