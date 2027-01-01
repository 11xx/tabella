/* extras first count: writes what stands beside the pixels, compares it with what libwebp finds, and reads what
 * libwebp's tools put into files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/mux.h>

#include "check.h"
#include "tabella.h"

enum {
    ROOM = 700,
    SIDE = 40,
};

static uint64_t state;

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

static size_t fill(uint8_t *part) {
    const size_t size = any(3) == 0U ? 0U : 1U + any(any(2) == 0U ? 8 : ROOM);
    for (size_t i = 0; i < size; ++i) {
        part[i] = (uint8_t)any(256);
    }
    return size;
}

/* Whether libwebp finds the same bytes in a chunk, or no chunk where there are none. */
static void compare_part(const WebPDemuxer *d, const char *name, const uint8_t *part, size_t size) {
    WebPChunkIterator k;
    const int is_there = WebPDemuxGetChunk(d, name, 1, &k);
    CHECK((is_there != 0) == (size != 0U));
    CHECK(size == 0U || (k.chunk.size == size && memcmp(k.chunk.bytes, part, size) == 0));
    WebPDemuxReleaseChunkIterator(&k);
}

static void compare(const tabella_extras *a, const tabella_extras *b) {
    CHECK(a->icc_size == b->icc_size && a->exif_size == b->exif_size && a->xmp_size == b->xmp_size);
    CHECK((b->icc == NULL) == (b->icc_size == 0U) && (b->icc_size == 0U || !memcmp(a->icc, b->icc, a->icc_size)));
    CHECK((b->exif == NULL) == (b->exif_size == 0U) && (b->exif_size == 0U || !memcmp(a->exif, b->exif, a->exif_size)));
    CHECK((b->xmp == NULL) == (b->xmp_size == 0U) && (b->xmp_size == 0U || !memcmp(a->xmp, b->xmp, a->xmp_size)));
}

static void read_back(const uint8_t *file, size_t size, const tabella_extras *wanted) {
    tabella_extras *back = NULL;
    CHECK(tabella_read_extras(file, size, NULL, &back) == TABELLA_OK);
    compare(wanted, back);
    tabella_free(back);
    tabella_info info;
    CHECK(tabella_read_info(file, size, &info) == TABELLA_OK && info.has_profile == (wanted->icc_size != 0U));
}

/* A file that ends early has some parts whole, and lacks the others. */
static void read_cut(const uint8_t *file, size_t size, const tabella_extras *wanted) {
    const size_t length = any((uint32_t)size);
    uint8_t *exact = malloc(length + 1U);
    CHECK(exact != NULL);
    memcpy(exact + 1, file, length);
    tabella_extras *back = NULL;
    const tabella_status status = tabella_read_extras(exact + 1, length, NULL, &back);
    CHECK(status == TABELLA_OK || status == TABELLA_CUT_OFF);
    if (status == TABELLA_OK) {
        tabella_extras left = *wanted;
        left.exif_size = (back->exif_size != 0U) ? left.exif_size : 0U;
        left.xmp_size = (back->xmp_size != 0U) ? left.xmp_size : 0U;
        compare(&left, back);
    }
    tabella_free(back);
    free(exact);
}

/* Lets libwebp put the parts into a file without any. */
static void read_theirs(const uint8_t *file, size_t size, const tabella_extras *extras) {
    WebPMux *mux = WebPMuxCreate(&(WebPData){.bytes = file, .size = size}, 1);
    CHECK(mux != NULL);
    const WebPData parts[3] = {
        {extras->icc, extras->icc_size}, {extras->exif, extras->exif_size}, {extras->xmp, extras->xmp_size}};
    static const char *const names[3] = {"ICCP", "EXIF", "XMP "};
    for (int i = 0; i < 3; ++i) {
        CHECK(parts[i].size == 0U || WebPMuxSetChunk(mux, names[i], &parts[i], 1) == WEBP_MUX_OK);
    }
    WebPData made;
    CHECK(WebPMuxAssemble(mux, &made) == WEBP_MUX_OK);
    read_back(made.bytes, made.size, extras);
    WebPDataClear(&made);
    WebPMuxDelete(mux);
}

/* The notes of a file that were moved before its header are still found, and the pixels are the same. */
static void read_moved(const uint8_t *file, size_t size, const tabella_extras *right, const uint8_t *pixels,
                       uint32_t width) {
    const size_t notes = (right->exif_size != 0U ? 8U + right->exif_size + (right->exif_size & 1U) : 0U) +
                         (right->xmp_size != 0U ? 8U + right->xmp_size + (right->xmp_size & 1U) : 0U);
    enum {
        START = 12, /* of the chunks */
    };
    uint8_t *moved = malloc(size);
    CHECK(moved != NULL);
    memcpy(moved, file, START);
    memcpy(moved + START, file + size - notes, notes);
    memcpy(moved + START + notes, file + START, size - notes - START);
    read_back(moved, size, right);
    uint8_t *back = NULL;
    tabella_info info;
    CHECK(tabella_read_new(moved, size, NULL, TABELLA_RGBA, &back, &info) == TABELLA_OK);
    CHECK(info.width == width && memcmp(back, pixels, (size_t)width * info.height * 4U) == 0);
    tabella_free(back);
    free(moved);
}

static void check_one(void) {
    static uint8_t pixels[SIDE * SIDE * 4];
    static uint8_t parts[3][ROOM + 8];
    const uint32_t width = 1U + any(SIDE);
    const uint32_t height = 1U + any(SIDE);
    const uint32_t opaque = any(2);
    for (size_t i = 0; i < sizeof pixels; ++i) {
        pixels[i] = (i % 4U == 3U && opaque != 0U) ? 255 : (uint8_t)any(4);
    }
    const tabella_picture picture = {
        .pixels = pixels, .stride = (size_t)width * 4U, .width = width, .height = height, .layout = TABELLA_RGBA};
    const tabella_extras extras = {
        .icc = parts[0],
        .icc_size = fill(parts[0]),
        .exif = parts[1],
        .exif_size = fill(parts[1]),
        .xmp = parts[2],
        .xmp_size = fill(parts[2]),
    };
    const tabella_options options = {.extras = &extras};
    uint8_t *plain = NULL;
    uint8_t *file = NULL;
    size_t plain_size = 0;
    size_t size = 0;
    CHECK(tabella_write(&picture, NULL, &plain, &plain_size) == TABELLA_OK);
    CHECK(tabella_write(&picture, &options, &file, &size) == TABELLA_OK);
    if (extras.icc_size + extras.exif_size + extras.xmp_size == 0U) {
        CHECK(size == plain_size && memcmp(file, plain, size) == 0);
    }
    WebPDemuxer *d = WebPDemux(&(WebPData){.bytes = file, .size = size});
    CHECK(d != NULL);
    compare_part(d, "ICCP", extras.icc, extras.icc_size);
    compare_part(d, "EXIF", extras.exif, extras.exif_size);
    compare_part(d, "XMP ", extras.xmp, extras.xmp_size);
    WebPDemuxDelete(d);
    int w = 0;
    int h = 0;
    uint8_t *back = WebPDecodeRGBA(file, size, &w, &h);
    CHECK(back != NULL && memcmp(back, pixels, (size_t)width * height * 4U) == 0);
    WebPFree(back);
    WebPBitstreamFeatures simple;
    WebPBitstreamFeatures extended;
    CHECK(WebPGetFeatures(plain, plain_size, &simple) == VP8_STATUS_OK);
    CHECK(WebPGetFeatures(file, size, &extended) == VP8_STATUS_OK && simple.has_alpha == extended.has_alpha);
    read_back(file, size, &extras);
    read_cut(file, size, &extras);
    read_moved(file, size, &extras, pixels, width);
    read_theirs(plain, plain_size, &extras);
    tabella_extras *none = NULL;
    const tabella_options tight = {.memory = sizeof(tabella_extras)};
    const tabella_status status = tabella_read_extras(file, size, &tight, &none);
    CHECK(status == (size == plain_size ? TABELLA_OK : TABELLA_TOO_LARGE));
    tabella_free(none);
    tabella_free(file);
    tabella_free(plain);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 1000;
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 5U;
        check_one();
    }
    printf("%u files from %u: kept all that stands beside the pixels\n", count, first);
    return 0;
}
