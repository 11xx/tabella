/* animate first count: writes random animations, and plays them with libwebp's decoder and with this library's. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/demux.h>

#include "check.h"
#include "tabella.h"

enum {
    SIDE = 60,
    MOST_PICTURES = 12,
};

static uint64_t state;

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

typedef struct film {
    uint32_t width, height, count;
    uint32_t kind;
    uint32_t milliseconds[MOST_PICTURES];
    uint8_t *pictures[MOST_PICTURES]; /* red, green, blue and alpha */
} film;

static void put_colour(uint8_t *to, uint32_t colour) {
    for (uint32_t k = 0; k < 4U; ++k) {
        to[k] = (uint8_t)(colour >> (8U * k));
    }
}

static uint32_t any_colour(const film *f) {
    const uint32_t alpha = (f->kind == 0U) ? 255U : (f->kind == 1U) ? (any(2) != 0U ? 255U : 0U) : any(256);
    return alpha << 24U | (any(5) * 60U) << 16U | (any(5) * 60U) << 8U | (alpha != 0U || any(4) == 0U ? any(256) : 0U);
}

/* Fills a random part with one colour, or with noise, or moves what is there. */
static void change(const film *f, uint8_t *p) {
    const uint32_t left = any(f->width);
    const uint32_t top = any(f->height);
    const uint32_t right = left + 1U + any(f->width - left);
    const uint32_t bottom = top + 1U + any(f->height - top);
    const uint32_t what = any(4);
    uint32_t colour = any_colour(f);
    for (uint32_t y = top; y < bottom; ++y) {
        for (uint32_t x = left; x < right; ++x) {
            uint8_t *to = p + ((size_t)y * f->width + x) * 4U;
            if (what == 0U && any(3) == 0U) {
                colour = any_colour(f);
            }
            if (what == 1U && y + 1U < f->height) {
                memcpy(to, to + (size_t)f->width * 4U, 4);
            } else if (what != 2U || any(6) == 0U) {
                put_colour(to, colour);
            }
        }
    }
}

static void draw(film *f) {
    const uint32_t more = (any(100) == 0U) ? 500U : 0U; /* enough for several threads */
    f->width = 1U + more + any(SIDE);
    f->height = 1U + more + any(SIDE);
    f->count = 1U + any(MOST_PICTURES);
    f->kind = any(3);
    const size_t size = (size_t)f->width * f->height * 4U;
    for (uint32_t i = 0; i < f->count; ++i) {
        f->pictures[i] = malloc(size);
        CHECK(f->pictures[i] != NULL);
        f->milliseconds[i] = (any(60) == 0U) ? 40000000U : any(20) * 10U;
        if (i != 0U) {
            memcpy(f->pictures[i], f->pictures[i - 1U], size);
        } else {
            const uint32_t colour = any_colour(f);
            for (size_t k = 0; k < size; k += 4U) {
                put_colour(f->pictures[0] + k, colour);
            }
        }
        for (uint32_t n = any(4); n > 0U; --n) {
            change(f, f->pictures[i]);
        }
    }
}

static uint8_t *write_film(const film *f, uint32_t threads, size_t *size) {
    static const uint8_t note[5] = "note";
    const tabella_extras extras = {.exif = note, .exif_size = f->count % 6U};
    const tabella_options options = {.threads = threads, .extras = &extras};
    const tabella_animation animation = {
        .width = f->width, .height = f->height, .loops = f->count, .full_milliseconds = f->kind * 300U};
    tabella_animation_writer *w = NULL;
    CHECK(tabella_animation_writer_open(&animation, &options, &w) == TABELLA_OK);
    for (uint32_t i = 0; i < f->count; ++i) {
        const tabella_picture p = {
            .pixels = f->pictures[i],
            .stride = (size_t)f->width * 4U,
            .width = f->width,
            .height = f->height,
            .layout = TABELLA_RGBA,
        };
        CHECK(tabella_animation_writer_add(w, &p, f->milliseconds[i]) == TABELLA_OK);
    }
    uint8_t *file = NULL;
    CHECK(tabella_animation_writer_finish(w, &file, size) == TABELLA_OK);
    tabella_animation_writer_close(w);
    return file;
}

static bool has_holes(const film *f) {
    for (uint32_t i = 0; i < f->count; ++i) {
        for (size_t k = 3; k < (size_t)f->width * f->height * 4U; k += 4U) {
            if (f->pictures[i][k] != 255U) {
                return true;
            }
        }
    }
    return false;
}

/* Plays by the rules of RFC 9649 alone, where a pixel without any alpha is black once something was laid over it. */
typedef struct strict {
    uint8_t *canvas;
    WebPDemuxer *demuxer;
    WebPIterator frame;
    uint32_t width, height;
} strict;

static void strict_open(strict *s, const film *f, const uint8_t *file, size_t size) {
    *s = (strict){.width = f->width, .height = f->height};
    s->canvas = calloc((size_t)f->width * f->height, 4);
    s->demuxer = WebPDemux(&(WebPData){.bytes = file, .size = size});
    CHECK(s->canvas != NULL && s->demuxer != NULL);
}

static void strict_close(strict *s) {
    WebPDemuxReleaseIterator(&s->frame);
    WebPDemuxDelete(s->demuxer);
    free(s->canvas);
}

static void strict_lay_over(uint8_t *under, const uint8_t *over) {
    const uint32_t over_part = over[3] * 255U;
    const uint32_t under_part = under[3] * (255U - over[3]);
    const uint32_t both = over_part + under_part;
    for (uint32_t k = 0; k < 3U; ++k) {
        under[k] = (uint8_t)((both == 0U) ? 0U : (over[k] * over_part + under[k] * under_part + both / 2U) / both);
    }
    under[3] = (uint8_t)((both + 127U) / 255U);
}

static uint8_t *strict_row(const strict *s, int y) {
    return s->canvas + ((size_t)(s->frame.y_offset + y) * s->width + (size_t)s->frame.x_offset) * 4U;
}

static void strict_next(strict *s) {
    WebPIterator *f = &s->frame;
    if (f->frame_num == 0) {
        CHECK(WebPDemuxGetFrame(s->demuxer, 1, f));
    } else {
        for (int y = 0; f->dispose_method == WEBP_MUX_DISPOSE_BACKGROUND && y < f->height; ++y) {
            memset(strict_row(s, y), 0, (size_t)f->width * 4U);
        }
        CHECK(WebPDemuxNextFrame(f));
    }
    int width = 0;
    int height = 0;
    uint8_t *p = WebPDecodeRGBA(f->fragment.bytes, f->fragment.size, &width, &height);
    CHECK(p != NULL && width == f->width && height == f->height);
    for (int i = 0; i < width * height; ++i) {
        uint8_t *to = strict_row(s, i / width) + (size_t)(i % width) * 4U;
        if (f->blend_method == WEBP_MUX_BLEND) {
            strict_lay_over(to, p + (size_t)i * 4U);
        } else {
            memcpy(to, p + (size_t)i * 4U, 4);
        }
    }
    WebPFree(p);
}

/* Compares what is shown with the pictures. Those that are alike may be one, or last for several frames. */
static uint32_t compare(const film *f, const uint8_t *file, size_t size) {
    WebPAnimDecoderOptions options;
    CHECK(WebPAnimDecoderOptionsInit(&options));
    options.color_mode = MODE_RGBA;
    WebPAnimDecoder *d = WebPAnimDecoderNew(&(WebPData){.bytes = file, .size = size}, &options);
    CHECK(d != NULL);
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK && info.can_read && info.is_animation);
    CHECK(info.loops == f->count && (info.has_alpha || !has_holes(f)));
    tabella_player *player = NULL;
    CHECK(tabella_player_open(file, size, NULL, TABELLA_RGBA, &player) == TABELLA_OK);
    const size_t bytes = (size_t)f->width * f->height * 4U;
    uint8_t *mine = malloc(bytes);
    CHECK(mine != NULL);
    strict by_rules;
    strict_open(&by_rules, f, file, size);
    uint32_t frames = 0;
    for (uint32_t i = 0; i < f->count;) {
        uint64_t left = f->milliseconds[i];
        uint32_t next = i + 1U;
        for (; next < f->count && memcmp(f->pictures[next], f->pictures[i], bytes) == 0; ++next) {
            left += f->milliseconds[next];
        }
        do {
            tabella_shown shown;
            uint8_t *theirs = NULL;
            int end = 0;
            CHECK(tabella_player_next(player, mine, (size_t)f->width * 4U, &shown) == TABELLA_OK && !shown.is_end);
            CHECK(WebPAnimDecoderGetNext(d, &theirs, &end) && shown.milliseconds <= left);
            CHECK(memcmp(mine, f->pictures[i], bytes) == 0 && memcmp(theirs, f->pictures[i], bytes) == 0);
            strict_next(&by_rules);
            CHECK(memcmp(by_rules.canvas, f->pictures[i], bytes) == 0);
            left -= shown.milliseconds;
            frames += 1U;
        } while (left != 0U);
        i = next;
    }
    CHECK(frames == info.frames && !WebPAnimDecoderHasMoreFrames(d));
    free(mine);
    strict_close(&by_rules);
    tabella_player_close(player);
    WebPAnimDecoderDelete(d);
    return frames;
}

/* A picture that is clear but for one pixel, behind an opaque one. No frame holds clear pixels, but they are shown. */
static void show_clear_rest(void) {
    enum {
        ALL = 8 * 8 * 4,
    };
    film f = {.width = 8, .height = 8, .count = 2, .milliseconds = {10, 10}};
    for (uint32_t i = 0; i < f.count; ++i) {
        f.pictures[i] = calloc(1, ALL);
        CHECK(f.pictures[i] != NULL);
    }
    for (uint32_t k = 0; k < ALL; ++k) {
        f.pictures[0][k] = (uint8_t)((k % 4U == 3U) ? 255U : k);
    }
    f.pictures[1][3] = 255;
    size_t size = 0;
    uint8_t *file = write_film(&f, 1, &size);
    CHECK(compare(&f, file, size) == 2U);
    tabella_free(file);
    free(f.pictures[0]);
    free(f.pictures[1]);
}

/* Colours that only a clear pixel has, beside pixels that change, and below a frame that only makes time pass. */
static void keep_hidden_colours(void) {
    enum {
        WIDTH = 5,
    };
    uint8_t first[WIDTH * 4];
    uint8_t second[WIDTH * 4];
    for (uint32_t x = 0; x < WIDTH; ++x) {
        put_colour(first + (size_t)x * 4U, (x == 2U ? 0U : 255U) << 24U | (x + 1U));
    }
    memcpy(second, first, sizeof second);
    second[0] = 155;
    second[(WIDTH - 1) * 4] = 170;
    film f = {.width = WIDTH, .height = 1, .count = 2, .milliseconds = {10, 10}, .pictures = {first, second}};
    size_t size = 0;
    uint8_t *file = write_film(&f, 1, &size);
    CHECK(compare(&f, file, size) == 2U);
    tabella_free(file);
    f = (film){.width = 1, .height = 1, .count = 1, .milliseconds = {40000000}, .pictures = {first + 8}};
    file = write_film(&f, 1, &size);
    CHECK(compare(&f, file, size) == 3U);
    tabella_free(file);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 1000;
    uint64_t sum = UINT64_C(0xCBF29CE484222325);
    uint32_t frames = 0;
    show_clear_rest();
    keep_hidden_colours();
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 11U;
        film f = {0};
        draw(&f);
        size_t size = 0;
        size_t other_size = 0;
        uint8_t *file = write_film(&f, 1, &size);
        uint8_t *other = write_film(&f, 4, &other_size);
        CHECK(size == other_size && memcmp(file, other, size) == 0);
        for (size_t i = 0; i < size; ++i) {
            sum = (sum ^ file[i]) * UINT64_C(0x100000001B3);
        }
        frames += compare(&f, file, size);
        tabella_free(file);
        tabella_free(other);
        for (uint32_t i = 0; i < f.count; ++i) {
            free(f.pictures[i]);
        }
    }
    printf("%u animations from %u with %u frames: all the same, sum %016" PRIx64 "\n", count, first, frames, sum);
    return 0;
}
