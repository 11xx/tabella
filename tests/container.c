/* container first count: lays out files from random chunks, sound and broken, and finds their parts as libwebp's own
 * demuxer does. Where the two may differ is checked by hand. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/demux.h>

#include "check.h"
#include "container.h"

enum {
    ROOM = 4096,
};

static uint64_t state;

static uint32_t any(uint32_t below) {
    state = state * UINT64_C(6364136223846793005) + 1442695040888963407U;
    return (uint32_t)((state >> 33U) % below);
}

typedef struct layout {
    uint8_t bytes[ROOM];
    size_t size;
    bool is_contradicted; /* a frame has another size than its picture */
} layout;

static void add_number(layout *l, uint32_t number, uint32_t bytes) {
    for (uint32_t i = 0; i < bytes; ++i) {
        l->bytes[l->size++] = (uint8_t)((i < 4U) ? number >> (8U * i) : 0U);
    }
}

static size_t begin_chunk(layout *l, const char *name) {
    memcpy(l->bytes + l->size, name, 4);
    l->size += 8U;
    return l->size;
}

/* Fills in the size of a chunk and the byte that makes it even. */
static void end_chunk(layout *l, size_t start) {
    const size_t end = l->size;
    l->size = start - 4U;
    add_number(l, (uint32_t)(end - start), 4);
    l->size = end;
    if (((end - start) & 1U) != 0U) {
        l->bytes[l->size++] = 0;
    }
}

static void add_plain(layout *l, const char *name, uint32_t bytes) {
    const size_t start = begin_chunk(l, name);
    for (uint32_t i = 0; i < bytes; ++i) {
        l->bytes[l->size++] = (uint8_t)any(256);
    }
    end_chunk(l, start);
}

/* Both write the headers of a picture, and some bytes in place of pixels. */
static void add_lossy(layout *l, uint32_t width, uint32_t height) {
    const size_t start = begin_chunk(l, "VP8 ");
    const uint32_t part = 3;
    add_number(l, 0x10U | part << 5U, 3); /* a key frame that is shown, and the size of its first part */
    add_number(l, 0x2A019DU, 3);
    add_number(l, width, 2);
    add_number(l, height, 2);
    add_number(l, 0, 3U + any(9));
    end_chunk(l, start);
}

static void add_lossless(layout *l, uint32_t width, uint32_t height) {
    const size_t start = begin_chunk(l, "VP8L");
    l->bytes[l->size++] = 0x2F;
    add_number(l, (width - 1U) | (height - 1U) << 14U | any(2) << 28U, 4);
    add_number(l, 0, 2U + any(9));
    end_chunk(l, start);
}

static void add_pixels(layout *l, uint32_t width, uint32_t height) {
    if (any(3) != 0U) {
        add_lossless(l, width, height);
        return;
    }
    if (any(2) == 0U) {
        add_plain(l, "ALPH", 1U + any(9));
    }
    add_lossy(l, width, height);
}

static void add_canvas(layout *l, uint32_t bits, uint32_t width, uint32_t height) {
    const size_t start = begin_chunk(l, "VP8X");
    add_number(l, bits, 4);
    add_number(l, width - 1U, 3);
    add_number(l, height - 1U, 3);
    end_chunk(l, start);
}

/* Begins a frame whose place is given in steps of two pixels. */
static size_t begin_frame(layout *l, uint32_t left, uint32_t top, uint32_t width, uint32_t height) {
    const size_t start = begin_chunk(l, "ANMF");
    add_number(l, left, 3);
    add_number(l, top, 3);
    add_number(l, width - 1U, 3);
    add_number(l, height - 1U, 3);
    add_number(l, any(1U << 24U), 3);
    add_number(l, any(4), 1);
    return start;
}

static void add_frame(layout *l, uint32_t width, uint32_t height) {
    const uint32_t left = any(width) / 2U;
    const uint32_t top = any(height) / 2U;
    uint32_t across = 1U + any(width - left * 2U);
    const uint32_t down = 1U + any(height - top * 2U);
    const size_t start = begin_frame(l, left, top, across, down);
    if (any(40) == 0U) {
        across += 1U;
        l->is_contradicted = true;
    }
    add_pixels(l, across, down);
    if (any(5) == 0U) {
        add_plain(l, "what", any(7));
    }
    end_chunk(l, start);
}

static void begin_file(layout *l) {
    l->size = 0;
    l->is_contradicted = false;
    (void)begin_chunk(l, "RIFF");
    memcpy(l->bytes + l->size, "WEBP", 4);
    l->size += 4U;
}

static void end_file(layout *l) {
    const size_t size = l->size;
    l->size = 4;
    add_number(l, (uint32_t)size - 8U, 4);
    l->size = size;
}

static void lay_out(layout *l) {
    const uint32_t width = 1U + any(300);
    const uint32_t height = 1U + any(300);
    begin_file(l);
    if (any(8) == 0U) {
        add_pixels(l, width, height);
        end_file(l);
        return;
    }
    const uint32_t bits = any(64) & ~1U;
    const bool is_animation = (bits & 2U) != 0U;
    add_canvas(l, bits, width + (any(40) == 0U ? 1U : 0U), height);
    if (any(3) == 0U) {
        add_plain(l, "none", any(9));
    }
    if ((bits & 0x20U) != 0U) {
        add_plain(l, "ICCP", 1U + any(20));
    }
    if (is_animation && any(30) != 0U) {
        add_plain(l, "ANIM", 6);
    }
    if (!is_animation) {
        add_pixels(l, width, height);
    }
    for (uint32_t n = is_animation ? any(5) : 0U; n > 0U; --n) {
        add_frame(l, width, height);
        if (any(6) == 0U) {
            add_plain(l, "some", any(9));
        }
    }
    if ((bits & 8U) != 0U) {
        add_plain(l, "EXIF", 1U + any(20));
    }
    if ((bits & 4U) != 0U) {
        add_plain(l, "XMP ", 1U + any(20));
    }
    end_file(l);
}

/* Compares where a picture is, and what its header says. */
static void compare_coded(const tab_coded *mine, const WebPIterator *theirs) {
    const uint8_t *start = (mine->alpha.at != NULL) ? mine->alpha.at : mine->pixels.at;
    CHECK(mine->is_whole && start == theirs->fragment.bytes + 8);
    CHECK(mine->pixels.at + mine->pixels.size + (mine->pixels.size & 1U) ==
          theirs->fragment.bytes + theirs->fragment.size);
    CHECK((int)mine->width == theirs->width && (int)mine->height == theirs->height);
    CHECK(mine->has_alpha == (theirs->has_alpha != 0));
}

static void compare(const layout *l, const WebPDemuxer *d) {
    tab_container c;
    CHECK(tab_container_open(l->bytes, l->size, &c) == TABELLA_OK);
    CHECK(c.width == WebPDemuxGetI(d, WEBP_FF_CANVAS_WIDTH) && c.height == WebPDemuxGetI(d, WEBP_FF_CANVAS_HEIGHT));
    WebPIterator f;
    CHECK(WebPDemuxGetFrame(d, 1, &f));
    if (c.is_animation) {
        CHECK(c.loops == WebPDemuxGetI(d, WEBP_FF_LOOP_COUNT));
        CHECK(c.background == WebPDemuxGetI(d, WEBP_FF_BACKGROUND_COLOR));
        int has_more = 1;
        for (tab_frame m; tab_container_next(&c, &m) == TABELLA_OK && m.coded.pixels.at != NULL;) {
            CHECK(has_more != 0);
            compare_coded(&m.coded, &f);
            CHECK((int)m.left == f.x_offset && (int)m.top == f.y_offset && (int)m.milliseconds == f.duration);
            CHECK(m.is_blended == (f.blend_method == WEBP_MUX_BLEND));
            CHECK(m.is_cleared == (f.dispose_method == WEBP_MUX_DISPOSE_BACKGROUND));
            has_more = WebPDemuxNextFrame(&f);
        }
        CHECK(has_more == 0);
    } else {
        /* A picture's alpha that its file does not announce is kept by libwebp's decoder, but not by its demuxer. */
        if ((c.announced & 0x10U) == 0U) {
            c.still.alpha.at = NULL;
            c.still.has_alpha = c.still.has_alpha && !c.still.is_lossy;
        }
        compare_coded(&c.still, &f);
    }
    WebPDemuxReleaseIterator(&f);
    WebPChunkIterator k;
    CHECK((WebPDemuxGetChunk(d, "ICCP", 1, &k) != 0) == (c.profile.at != NULL));
    CHECK(c.profile.at == NULL || (k.chunk.bytes == c.profile.at && k.chunk.size == c.profile.size));
    WebPDemuxReleaseChunkIterator(&k);
}

/* Whether all parts of a file are found. */
static tabella_status walk(const uint8_t *file, size_t size) {
    uint8_t *exact = malloc(size + 1U);
    CHECK(exact != NULL);
    memcpy(exact + 1, file, size); /* nothing behind it may be touched */
    tab_container c;
    tabella_status status = tab_container_open(exact + 1, size, &c);
    if (status == TABELLA_OK && c.is_animation) {
        tab_frame f;
        do {
            status = tab_container_next(&c, &f);
        } while (status == TABELLA_OK && f.coded.pixels.at != NULL);
    }
    free(exact);
    return status;
}

/* What comes of an animation of 5 by 6 pixels whose only frame says that it has some width, and holds some chunks. */
static tabella_status walk_frame(uint32_t width, const char *const *parts, uint32_t count) {
    static layout l;
    begin_file(&l);
    add_canvas(&l, 2, 5, 6);
    add_plain(&l, "ANIM", 6);
    const size_t start = begin_frame(&l, 0, 0, width, 6);
    for (uint32_t i = 0; i < count; ++i) {
        if (strcmp(parts[i], "VP8L") == 0) {
            add_lossless(&l, 5, 6);
        } else if (strcmp(parts[i], "VP8 ") == 0) {
            add_lossy(&l, 5, 6);
        } else {
            add_plain(&l, parts[i], 3);
        }
    }
    end_chunk(&l, start);
    end_file(&l);
    return walk(l.bytes, l.size);
}

/* A frame has the size that it says, one picture, and at most one alpha, which comes first. */
static void check_frames(void) {
    static const struct {
        const char *parts[4];
        uint32_t count;
        uint32_t width;
        tabella_status status;
    } cases[] = {
        {{"VP8L"}, 1, 5, TABELLA_OK},
        {{"ALPH", "VP8 "}, 2, 5, TABELLA_OK},
        {{"some", "ALPH", "more", "VP8 "}, 4, 5, TABELLA_OK},
        {{"VP8L", "some", "more"}, 3, 5, TABELLA_OK},
        {{"ALPH", "VP8L"}, 2, 5, TABELLA_OK}, /* of no use, but allowed */
        {{"VP8L"}, 1, 4, TABELLA_DAMAGED},
        {{"VP8L"}, 1, 6, TABELLA_DAMAGED},
        {{NULL}, 0, 5, TABELLA_DAMAGED},
        {{"some"}, 1, 5, TABELLA_DAMAGED},
        {{"ALPH"}, 1, 5, TABELLA_DAMAGED},
        {{"VP8L", "VP8L"}, 2, 5, TABELLA_DAMAGED},
        {{"VP8 ", "some", "VP8L"}, 3, 5, TABELLA_DAMAGED},
        {{"ALPH", "ALPH", "VP8 "}, 3, 5, TABELLA_DAMAGED},
        {{"VP8 ", "ALPH"}, 2, 5, TABELLA_DAMAGED},
    };
    for (uint32_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        CHECK(walk_frame(cases[i].width, cases[i].parts, cases[i].count) == cases[i].status);
    }
}

/* Notes and unknown chunks may stand anywhere, and so before the header of an extended file. */
static void check_early_chunks(void) {
    static layout l;
    tab_container c;
    tab_bytes exif;
    tab_bytes xmp;
    begin_file(&l);
    add_plain(&l, "XMP ", 7);
    add_plain(&l, "some", 3);
    add_canvas(&l, 4, 5, 6);
    add_lossless(&l, 5, 6);
    end_file(&l);
    CHECK(tab_container_open(l.bytes, l.size, &c) == TABELLA_OK && c.still.pixels.at != NULL);
    tab_container_find_notes(&c, &exif, &xmp);
    CHECK(exif.at == NULL && xmp.at == l.bytes + 20 && xmp.size == 7U);
    begin_file(&l);
    add_plain(&l, "some", 3);
    const size_t head = l.size;
    add_canvas(&l, 2, 5, 6);
    add_plain(&l, "ANIM", 6);
    const size_t start = begin_frame(&l, 0, 0, 5, 6);
    add_lossless(&l, 5, 6);
    end_chunk(&l, start);
    end_file(&l);
    CHECK(tab_container_open(l.bytes, l.size, &c) == TABELLA_OK && c.is_animation);
    tab_frame f;
    CHECK(tab_container_next(&c, &f) == TABELLA_OK && f.coded.width == 5U);
    for (size_t cut = 0; cut < l.size; ++cut) {
        const tabella_status status = walk(l.bytes, cut);
        CHECK(status == TABELLA_CUT_OFF || (status == TABELLA_OK && cut > head));
    }
}

static void check_by_hand(void) {
    static layout l;
    begin_file(&l);
    add_plain(&l, "odd ", 3); /* before the pixels, in a file that does not say that it is extended */
    add_pixels(&l, 5, 6);
    end_file(&l);
    CHECK(walk(l.bytes, l.size) == TABELLA_OK);
    l.bytes[l.size] = 77; /* what follows the file does not count */
    CHECK(walk(l.bytes, l.size + 1U) == TABELLA_OK);
    l.bytes[4] = (uint8_t)(l.bytes[4] - 4U); /* the file ends inside of a chunk */
    CHECK(walk(l.bytes, l.size) == TABELLA_DAMAGED);
    l.bytes[4] = 3;
    CHECK(walk(l.bytes, l.size) == TABELLA_DAMAGED);
    begin_file(&l);
    add_canvas(&l, 0, 5, 6);
    add_plain(&l, "ANIM", 6); /* both are to be ignored where no animation is announced */
    add_plain(&l, "ANMF", 3);
    add_pixels(&l, 5, 6);
    end_file(&l);
    CHECK(walk(l.bytes, l.size) == TABELLA_OK);
    begin_file(&l);
    add_canvas(&l, 0, 1U << 24U, 1U << 24U); /* more pixels than the format allows */
    add_pixels(&l, 5, 6);
    end_file(&l);
    CHECK(walk(l.bytes, l.size) == TABELLA_DAMAGED);
    begin_file(&l);
    end_file(&l);
    CHECK(walk(l.bytes, l.size) == TABELLA_DAMAGED);
}

int main(int argc, char **argv) {
    const uint32_t first = argc > 1 ? (uint32_t)atoi(argv[1]) : 0;
    const uint32_t count = argc > 2 ? (uint32_t)atoi(argv[2]) : 20000;
    uint32_t sound = 0;
    static layout l;
    check_by_hand();
    check_early_chunks();
    check_frames();
    for (uint32_t n = first; n < first + count; ++n) {
        state = n * UINT64_C(0x9E3779B97F4A7C15) + 7U;
        lay_out(&l);
        const bool is_broken = any(3) == 0U;
        for (uint32_t bad = is_broken ? 1U + any(3) : 0U; bad > 0U; --bad) {
            l.bytes[any((uint32_t)l.size)] = (uint8_t)any(256);
        }
        const tabella_status status = walk(l.bytes, l.size);
        WebPDemuxer *d = WebPDemux(&(WebPData){.bytes = l.bytes, .size = l.size});
        if (d != NULL && !is_broken) { /* with a wrong size, libwebp goes on elsewhere than the file says */
            CHECK(status == (l.is_contradicted ? TABELLA_DAMAGED : TABELLA_OK)); /* libwebp believes the picture */
            if (status == TABELLA_OK) {
                compare(&l, d);
                sound += 1U;
            }
        }
        WebPDemuxDelete(d);
        const tabella_status cut = walk(l.bytes, any((uint32_t)l.size));
        CHECK(status != TABELLA_OK || cut == TABELLA_OK || cut == TABELLA_CUT_OFF);
    }
    printf("%u files from %u laid out, of which %u are sound: found the same parts\n", count, first, sound);
    return 0;
}
