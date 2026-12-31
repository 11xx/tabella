#include "lossy_head.h"

static uint32_t number_at(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8U | (uint32_t)p[2] << 16U;
}

/* The size of the picture, from the first bytes. */
static bool read_size(const uint8_t data[TAB_LOSSY_START], uint32_t *width, uint32_t *height) {
    const uint32_t tag = number_at(data);
    const bool is_shown_still = (tag & 1U) == 0U && (tag >> 1U & 7U) <= 3U && (tag >> 4U & 1U) != 0U;
    *width = number_at(data + 6) & 0x3FFFU;
    *height = number_at(data + 7) >> 8U & 0x3FFFU;
    return is_shown_still && number_at(data + 3) == 0x2A019DU && *width != 0U && *height != 0U;
}

static int32_t within(int32_t value, int32_t most) {
    return (value < 0) ? 0 : (value > most) ? most : value;
}

typedef struct changes {
    bool is_whole; /* the values of a segment stand for themselves, and do not add to those of the picture */
    int32_t quality[4];
    int32_t strength[4];
} changes;

static void read_segments(tab_lossy_head *h, tab_bools *b, changes *c) {
    *c = (changes){.is_whole = true};
    memset(h->segment_chances, 255, sizeof h->segment_chances);
    h->has_segments = false;
    if (!tab_bools_flag(b)) {
        c->is_whole = false;
        return;
    }
    h->has_segments = tab_bools_flag(b);
    if (tab_bools_flag(b)) {
        c->is_whole = tab_bools_flag(b);
        for (uint32_t i = 0; i < 4U; ++i) {
            c->quality[i] = tab_bools_flag(b) ? tab_bools_signed(b, 7) : 0;
        }
        for (uint32_t i = 0; i < 4U; ++i) {
            c->strength[i] = tab_bools_flag(b) ? tab_bools_signed(b, 6) : 0;
        }
    }
    for (uint32_t i = 0; h->has_segments && i < 3U; ++i) {
        h->segment_chances[i] = tab_bools_flag(b) ? (uint8_t)tab_bools_number(b, 8) : 255U;
    }
}

static tab_lossy_limits limits_of(int32_t level, uint32_t sharpness) {
    level = within(level, 63);
    if (level == 0) {
        return (tab_lossy_limits){0};
    }
    uint32_t beside = (uint32_t)level;
    if (sharpness > 0U) {
        beside >>= (sharpness > 4U) ? 2U : 1U;
        beside = (beside > 9U - sharpness) ? 9U - sharpness : beside;
    }
    beside = (beside == 0U) ? 1U : beside;
    return (tab_lossy_limits){
        .outer = (uint8_t)(((uint32_t)level + 2U) * 2U + beside),
        .inner = (uint8_t)((uint32_t)level * 2U + beside),
        .beside = (uint8_t)beside,
        .steep = (level >= 40)   ? 2
                 : (level >= 15) ? 1
                                 : 0,
    };
}

static void read_limits(tab_lossy_head *h, tab_bools *b, const changes *c) {
    h->is_simple = tab_bools_flag(b);
    const int32_t level = (int32_t)tab_bools_number(b, 6);
    const uint32_t sharpness = tab_bools_number(b, 3);
    int32_t more[2] = {0}; /* for all large blocks, and for those with small modes */
    if (tab_bools_flag(b) && tab_bools_flag(b)) {
        for (uint32_t i = 0; i < 8U; ++i) { /* the others are for films */
            const int32_t value = tab_bools_flag(b) ? tab_bools_signed(b, 6) : 0;
            if (i % 4U == 0U) {
                more[i / 4U] = value;
            }
        }
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        const int32_t own = (c->is_whole ? 0 : level) + c->strength[i] + more[0];
        h->segments[i].limits[0] = limits_of((level != 0) ? own : 0, sharpness);
        h->segments[i].limits[1] = limits_of((level != 0) ? own + more[1] : 0, sharpness);
    }
}

static void read_steps(tab_lossy_head *h, tab_bools *b, const changes *c) {
    const int32_t quality = (int32_t)tab_bools_number(b, 7);
    int32_t more[5]; /* first of luma, first and others of the means, first and others of chroma */
    for (uint32_t i = 0; i < 5U; ++i) {
        more[i] = tab_bools_flag(b) ? tab_bools_signed(b, 4) : 0;
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        const int32_t own = (c->is_whole ? 0 : quality) + c->quality[i];
        tab_lossy_steps *s = &h->segments[i].steps;
        s->luma[0] = tab_lossy_first_steps[within(own + more[0], 127)];
        s->luma[1] = tab_lossy_other_steps[within(own, 127)];
        s->means[0] = (uint16_t)(tab_lossy_first_steps[within(own + more[1], 127)] * 2U);
        s->means[1] = (uint16_t)(tab_lossy_other_steps[within(own + more[2], 127)] * 155U / 100U);
        s->means[1] = (s->means[1] < 8U) ? 8U : s->means[1];
        s->chroma[0] = tab_lossy_first_steps[within(own + more[3], 127)];
        s->chroma[0] = (s->chroma[0] > 132U) ? 132U : s->chroma[0];
        s->chroma[1] = tab_lossy_other_steps[within(own + more[4], 127)];
    }
}

static void read_chances(tab_lossy_head *h, tab_bools *b) {
    static const uint8_t bands[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 7};
    uint8_t chances[4][8][3][TAB_TOKEN_CHANCES];
    memcpy(chances, tab_lossy_usual_chances, sizeof chances);
    uint8_t *each = &chances[0][0][0][0];
    const uint8_t *change = &tab_lossy_change_chances[0][0][0][0];
    for (uint32_t i = 0; i < sizeof chances; ++i) {
        if (tab_bools_take(b, change[i])) {
            each[i] = (uint8_t)tab_bools_number(b, 8);
        }
    }
    for (uint32_t kind = 0; kind < 4U; ++kind) {
        for (uint32_t i = 0; i < 17U; ++i) {
            memcpy(h->chances[kind][i], chances[kind][bands[i]], sizeof chances[kind][0]);
        }
    }
}

/*
 * The number that a stream stands for is below the range at all times, which begins with 255. Section 7 of RFC 6386
 * leaves open what a larger one means, and libraries read different things from it.
 */
static bool begins_well(const uint8_t *data, size_t size) {
    return size == 0U || data[0] < 255U;
}

/* Where each stream of tokens is. All but the last have their size in front of them. */
static bool find_tokens(tab_lossy_head *h, const uint8_t *data, size_t size) {
    const size_t sizes = (size_t)(h->parts - 1U) * 3U;
    if (size <= sizes) {
        return false;
    }
    const uint8_t *at = data + sizes;
    size -= sizes;
    for (uint32_t i = 0; i < h->parts; ++i) {
        const size_t said = (i + 1U < h->parts) ? number_at(data + (size_t)i * 3U) : size;
        const size_t length = (said < size) ? said : size;
        if (i < h->down && !begins_well(at, length)) { /* no row uses the others */
            return false;
        }
        h->tokens[i] = tab_bools_open(at, length);
        at += length;
        size -= length;
    }
    return true;
}

bool tab_lossy_read_head(const uint8_t *data, size_t size, tab_lossy_head *h) {
    uint32_t width;
    uint32_t height;
    if (size < TAB_LOSSY_START || !read_size(data, &width, &height)) {
        return false;
    }
    h->across = (width + 15U) / 16U;
    h->down = (height + 15U) / 16U;
    const size_t first = number_at(data) >> 5U;
    data += TAB_LOSSY_START;
    size -= TAB_LOSSY_START;
    if (first > size || !begins_well(data, first)) {
        return false;
    }
    h->modes = tab_bools_open(data, first);
    tab_bools *b = &h->modes;
    (void)tab_bools_number(b, 2); /* what the colours mean, which has one value, and whether sums stay within bytes */
    changes c;
    read_segments(h, b, &c);
    read_limits(h, b, &c);
    h->parts = 1U << tab_bools_number(b, 2);
    if (!find_tokens(h, data + first, size - first)) {
        return false;
    }
    read_steps(h, b, &c);
    (void)tab_bools_flag(b); /* whether chances last beyond this picture */
    read_chances(h, b);
    h->has_empty = tab_bools_flag(b);
    h->empty_chance = h->has_empty ? (uint8_t)tab_bools_number(b, 8) : 0U;
    return !tab_bools_are_over(b);
}
