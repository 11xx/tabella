#include "extras.h"

#include <string.h>

enum {
    SIGNATURE = 8,
    AROUND = 12, /* length, name and checksum of a chunk of a PNG file */
    RIFF_HEAD = 12,
    CHUNK_HEAD = 8, /* name and length of a chunk of a WebP file */
    PROFILE_HEAD = 128,
    PROFILE_ENTRY = 12, /* for each part of a profile, behind their number */
};

static const char lost_colours[] = "has colours that would be lost; -s takes them for sRGB";

/* A chunk of either format. */
typedef struct chunk {
    const uint8_t *name;
    const uint8_t *data;
    size_t size;
} chunk;

static uint32_t number_at(const uint8_t *p) {
    return (uint32_t)p[0] << 24U | (uint32_t)p[1] << 16U | (uint32_t)p[2] << 8U | p[3];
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

/* Names a thing once. Room is left for saying that there are more. */
static void add_lost(const char *name, losses *lost) {
    static const char more[] = " and more";
    const size_t used = strlen(lost->names);
    if (strstr(lost->names, name) != NULL || strstr(lost->names, more) != NULL) {
        return;
    }
    if (used + strlen(name) + 2U + sizeof more > sizeof lost->names) {
        memcpy(lost->names + used, more, sizeof more);
        return;
    }
    (void)snprintf(lost->names + used, sizeof lost->names - used, "%s%s", (used != 0U) ? ", " : "", name);
}

static void name_lost(const chunk *c, losses *lost) {
    char name[5] = {0};
    memcpy(name, c->name, 4);
    for (int i = 0; i < 4; ++i) {
        const bool is_letter = (name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z');
        name[i] = is_letter ? name[i] : (i == 3 && name[i] == ' ') ? '\0' : '?';
    }
    add_lost(name, lost);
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

/*
 * Whether a profile is one for red, green and blue, which is all that both formats can hold here, and not plainly cut
 * short, which pagella refuses.
 */
static bool is_rgb_profile(const uint8_t *p, size_t size) {
    enum { LEAST = PROFILE_HEAD + 4 };
    return size >= LEAST && number_at(p) == size && memcmp(p + 16, "RGB ", 4) == 0 && memcmp(p + 36, "acsp", 4) == 0 &&
           number_at(p + PROFILE_HEAD) <= (size - LEAST) / PROFILE_ENTRY;
}

/* Whether numbers in place of a profile say something else than sRGB. */
static bool are_numbers_other(const pagella_extras *said) {
    static const uint32_t points[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
    uint32_t any = 0;
    bool are_near = true;
    for (uint32_t i = 0; i < 8U; ++i) {
        any |= said->chromaticities[i];
        are_near = are_near && is_near(said->chromaticities[i], points[i], 100);
    }
    return (any != 0U && !are_near) || (said->gamma != 0U && !is_near(said->gamma, 45455, 500));
}

/* What a PNG file says about its colours, and what of that a WebP file can say. */
typedef struct colours {
    bool are_srgb;
    bool has_code; /* a name, which counts more than all else */
    bool uses_profile;
    bool are_moving;
} colours;

static colours judge(const pagella_extras *said) {
    const bool has_code = said->primaries != 0U || said->transfer != 0U;
    const bool is_code_srgb = said->primaries == 1U && said->transfer == 13U && !said->is_narrow;
    const bool uses_profile = !has_code && is_rgb_profile(said->icc, said->icc_size);
    const bool are_srgb = has_code                         ? is_code_srgb
                          : said->icc_size != 0U           ? false
                          : said->srgb != PAGELLA_NOT_SAID ? true
                                                           : !are_numbers_other(said);
    return (colours){.are_srgb = are_srgb, .has_code = has_code, .uses_profile = uses_profile};
}

/* Whether a frame lasts for a number of milliseconds that is not whole. */
static bool has_odd_time(const chunk *c) {
    if (!is_named(c, "fcTL") || c->size != 26U) {
        return false;
    }
    const uint32_t per_second = (uint32_t)c->data[22] << 8U | c->data[23];
    return ((uint32_t)c->data[20] << 8U | c->data[21]) * 1000U % ((per_second != 0U) ? per_second : 100U) != 0U;
}

/* Whether a chunk of a PNG file says something that the WebP file will not say. */
static bool is_missed(const chunk *c, const pagella_extras *said, const colours *are, bool any_colours) {
    static const char *const picture[] = {"IHDR", "PLTE", "tRNS", "IDAT", "IEND", "piEC", NULL};
    static const char *const moving[] = {"acTL", "fcTL", "fdAT", NULL};
    static const char *const numbers[] = {"sRGB", "gAMA", "cHRM", NULL};
    static const char xmp[] = "XML:com.adobe.xmp";
    if (is_one_of(c, moving)) {
        return !are->are_moving; /* an animation without frames is a still picture */
    }
    if (is_one_of(c, picture)) {
        return false;
    }
    if (is_named(c, "eXIf")) {
        return said->exif_size == 0U;
    }
    if (is_named(c, "iTXt") && c->size >= sizeof xmp && memcmp(c->data, xmp, sizeof xmp) == 0) {
        return said->xmp_size == 0U;
    }
    if (is_named(c, "iCCP")) {
        return any_colours || !are->uses_profile;
    }
    if (is_named(c, "cICP")) {
        return !are->are_srgb;
    }
    return !(is_one_of(c, numbers) && (are->are_srgb || (are->uses_profile && !any_colours)));
}

const char *extras_for_webp(const buffer *png, bool is_animation, const pagella_extras *said, bool any_colours,
                            tabella_extras *out, losses *lost) {
    colours are = judge(said);
    are.are_moving = is_animation;
    bool has_profile = false;
    bool has_frames = false;
    bool has_odd_times = false;
    bool has_still = false; /* beside the animation, for programs that know none */
    size_t at = SIGNATURE;
    for (chunk c; next_png(png, &at, &c);) {
        const bool is_note = (c.name[0] & 0x20U) != 0U;
        if (is_note && crc_of(c.name, c.size + 4U) != number_at(c.data + c.size)) {
            return "has a damaged chunk beside the pixels";
        }
        if (is_missed(&c, said, &are, any_colours)) {
            name_lost(&c, lost);
        }
        has_odd_times = has_odd_times || (is_animation && has_odd_time(&c));
        has_still = has_still || (is_named(&c, "IDAT") && is_animation && !has_frames);
        has_frames = has_frames || is_named(&c, "fcTL");
        has_profile = has_profile || is_named(&c, "iCCP");
    }
    if (has_odd_times) {
        add_lost("parts of milliseconds", lost);
    }
    if (has_still) {
        add_lost("the still picture", lost);
    }
    if (!any_colours && !are.uses_profile && (!are.are_srgb || (has_profile && !are.has_code))) {
        return lost_colours;
    }
    *out = (tabella_extras){
        .exif = said->exif, .exif_size = said->exif_size, .xmp = said->xmp, .xmp_size = said->xmp_size};
    if (are.uses_profile && !any_colours) {
        out->icc = said->icc;
        out->icc_size = said->icc_size;
    }
    return NULL;
}

/* A PNG file takes Exif from its byte order on. Some programs put a name before that. */
static void take_exif(const tabella_extras *said, pagella_extras *out) {
    const uint8_t *p = said->exif;
    size_t size = said->exif_size;
    if (size > 6U && memcmp(p, "Exif\0\0", 6) == 0) {
        p += 6;
        size -= 6U;
    }
    if (size >= 4U && (memcmp(p, "II*\0", 4) == 0 || memcmp(p, "MM\0*", 4) == 0)) {
        out->exif = p;
        out->exif_size = size;
    }
}

const char *extras_for_png(const buffer *webp, const tabella_extras *said, bool any_colours, pagella_extras *out,
                           losses *lost) {
    static const char *const picture[] = {"VP8X", "VP8L", "VP8 ", "ALPH", "ANIM", "ANMF", NULL};
    *out = (pagella_extras){0};
    take_exif(said, out);
    if (said->xmp_size != 0U && memchr(said->xmp, 0, said->xmp_size) == NULL) {
        out->xmp = said->xmp;
        out->xmp_size = said->xmp_size;
    }
    if (said->icc_size != 0U && !any_colours) {
        if (!is_rgb_profile(said->icc, said->icc_size)) {
            return "has a colour profile that a PNG cannot hold; -s takes the colours for sRGB";
        }
        out->icc = said->icc;
        out->icc_size = said->icc_size;
    }
    static const uint8_t clear[4] = {0};
    bool has_background = false;
    size_t at = RIFF_HEAD;
    for (chunk c; next_webp(webp, &at, &c);) {
        const bool is_kept = (is_named(&c, "ICCP") && out->icc_size != 0U) ||
                             (is_named(&c, "EXIF") && out->exif_size != 0U) ||
                             (is_named(&c, "XMP ") && out->xmp_size != 0U);
        if (!is_one_of(&c, picture) && !is_kept) {
            name_lost(&c, lost);
        }
        has_background = has_background || (is_named(&c, "ANIM") && c.size >= 4U && memcmp(c.data, clear, 4) != 0);
    }
    if (has_background) {
        add_lost("the background colour", lost);
    }
    return NULL;
}
