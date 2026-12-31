/* random first count [folder]: writes random pictures, and reads them back with libwebp and with this library, which
 * also reads what libwebp writes of them. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include "tabella.h"

static uint64_t state;
static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

static void draw(uint8_t *p, uint32_t w, uint32_t h, uint32_t n) {
    uint32_t kind = any(7);
    uint32_t colours = 1U + any(any(2) != 0U ? 20 : 400);
    uint8_t (*set)[4] = malloc(sizeof *set * colours);
    for (uint32_t c = 0; c < colours; ++c) {
        for (uint32_t k = 0; k < 4U; ++k) {
            set[c][k] = (uint8_t)any(256);
        }
        if (any(3) != 0U) {
            set[c][3] = 255;
        }
    }
    uint32_t cell = 1U + any(12);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t *q = p + ((size_t)y * w + x) * n;
            const uint8_t *c = set[any(colours)];
            uint8_t made[4] = {c[0], c[1], c[2], c[3]};
            switch (kind) {
            case 0:
                break;
            case 1:
                memcpy(made, set[(x / cell + y / cell * 7U) % colours], 4);
                break;
            case 2:
                memcpy(made, set[any(20) == 0U ? any(colours) : 0U], 4);
                break;
            case 3: /* slopes with a little noise */
                made[0] = (uint8_t)(x * 2U + any(3));
                made[1] = (uint8_t)(x + y + any(3));
                made[2] = (uint8_t)(y * 3U + any(3));
                break;
            case 4: /* half slopes, half cells */
                if (x > w / 2U) {
                    made[0] = (uint8_t)(x + any(4));
                    made[1] = (uint8_t)(y + any(4));
                    made[2] = (uint8_t)(x + y);
                } else {
                    memcpy(made, set[(x / cell) % colours], 4);
                }
                break;
            case 5: /* repeats from further up */
                if (y > cell && any(50) != 0U) {
                    memcpy(made, q - (size_t)cell * w * n, n);
                }
                break;
            default:
                memcpy(made, set[(x % 9U * (y % 11U)) % colours], 4);
                break;
            }
            memcpy(q, made, n);
        }
    }
    free(set);
}

/* Whether this library reads the same pixels as libwebp, in a layout and a stride of its choice. */
static int reads_same(const uint8_t *file, size_t size) {
    int w = 0;
    int h = 0;
    uint8_t *theirs = WebPDecodeRGBA(file, size, &w, &h);
    if (theirs == NULL) {
        return 0;
    }
    tabella_layout layout = (tabella_layout)any(6);
    uint32_t bytes = layout == TABELLA_RGB || layout == TABELLA_BGR ? 3U : 4U;
    int is_blue_first = layout >= TABELLA_BGRA;
    int has_alpha = layout == TABELLA_RGBA || layout == TABELLA_BGRA;
    size_t stride = (size_t)w * bytes + (any(2) != 0U ? 0U : any(9));
    uint8_t *mine = malloc(stride * (size_t)(h - 1) + (size_t)w * bytes);
    int same = tabella_read(file, size, NULL, layout, mine, stride) == TABELLA_OK;
    for (int y = 0; same && y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t *a = theirs + ((size_t)y * (size_t)w + (size_t)x) * 4U;
            const uint8_t *b = mine + (size_t)y * stride + (size_t)x * bytes;
            same = same && a[0] == b[is_blue_first ? 2 : 0] && a[1] == b[1] && a[2] == b[is_blue_first ? 0 : 2] &&
                   (bytes == 3U || b[3] == (has_alpha ? a[3] : 255));
        }
    }
    free(mine);
    WebPFree(theirs);
    return same;
}

/*
 * Writes the same pixels from another layout, in rows with something else between them. Nothing behind the last pixel
 * may be touched, and a byte that is no alpha says nothing.
 */
static int writes_same(const uint8_t *p, uint32_t w, uint32_t h, uint32_t n, const uint8_t *file, size_t size) {
    static const tabella_layout with_alpha[] = {TABELLA_RGBA, TABELLA_BGRA};
    static const tabella_layout without[] = {TABELLA_RGB, TABELLA_RGBX, TABELLA_BGRX, TABELLA_BGR};
    const tabella_layout layout = (n == 4U) ? with_alpha[any(2)] : without[any(4)];
    const uint32_t bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    const uint32_t red_at = (layout >= TABELLA_BGRA) ? 2U : 0U;
    const size_t row = (size_t)w * bytes;
    const size_t stride = row + any(40);
    uint8_t *turned = malloc(stride * (h - 1U) + row);
    for (size_t i = 0; i < stride * (h - 1U) + row; ++i) {
        turned[i] = (uint8_t)(i * 7U);
    }
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        uint8_t *to = turned + i / w * stride + i % w * bytes;
        to[red_at] = p[i * n];
        to[1] = p[i * n + 1U];
        to[2U - red_at] = p[i * n + 2U];
        if (n == 4U) {
            to[3] = p[i * n + 3U];
        }
    }
    const tabella_picture picture = {.pixels = turned, .stride = stride, .width = w, .height = h, .layout = layout};
    uint8_t *other = NULL;
    size_t other_size = 0;
    const int same = tabella_write(&picture, NULL, &other, &other_size) == TABELLA_OK && other_size == size &&
                     memcmp(other, file, size) == 0;
    tabella_free(other);
    free(turned);
    return same;
}

static uint8_t *write_theirs(const uint8_t *p, uint32_t w, uint32_t h, uint32_t n, size_t *size) {
    WebPConfig c;
    WebPPicture a;
    WebPMemoryWriter to;
    WebPConfigInit(&c);
    WebPConfigLosslessPreset(&c, (int)any(10));
    c.exact = 1;
    WebPPictureInit(&a);
    a.use_argb = 1;
    a.width = (int)w;
    a.height = (int)h;
    WebPMemoryWriterInit(&to);
    a.writer = WebPMemoryWrite;
    a.custom_ptr = &to;
    (n == 4U ? WebPPictureImportRGBA : WebPPictureImportRGB)(&a, p, (int)(w * n));
    WebPEncode(&c, &a);
    WebPPictureFree(&a);
    *size = to.size;
    return to.mem;
}

/* Sums up all files, so that builds can be compared by what they print. */
static uint64_t sum_up(uint64_t sum, const uint8_t *file, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        sum = (sum ^ file[i]) * UINT64_C(0x100000001B3);
    }
    return sum;
}

int main(int argc, char **argv) {
    uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 1000;
    uint64_t sum = UINT64_C(0xCBF29CE484222325);
    for (uint32_t s = first; s < first + count; ++s) {
        state = s * UINT64_C(0x9E3779B97F4A7C15) + 1U;
        any(2);
        uint32_t most = any(40) == 0U ? 3000 : any(8) == 0U ? 700 : any(2) != 0U ? 90 : 12;
        uint32_t w = 1U + any(most);
        uint32_t h = 1U + any(most);
        if (any(300) == 0U) {
            w = 16383;
            h = 1U + any(9);
        } else if (any(300) == 0U) {
            h = 16383;
            w = 1U + any(9);
        }
        uint32_t n = 3U + any(2);
        size_t bytes = (size_t)w * h * n;
        uint8_t *p = malloc(bytes);
        draw(p, w, h, n);
        size_t size = 0;
        tabella_picture picture = {.pixels = p, .stride = (size_t)w * n, .width = w, .height = h};
        picture.layout = n == 4U ? TABELLA_RGBA : TABELLA_RGB;
        uint8_t *file = NULL;
        uint8_t *other = NULL;
        size_t other_size = 0;
        tabella_write(&picture, &(tabella_options){.threads = 1}, &file, &size);
        tabella_write(&picture, &(tabella_options){.threads = 2U + any(7)}, &other, &other_size);
        if (size != other_size || memcmp(file, other, size) != 0) {
            printf("picture %u: %ux%ux%u: depends on threads\n", s, w, h, n);
            return 1;
        }
        tabella_free(other);
        sum = sum_up(sum, file, size);
        int rw = 0;
        int rh = 0;
        uint8_t *back = n == 4U ? WebPDecodeRGBA(file, size, &rw, &rh) : WebPDecodeRGB(file, size, &rw, &rh);
        if (back == NULL || (uint32_t)rw != w || (uint32_t)rh != h || memcmp(back, p, bytes) != 0) {
            printf("picture %u: %ux%ux%u %s\n", s, w, h, n, back == NULL ? "unreadable" : "wrong");
            return 1;
        }
        if (!writes_same(p, w, h, n, file, size)) {
            printf("picture %u: %ux%ux%u: depends on the layout\n", s, w, h, n);
            return 1;
        }
        size_t their_size = 0;
        uint8_t *theirs = write_theirs(p, w, h, n, &their_size);
        if (!reads_same(file, size) || !reads_same(theirs, their_size)) {
            printf("picture %u: %ux%ux%u: read wrongly\n", s, w, h, n);
            return 1;
        }
        WebPFree(theirs);
        if (argc > 3) {
            char path[4096];
            snprintf(path, sizeof path, "%s/%u.webp", argv[3], s);
            FILE *f = fopen(path, "wb");
            fwrite(file, 1, size, f);
            fclose(f);
            snprintf(path, sizeof path, "%s/%u.%s", argv[3], s, n == 4U ? "rgba" : "rgb24");
            f = fopen(path, "wb");
            fwrite(p, 1, bytes, f);
            fclose(f);
        }
        WebPFree(back);
        free(file);
        free(p);
    }
    printf("%u pictures from %u: all the same, sum %016" PRIx64 "\n", count, first, sum);
    return 0;
}
