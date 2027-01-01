#include "container.h"

#include <string.h>

enum {
    FILE_HEAD = 12,
    CHUNK_HEAD = 8,
    CANVAS_BYTES = 10, /* of the chunk VP8X */
    ANIM_BYTES = 6,
    FRAME_HEAD = 16, /* bytes of the chunk ANMF before those that it holds */
    LOSSLESS_HEAD = 5,
    LOSSLESS_MARK = 0x2F,
    LOSSY_HEAD = 10,
    /* Bits of the chunk VP8X. */
    IS_ANIMATION = 0x02,
    HAS_XMP = 0x04,
    HAS_EXIF = 0x08,
    HAS_ALPHA = 0x10,
    HAS_PROFILE = 0x20,
    /* Bits of the chunk ANMF. */
    IS_CLEARED = 1,
    IS_NOT_BLENDED = 2,
};

typedef struct chunk {
    const uint8_t *name;
    tab_bytes content; /* as far as the file has it */
    bool is_whole;
} chunk;

static uint32_t number_at(const uint8_t *p, uint32_t bytes) {
    uint32_t number = 0;
    for (uint32_t i = 0; i < bytes; ++i) {
        number |= (uint32_t)p[i] << (8U * i);
    }
    return number;
}

static bool is_named(const chunk *k, const char *name) {
    return memcmp(k->name, name, 4) == 0;
}

/* The next chunk, whose name is null behind the last one. A byte that fills up an odd one may be missing at the end. */
static tabella_status next_chunk(tab_chunks *all, chunk *k) {
    const size_t left = (size_t)(all->end - all->next);
    *k = (chunk){0};
    if (left < CHUNK_HEAD) {
        return all->is_cut ? TABELLA_CUT_OFF : TABELLA_OK;
    }
    const uint32_t length = number_at(all->next + 4, 4);
    const size_t there = left - CHUNK_HEAD;
    if (length > there && !all->is_cut) {
        return TABELLA_DAMAGED;
    }
    k->name = all->next;
    k->is_whole = length <= there;
    k->content = (tab_bytes){.at = all->next + CHUNK_HEAD, .size = k->is_whole ? length : there};
    const uint64_t step = (uint64_t)CHUNK_HEAD + length + (length & 1U);
    all->next = (step < left) ? all->next + step : all->end;
    return TABELLA_OK;
}

/* What is wrong when a chunk has fewer bytes than it needs. */
static tabella_status too_short(const chunk *k) {
    return k->is_whole ? TABELLA_DAMAGED : TABELLA_CUT_OFF;
}

static tabella_status look_at_lossless(const chunk *k, tab_coded *out) {
    const uint8_t *p = k->content.at;
    if (k->content.size < LOSSLESS_HEAD) {
        return too_short(k);
    }
    const uint32_t bits = number_at(p + 1, 4);
    if (p[0] != LOSSLESS_MARK || bits >> 29U != 0U) {
        return TABELLA_DAMAGED;
    }
    *out = (tab_coded){
        .pixels = k->content,
        .width = (bits & 0x3FFFU) + 1U,
        .height = (bits >> 14U & 0x3FFFU) + 1U,
        .is_whole = k->is_whole,
        .has_alpha = (bits >> 28U & 1U) != 0U,
    };
    return TABELLA_OK;
}

static tabella_status look_at_lossy(const chunk *k, tab_bytes alpha, tab_coded *out) {
    const uint8_t *p = k->content.at;
    if (k->content.size < LOSSY_HEAD) {
        return too_short(k);
    }
    const uint32_t width = number_at(p + 6, 2) & 0x3FFFU;
    const uint32_t height = number_at(p + 8, 2) & 0x3FFFU;
    if ((p[0] & 1U) != 0U || memcmp(p + 3, "\x9D\x01\x2A", 3) != 0 || width == 0U || height == 0U) {
        return TABELLA_DAMAGED;
    }
    *out = (tab_coded){
        .pixels = k->content,
        .alpha = alpha,
        .width = width,
        .height = height,
        .is_lossy = true,
        .is_whole = k->is_whole,
        .has_alpha = alpha.at != NULL,
    };
    return TABELLA_OK;
}

/* Looks whether a chunk belongs to a picture. The one with its pixels, which comes last, fills in out. */
static tabella_status look_at_picture(const chunk *k, tab_bytes *alpha, tab_coded *out) {
    if (is_named(k, "VP8L")) {
        return look_at_lossless(k, out);
    }
    if (is_named(k, "VP8 ")) {
        return look_at_lossy(k, *alpha, out);
    }
    if (is_named(k, "ALPH") && alpha->at == NULL) {
        *alpha = k->content;
        return k->is_whole ? TABELLA_OK : TABELLA_CUT_OFF;
    }
    return TABELLA_OK;
}

static tabella_status look_at_canvas(const chunk *k, tab_container *c) {
    const uint8_t *p = k->content.at;
    if (k->content.size < CANVAS_BYTES) {
        return too_short(k);
    }
    c->announced = p[0];
    c->is_animation = (p[0] & IS_ANIMATION) != 0U;
    c->has_alpha = (p[0] & HAS_ALPHA) != 0U;
    c->width = number_at(p + 4, 3) + 1U;
    c->height = number_at(p + 7, 3) + 1U;
    return ((uint64_t)c->width * c->height <= UINT32_MAX) ? TABELLA_OK : TABELLA_DAMAGED;
}

/* Reads the chunks of an extended file that count before its pictures. */
static tabella_status look_at_rest(const chunk *k, tab_container *c, bool *has_anim) {
    if (is_named(k, "ICCP") && (c->announced & HAS_PROFILE) != 0U && c->profile.at == NULL) {
        c->profile = k->content;
        return k->is_whole ? TABELLA_OK : TABELLA_CUT_OFF;
    }
    if (is_named(k, "ANIM") && c->is_animation && !*has_anim) {
        if (k->content.size < ANIM_BYTES) {
            return too_short(k);
        }
        *has_anim = true;
        c->background = number_at(k->content.at, 4);
        c->loops = number_at(k->content.at + 4, 2);
    }
    return TABELLA_OK;
}

static tabella_status open_animation(tab_container *c) {
    bool has_anim = false;
    for (;;) {
        const uint8_t *start = c->rest.next;
        chunk k;
        tabella_status status = next_chunk(&c->rest, &k);
        if (status != TABELLA_OK) {
            return status;
        }
        if (k.name == NULL || is_named(&k, "VP8L") || is_named(&k, "VP8 ")) {
            return TABELLA_DAMAGED;
        }
        if (is_named(&k, "ANMF")) {
            c->rest.next = start;
            return has_anim ? TABELLA_OK : TABELLA_DAMAGED;
        }
        status = look_at_rest(&k, c, &has_anim);
        if (status != TABELLA_OK) {
            return status;
        }
    }
}

static tabella_status open_still(tab_container *c, bool is_extended) {
    tab_bytes alpha = {0};
    bool has_anim = false;
    while (c->still.pixels.at == NULL) {
        chunk k;
        tabella_status status = next_chunk(&c->rest, &k);
        if (status == TABELLA_OK) {
            status = (k.name == NULL) ? TABELLA_DAMAGED : look_at_rest(&k, c, &has_anim);
        }
        if (status == TABELLA_OK) {
            status = look_at_picture(&k, &alpha, &c->still);
        }
        if (status != TABELLA_OK) {
            return status;
        }
    }
    if (is_extended && (c->width != c->still.width || c->height != c->still.height)) {
        return TABELLA_DAMAGED;
    }
    c->width = c->still.width;
    c->height = c->still.height;
    c->has_alpha = c->has_alpha || c->still.has_alpha;
    return TABELLA_OK;
}

/* Whether a chunk says something about pixels. Others may stand anywhere, also before the header of the canvas. */
static bool is_needed(const chunk *k) {
    static const char *const names[] = {"VP8X", "ICCP", "ANIM", "ANMF", "ALPH", "VP8L", "VP8 "};
    for (uint32_t i = 0; i < sizeof names / sizeof *names; ++i) {
        if (is_named(k, names[i])) {
            return true;
        }
    }
    return false;
}

tabella_status tab_container_open(const uint8_t *file, size_t size, tab_container *c) {
    *c = (tab_container){0};
    const size_t head = (size < FILE_HEAD) ? size : FILE_HEAD;
    if (memcmp(file, "RIFF", (head < 4U) ? head : 4U) != 0 || (head > 8U && memcmp(file + 8, "WEBP", head - 8U) != 0)) {
        return TABELLA_NOT_WEBP;
    }
    if (size < FILE_HEAD) {
        return TABELLA_CUT_OFF;
    }
    const uint64_t said = (uint64_t)number_at(file + 4, 4) + 8U;
    if (said < FILE_HEAD) {
        return TABELLA_DAMAGED;
    }
    c->rest = (tab_chunks){
        .next = file + FILE_HEAD,
        .end = file + ((said < size) ? (size_t)said : size), /* what follows the file is not part of it */
        .is_cut = size < said,
    };
    c->all = c->rest;
    tab_chunks behind = c->rest;
    chunk first;
    tabella_status status;
    do {
        status = next_chunk(&behind, &first);
    } while (status == TABELLA_OK && first.name != NULL && !is_needed(&first));
    const bool is_extended = status == TABELLA_OK && first.name != NULL && is_named(&first, "VP8X");
    if (is_extended) {
        c->rest = behind;
        status = look_at_canvas(&first, c);
    }
    if (status != TABELLA_OK) {
        return status;
    }
    return c->is_animation ? open_animation(c) : open_still(c, is_extended);
}

void tab_container_find_notes(const tab_container *c, tab_bytes *exif, tab_bytes *xmp) {
    *exif = (tab_bytes){0};
    *xmp = (tab_bytes){0};
    uint32_t missing = c->announced & (HAS_EXIF | HAS_XMP);
    tab_chunks all = c->all;
    chunk k;
    while (missing != 0U && next_chunk(&all, &k) == TABELLA_OK && k.name != NULL && k.is_whole) {
        if ((missing & HAS_EXIF) != 0U && is_named(&k, "EXIF")) {
            *exif = k.content;
            missing &= ~(uint32_t)HAS_EXIF;
        } else if ((missing & HAS_XMP) != 0U && is_named(&k, "XMP ")) {
            *xmp = k.content;
            missing &= ~(uint32_t)HAS_XMP;
        }
    }
}

/* Finds the picture among the chunks of a frame, which holds one, and at most one alpha before it. */
static tabella_status look_inside(tab_chunks inside, tab_coded *out) {
    tab_bytes alpha = {0};
    for (;;) {
        chunk k;
        tabella_status status = next_chunk(&inside, &k);
        const bool has_pixels = out->pixels.at != NULL;
        if (k.name == NULL) {
            if (status == TABELLA_OK) {
                return has_pixels ? TABELLA_OK : TABELLA_DAMAGED;
            }
            return (has_pixels && status == TABELLA_CUT_OFF) ? TABELLA_OK : status; /* the pixels are there */
        }
        const bool is_alpha = is_named(&k, "ALPH");
        const bool is_picture = is_named(&k, "VP8L") || is_named(&k, "VP8 ");
        if ((has_pixels && (is_alpha || is_picture)) || (is_alpha && alpha.at != NULL)) {
            return TABELLA_DAMAGED;
        }
        status = look_at_picture(&k, &alpha, out);
        if (status != TABELLA_OK) {
            return status;
        }
    }
}

static tabella_status look_at_frame(const chunk *k, const tab_container *c, tab_frame *out) {
    const uint8_t *p = k->content.at;
    if (k->content.size < FRAME_HEAD) {
        return too_short(k);
    }
    tab_frame f = {
        .left = number_at(p, 3) * 2U,
        .top = number_at(p + 3, 3) * 2U,
        .milliseconds = number_at(p + 12, 3),
        .is_blended = (p[15] & IS_NOT_BLENDED) == 0U,
        .is_cleared = (p[15] & IS_CLEARED) != 0U,
    };
    const tab_chunks inside = {.next = p + FRAME_HEAD, .end = p + k->content.size, .is_cut = !k->is_whole};
    const tabella_status status = look_inside(inside, &f.coded);
    if (status != TABELLA_OK) {
        return status;
    }
    if (f.coded.width != number_at(p + 6, 3) + 1U || f.coded.height != number_at(p + 9, 3) + 1U ||
        f.left + f.coded.width > c->width || f.top + f.coded.height > c->height) {
        return TABELLA_DAMAGED;
    }
    *out = f;
    return TABELLA_OK;
}

tabella_status tab_container_next(tab_container *c, tab_frame *frame) {
    for (;;) {
        chunk k;
        tabella_status status = next_chunk(&c->rest, &k);
        if (status == TABELLA_OK && k.name == NULL) {
            *frame = (tab_frame){0};
            return TABELLA_OK;
        }
        const bool is_frame = status == TABELLA_OK && is_named(&k, "ANMF");
        status = is_frame ? look_at_frame(&k, c, frame) : status;
        if (status != TABELLA_OK || is_frame) {
            return status;
        }
    }
}
