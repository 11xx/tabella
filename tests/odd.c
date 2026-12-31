/* odd first count [folder]: reads random files that no encoder makes, and the same after a bit was turned or their end was
 * lost, as libwebp does and within a limit of memory. With a folder, the files are kept there. Built with malloc and its
 * like wrapped by the linker. */
#include <pthread.h>
#include <stdio.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include "any_stream.h"

/* The memory that is lent now, and the most that ever was. */
static struct {
    const void *at;
    size_t size;
} pieces[256];
static size_t taken;
static size_t most_taken;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void *__real_malloc(size_t size);
void __real_free(void *p);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *old, size_t size);
void __wrap_free(void *p);

/* Notes down a new piece, or takes one off the list and returns its size. */
static size_t note(const void *p, size_t size) {
    pthread_mutex_lock(&lock);
    uint32_t i = 0;
    while (i < 256U && pieces[i].at != ((size != 0U) ? NULL : p)) {
        i += 1U;
    }
    CHECK(i < 256U);
    const size_t was = pieces[i].size;
    pieces[i].at = (size != 0U) ? p : NULL;
    pieces[i].size = size;
    taken = taken + size - was;
    most_taken = (taken > most_taken) ? taken : most_taken;
    pthread_mutex_unlock(&lock);
    return was;
}

void *__wrap_malloc(size_t size) {
    void *p = __real_malloc(size);
    CHECK(p != NULL && size != 0U);
    (void)note(p, size);
    return p;
}

void *__wrap_calloc(size_t count, size_t size) {
    return memset(__wrap_malloc(count * size), 0, count * size);
}

void __wrap_free(void *p) {
    if (p != NULL) {
        (void)note(p, 0);
        __real_free(p);
    }
}

/* The old memory and the new one are both there for a while. */
void *__wrap_realloc(void *old, size_t size) {
    void *p = __wrap_malloc(size);
    if (old != NULL) {
        const size_t was = note(old, 0);
        (void)note(old, was);
        memcpy(p, old, (was < size) ? was : size);
        __wrap_free(old);
    }
    return p;
}

/* Reads in some layout, with nothing behind the memory that may be touched, and compares with the right pixels. */
static tabella_status read_any(const uint8_t *file, size_t size, const tabella_info *info, const uint8_t *right,
                               size_t memory) {
    const tabella_layout layout = (tabella_layout)any(6);
    const bool is_blue_first = layout >= TABELLA_BGRA;
    const bool is_opaque = layout != TABELLA_RGBA && layout != TABELLA_BGRA;
    const uint32_t bytes = (layout == TABELLA_RGB || layout == TABELLA_BGR) ? 3U : 4U;
    const size_t row = (size_t)info->width * bytes;
    const size_t stride = row + any(2) * any(20);
    uint8_t *pixels = malloc(stride * (info->height - 1U) + row);
    const size_t before = taken;
    most_taken = before;
    const tabella_options options = {.threads = any(4), .memory = memory};
    const tabella_status status = tabella_read(file, size, &options, layout, pixels, stride);
    CHECK(taken == before);
    CHECK(memory == 0U || most_taken - before <= memory);
    for (size_t i = 0; status == TABELLA_OK && right != NULL && i < (size_t)info->width * info->height; ++i) {
        const uint8_t *a = right + i * 4U;
        const uint8_t *p = pixels + i / info->width * stride + i % info->width * bytes;
        CHECK(a[0] == p[is_blue_first ? 2 : 0] && a[1] == p[1] && a[2] == p[is_blue_first ? 0 : 2]);
        CHECK(bytes == 3U || p[3] == (is_opaque ? 255U : a[3]));
    }
    free(pixels);
    return status;
}

/* Returns whether a file can be read. libwebp also takes one whose last pixel needs bits that are not there. */
static bool compare(const uint8_t *file, size_t size) {
    uint8_t *exact = malloc(size);
    memcpy(exact, file, size);
    int width = 0;
    int height = 0;
    uint8_t *right = WebPDecodeRGBA(exact, size, &width, &height);
    tabella_info info;
    bool is_fine = tabella_read_info(exact, size, &info) == TABELLA_OK;
    CHECK(is_fine || right == NULL);
    CHECK(right == NULL || ((int)info.width == width && (int)info.height == height));
    if (is_fine && (uint64_t)info.width * info.height < 1U << 25U) {
        is_fine = read_any(exact, size, &info, right, 0) == TABELLA_OK;
        CHECK(!is_fine || right != NULL);
        const tabella_status status = read_any(exact, size, &info, right, 1U + any(1U << (8U + any(14))));
        CHECK(status == TABELLA_TOO_LARGE || (status == TABELLA_OK) == is_fine);
    }
    WebPFree(right);
    free(exact);
    return is_fine;
}

static uint32_t any_side(void) {
    const uint32_t kind = any(20);
    return (kind < 2U) ? 1U : (kind < 12U) ? 1U + any(40) : (kind < 19U) ? 1U + any(300) : 1U + any(2000);
}

static void keep(const char *folder, uint32_t n, const uint8_t *file, size_t size) {
    char name[4096];
    (void)snprintf(name, sizeof name, "%s/%u.webp", folder, n);
    FILE *f = fopen(name, "wb");
    CHECK(f != NULL && fwrite(file, 1, size, f) == size && fclose(f) == 0);
}

/* A lossy picture with coded alpha is read with one thread or with many, or needs more memory than the limit with both. */
static void read_lossy(uint32_t width, uint32_t height) {
    WebPConfig config;
    WebPPicture picture;
    WebPMemoryWriter to;
    uint8_t *p = malloc((size_t)width * height * 4U);
    for (uint32_t i = 0; i < width * height * 4U; ++i) {
        p[i] = (uint8_t)((i % 4U != 3U) ? i / 64U : any(2) * any(256));
    }
    CHECK(WebPConfigInit(&config) && WebPPictureInit(&picture));
    config.method = 0;
    config.partitions = 3;
    picture.width = (int)width;
    picture.height = (int)height;
    WebPMemoryWriterInit(&to);
    picture.writer = WebPMemoryWrite;
    picture.custom_ptr = &to;
    CHECK(WebPPictureImportRGBA(&picture, p, (int)(width * 4U)) && WebPEncode(&config, &picture));
    WebPPictureFree(&picture);
    const size_t step = (size_t)width * 16U;
    bool was_read = false;
    for (size_t memory = 1000; !was_read || memory < (size_t)width * height + 80U * step;) {
        tabella_status status[2];
        for (uint32_t many = 0; many < 2U; ++many) {
            const tabella_options options = {.threads = many * 7U + 1U, .memory = memory};
            const size_t before = taken;
            most_taken = before;
            status[many] = tabella_read(to.mem, to.size, &options, TABELLA_RGBA, p, (size_t)width * 4U);
            CHECK(taken == before && (many != 0U || most_taken - before <= memory));
        }
        CHECK(status[0] == status[1] && (status[0] == TABELLA_OK || status[0] == TABELLA_TOO_LARGE));
        CHECK(!was_read || status[0] == TABELLA_OK);
        was_read = status[0] == TABELLA_OK;
        memory += (memory < step) ? 100U : step;
    }
    WebPMemoryWriterClear(&to);
    free(p);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 2000;
    uint32_t read = 0;
    state = 1;
    read_lossy(1000, 800);
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 5U;
        bits b = {0};
        const uint32_t kind = any(200);
        const uint32_t width = (kind == 0U) ? 16384U : (kind == 1U) ? 1U + any(300) : any_side();
        const uint32_t height = (kind == 1U) ? 16384U : (kind == 0U) ? 1U + any(300) : any_side();
        const size_t size = put_file(&b, width, height);
        if (argc > 3) {
            keep(argv[3], n, b.bytes, size);
        }
        CHECK(compare(b.bytes, size));
        for (uint32_t bad = 0; bad < 4U; ++bad) {
            const size_t end = (any(5) == 0U && size > 80U) ? 80U : size;
            const size_t at = 20U + any((uint32_t)end - 20U);
            const uint8_t was = b.bytes[at];
            b.bytes[at] ^= (uint8_t)(1U << any(8));
            const bool is_cut = any(4) == 0U && at + 1U < size; /* the last byte may only fill up an odd number */
            read += compare(b.bytes, is_cut ? at : size);
            b.bytes[at] = was;
        }
        free(b.bytes);
    }
    printf("%u odd files from %u: read as libwebp does, as were %u of %u broken ones\n", count, first, read,
           count * 4U);
    return 0;
}
