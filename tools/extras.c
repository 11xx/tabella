#include "extras.h"

#include <stdlib.h>
#include <string.h>

enum {
    SIGNATURE = 8,
    AROUND = 12, /* length, name and checksum of a chunk of a PNG file */
    WIDTH_AT = 16, /* in a PNG file, before the height and the depth */
    KIND_AT = 25,
    HAS_COLOURS = 2, /* a bit in the kind */
    RIFF_HEAD = 12,
    CHUNK_HEAD = 8, /* name and length of a chunk of a WebP file */
    EXTENDED = CHUNK_HEAD + 10, /* the chunk that says what others there are */
    STORED = 65535, /* most bytes of a block that is not packed */
};

/* The flags of an extended WebP file. */
enum {
    HAS_XMP = 0x04,
    HAS_EXIF = 0x08,
    HAS_ALPHA = 0x10,
};

static const char no_memory[] = "needs more memory than there is";
static const char xmp_head[] = "XML:com.adobe.xmp\0\0\0\0"; /* a note that is not packed, with the zero at the end */

/* A chunk of either format. */
typedef struct chunk {
    const uint8_t *name;
    const uint8_t *data;
    size_t size;
} chunk;

static uint32_t number_at(const uint8_t *p) {
    return (uint32_t)p[0] << 24U | (uint32_t)p[1] << 16U | (uint32_t)p[2] << 8U | p[3];
}

static void store_number(uint8_t *p, uint32_t v) {
    for (uint32_t i = 0; i < 4U; ++i) {
        p[i] = (uint8_t)(v >> (24U - 8U * i));
    }
}

/* Both take the chunk at a place and move on behind it. False at the end, or if the rest is no whole chunk. */
static bool next_png(const buffer *file, size_t *at, chunk *c) {
    if (file->size < *at || file->size - *at < AROUND || number_at(file->data + *at) > file->size - *at - AROUND) {
        return false;
    }
    const uint8_t *p = file->data + *at;
    *c = (chunk){.name = p + 4, .data = p + 8, .size = number_at(p)};
    *at += c->size + AROUND;
    return true;
}

static bool next_webp(const buffer *file, size_t *at, chunk *c) {
    if (file->size < *at || file->size - *at < CHUNK_HEAD) {
        return false;
    }
    const uint8_t *p = file->data + *at;
    const uint32_t size = (uint32_t)p[7] << 24U | (uint32_t)p[6] << 16U | (uint32_t)p[5] << 8U | p[4];
    if (size > file->size - *at - CHUNK_HEAD) {
        return false;
    }
    *c = (chunk){.name = p, .data = p + CHUNK_HEAD, .size = size};
    const size_t whole = (size_t)size + CHUNK_HEAD + (size & 1U);
    *at = (whole < file->size - *at) ? *at + whole : file->size;
    return true;
}

static bool is_named(const chunk *c, const char *name) {
    return memcmp(c->name, name, 4) == 0;
}

static bool is_one_of(const chunk *c, const char *const *names) {
    while (*names != NULL && !is_named(c, *names)) {
        ++names;
    }
    return *names != NULL;
}

/* Names a chunk once. */
static void name_lost(const chunk *c, losses *lost) {
    char name[5] = {0};
    memcpy(name, c->name, 4);
    for (int i = 0; i < 4; ++i) {
        const bool is_letter = (name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z');
        name[i] = is_letter ? name[i] : '?';
    }
    const size_t used = strlen(lost->names);
    if (strstr(lost->names, name) == NULL && used + 7U < sizeof lost->names) {
        (void)snprintf(lost->names + used, sizeof lost->names - used, "%s%s", (used != 0U) ? ", " : "", name);
    }
}

static uint32_t crc_of(const uint8_t *p, size_t size) {
    uint32_t crc = UINT32_MAX;
    for (; size > 0U; --size) {
        crc ^= *p++;
        for (int bit = 0; bit < 8; ++bit) {
            crc = crc >> 1U ^ (UINT32_C(0xEDB88320) & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

static bool is_near(uint32_t a, uint32_t b, uint32_t most) {
    return a - b + most <= 2U * most;
}

static bool are_srgb_points(const chunk *c) {
    static const uint32_t points[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
    bool are = c->size == 32U;
    for (uint32_t i = 0; are && i < 8U; ++i) {
        are = is_near(number_at(c->data + (size_t)i * 4U), points[i], 100);
    }
    return are;
}

const char *check_png(const buffer *png, bool any_colours) {
    static const char *const picture[] = {"IHDR", "PLTE", "tRNS", "IDAT", "IEND", NULL};
    bool has_code = false; /* a name for colours, which counts more than all else */
    bool is_code_srgb = false;
    bool is_marked = false; /* as sRGB, which counts more than numbers */
    bool has_profile = false;
    bool is_other = false; /* by numbers */
    size_t at = SIGNATURE;
    for (chunk c; next_png(png, &at, &c);) {
        if (is_named(&c, "acTL")) {
            return "is an animation, which this tool cannot write";
        }
        if (!is_one_of(&c, picture) && crc_of(c.name, c.size + 4U) != number_at(c.data + c.size)) {
            return "has a damaged chunk beside the pixels";
        }
        if (is_named(&c, "cICP")) {
            static const uint8_t srgb[4] = {1, 13, 0, 1};
            has_code = true;
            is_code_srgb = c.size == 4U && memcmp(c.data, srgb, 4) == 0;
        }
        has_profile = has_profile || is_named(&c, "iCCP");
        is_marked = is_marked || is_named(&c, "sRGB");
        is_other = is_other || (is_named(&c, "cHRM") && !are_srgb_points(&c)) ||
                   (is_named(&c, "gAMA") && (c.size != 4U || !is_near(number_at(c.data), 45455, 500)));
    }
    const bool are_fine = any_colours || (has_code ? is_code_srgb : !has_profile && (is_marked || !is_other));
    return are_fine ? NULL : "has colours that would be lost; -s takes them for sRGB";
}

/* Whether a chunk of a PNG file says something that a WebP file without it does not say. */
static bool is_missed(const chunk *c, bool are_srgb) {
    static const char *const picture[] = {"IHDR", "PLTE", "tRNS", "IDAT", "IEND", "piEC", NULL};
    static const char *const colours[] = {"sRGB", "gAMA", "cHRM", "cICP", NULL};
    return !is_one_of(c, picture) && !(are_srgb && is_one_of(c, colours));
}

static bool is_xmp(const chunk *c) {
    return is_named(c, "iTXt") && c->size > sizeof xmp_head && memcmp(c->data, xmp_head, sizeof xmp_head) == 0;
}

static void add_riff(buffer *out, const char *name, const uint8_t *data, size_t size) {
    uint8_t *to = out->data + out->size;
    memcpy(to, name, 4);
    for (uint32_t i = 0; i < 4U; ++i) {
        to[4U + i] = (uint8_t)(size >> (8U * i));
    }
    memcpy(to + CHUNK_HEAD, data, size);
    to[CHUNK_HEAD + size] = 0;
    out->size += CHUNK_HEAD + size + (size & 1U);
}

const char *add_to_webp(const buffer *png, const buffer *made, buffer *out, losses *lost) {
    const bool are_srgb = check_png(png, false) == NULL;
    chunk exif = {0};
    chunk xmp = {0};
    size_t at = SIGNATURE;
    for (chunk c; next_png(png, &at, &c);) {
        if (is_named(&c, "eXIf") && exif.name == NULL) {
            exif = c;
        } else if (is_xmp(&c) && xmp.name == NULL) {
            xmp = (chunk){.name = c.name, .data = c.data + sizeof xmp_head, .size = c.size - sizeof xmp_head};
        } else if (is_missed(&c, are_srgb)) {
            name_lost(&c, lost);
        }
    }
    out->data = malloc(made->size + EXTENDED + exif.size + xmp.size + 4U * CHUNK_HEAD);
    if (out->data == NULL) {
        return no_memory;
    }
    if (exif.name == NULL && xmp.name == NULL) {
        memcpy(out->data, made->data, made->size);
        out->size = made->size;
        return NULL;
    }
    const uint32_t width = number_at(png->data + WIDTH_AT) - 1U;
    const uint32_t height = number_at(png->data + WIDTH_AT + 4) - 1U;
    const bool has_alpha = (made->data[RIFF_HEAD + CHUNK_HEAD + 4] & 0x10U) != 0U;
    const uint8_t flags =
        (uint8_t)((exif.name != NULL ? HAS_EXIF : 0) | (xmp.name != NULL ? HAS_XMP : 0) | (has_alpha ? HAS_ALPHA : 0));
    const uint8_t extended[EXTENDED - CHUNK_HEAD] = {flags,
                                                     0,
                                                     0,
                                                     0,
                                                     (uint8_t)width,
                                                     (uint8_t)(width >> 8U),
                                                     (uint8_t)(width >> 16U),
                                                     (uint8_t)height,
                                                     (uint8_t)(height >> 8U),
                                                     (uint8_t)(height >> 16U)};
    memcpy(out->data, made->data, RIFF_HEAD);
    out->size = RIFF_HEAD;
    add_riff(out, "VP8X", extended, sizeof extended);
    memcpy(out->data + out->size, made->data + RIFF_HEAD, made->size - RIFF_HEAD);
    out->size += made->size - RIFF_HEAD;
    if (exif.name != NULL) {
        add_riff(out, "EXIF", exif.data, exif.size);
    }
    if (xmp.name != NULL) {
        add_riff(out, "XMP ", xmp.data, xmp.size);
    }
    const size_t rest = out->size - 8U;
    for (uint32_t i = 0; i < 4U; ++i) {
        out->data[4U + i] = (uint8_t)(rest >> (8U * i));
    }
    return NULL;
}

/* Begins a chunk of a PNG file; what it holds follows. */
static uint8_t *begin_png(buffer *out, const char *name) {
    memcpy(out->data + out->size + 4U, name, 4);
    return out->data + out->size + 8U;
}

static void end_png(buffer *out, const uint8_t *end) {
    uint8_t *start = out->data + out->size;
    const size_t size = (size_t)(end - start) - 8U;
    store_number(start, (uint32_t)size);
    store_number(start + 8U + size, crc_of(start + 4, size + 4U));
    out->size += size + AROUND;
}

/* The profile as a stream that packs nothing, which every reader unpacks. */
static void add_profile(buffer *out, const chunk *icc) {
    static const uint8_t head[] = {'I', 'C', 'C', 0, 0, 0x78, 0x01};
    uint8_t *to = begin_png(out, "iCCP");
    memcpy(to, head, sizeof head);
    to += sizeof head;
    uint32_t low = 1;
    uint32_t high = 0;
    for (size_t at = 0; at < icc->size;) {
        const size_t part = (icc->size - at < STORED) ? icc->size - at : STORED;
        const uint8_t block[5] = {(at + part == icc->size) ? 1 : 0, (uint8_t)part, (uint8_t)(part >> 8U),
                                  (uint8_t)~part, (uint8_t)(~part >> 8U)};
        memcpy(to, block, sizeof block);
        memcpy(to + sizeof block, icc->data + at, part);
        to += sizeof block + part;
        for (const size_t end = at + part; at < end; ++at) {
            low = (low + icc->data[at]) % 65521U;
            high = (high + low) % 65521U;
        }
    }
    store_number(to, high << 16U | low);
    end_png(out, to + 4);
}

static void add_note(buffer *out, const char *name, const char *head, size_t head_size, const chunk *c) {
    uint8_t *to = begin_png(out, name);
    if (head_size != 0U) {
        memcpy(to, head, head_size);
    }
    memcpy(to + head_size, c->data, c->size);
    end_png(out, to + head_size + c->size);
}

typedef struct extras {
    chunk icc, exif, xmp;
} extras;

static void find_extras(const buffer *webp, extras *e, losses *lost) {
    static const char *const picture[] = {"VP8X", "VP8L", NULL};
    size_t at = RIFF_HEAD;
    for (chunk c; next_webp(webp, &at, &c);) {
        chunk *place = is_named(&c, "ICCP")   ? &e->icc
                       : is_named(&c, "EXIF") ? &e->exif
                       : is_named(&c, "XMP ") ? &e->xmp
                                              : NULL;
        if (place != NULL && place->name == NULL && c.size != 0U) {
            *place = c;
        } else if (!is_one_of(&c, picture)) {
            name_lost(&c, lost);
        }
    }
    if (e->exif.size > 6U && memcmp(e->exif.data, "Exif\0\0", 6) == 0) { /* which some programs put before it */
        e->exif.data += 6;
        e->exif.size -= 6U;
    }
}

const char *add_to_png(const buffer *webp, bool any_colours, const buffer *made, buffer *out, losses *lost) {
    extras e = {0};
    find_extras(webp, &e, lost);
    if (any_colours && e.icc.name != NULL) {
        name_lost(&e.icc, lost);
        e.icc = (chunk){0};
    }
    if (e.icc.name != NULL && (made->data[KIND_AT] & HAS_COLOURS) == 0U) {
        return "has a colour profile that its greys would not fit as PNG; -s takes it for sRGB";
    }
    enum { SPARE = 256 }; /* around three chunks */
    out->data = malloc(made->size + e.icc.size + e.icc.size / STORED * 5U + e.exif.size + e.xmp.size + SPARE);
    if (out->data == NULL) {
        return no_memory;
    }
    size_t at = SIGNATURE;
    memcpy(out->data, made->data, SIGNATURE);
    out->size = SIGNATURE;
    bool has_pixels = false;
    for (chunk c; next_png(made, &at, &c);) {
        if (is_named(&c, "IDAT") && !has_pixels) {
            has_pixels = true;
            if (e.exif.name != NULL) {
                add_note(out, "eXIf", NULL, 0, &e.exif);
            }
            if (e.xmp.name != NULL) {
                add_note(out, "iTXt", xmp_head, sizeof xmp_head, &e.xmp);
            }
        }
        memcpy(out->data + out->size, c.name - 4, c.size + AROUND);
        out->size += c.size + AROUND;
        if (is_named(&c, "IHDR") && e.icc.name != NULL) {
            add_profile(out, &e.icc);
        }
    }
    return NULL;
}
