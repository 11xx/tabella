#include "codes_out.h"

#include <string.h>

enum {
    CODE_LENGTHS = 19,
    MOST_BITS = 15,
    MOST_SMALL_BITS = 7,
    REPEAT = 16, /* the length before, 3 to 6 times */
    SHORT_GAP = 17, /* 3 to 10 zeros */
    LONG_GAP = 18, /* 11 to 138 */
};

/* A length or a run of them. */
typedef struct item {
    uint8_t symbol, extra, extra_bits;
} item;

typedef struct room {
    uint64_t leaves[TAB_GREENS], weight[TAB_GREENS];
    uint16_t parent[2 * TAB_GREENS], depth[2 * TAB_GREENS];
    item items[TAB_GREENS];
} room;

static tab_prefix_scratch scratch_in(room *r) {
    return (tab_prefix_scratch){.leaves = r->leaves, .weight = r->weight, .parent = r->parent, .depth = r->depth};
}

/* One or two symbols below 256, said directly. */
static void write_simply(tab_bits *b, const uint32_t *used, uint32_t count, tab_prefix_code *code) {
    const uint32_t is_wide = used[0] > 1U;
    tab_bits_put(b, 1U | (count - 1U) << 1U | is_wide << 2U, 3);
    tab_bits_put(b, used[0], (is_wide != 0U) ? 8 : 1);
    if (count == 2U) {
        tab_bits_put(b, used[1], 8);
        code[used[0]] = (tab_prefix_code){.bits = 0, .len = 1};
        code[used[1]] = (tab_prefix_code){.bits = 1, .len = 1};
    }
}

static uint32_t list_lengths(const tab_prefix_code *code, uint32_t symbols, item *items) {
    uint32_t count = 0;
    uint32_t before = 8;
    for (uint32_t s = 0; s < symbols;) {
        const uint32_t len = code[s].len;
        uint32_t run = 1;
        while (s + run < symbols && code[s + run].len == len) {
            run += 1U;
        }
        s += run;
        if (len != 0U && len != before) {
            items[count++] = (item){.symbol = (uint8_t)len};
            before = len;
            run -= 1U;
        }
        while (run >= 3U) {
            const uint32_t most = (len != 0U) ? 6U : 138U;
            const uint32_t part = (run < most) ? run : most;
            if (len != 0U) {
                items[count++] = (item){REPEAT, (uint8_t)(part - 3U), 2};
            } else if (part <= 10U) {
                items[count++] = (item){SHORT_GAP, (uint8_t)(part - 3U), 3};
            } else {
                items[count++] = (item){LONG_GAP, (uint8_t)(part - 11U), 7};
            }
            run -= part;
        }
        for (; run > 0U; --run) {
            items[count++] = (item){.symbol = (uint8_t)len};
        }
    }
    return count;
}

static void write_lengths(tab_bits *b, const tab_prefix_code *code, uint32_t symbols, room *r) {
    static const uint8_t order[CODE_LENGTHS] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint32_t last = symbols;
    while (code[last - 1U].len == 0U) {
        last -= 1U;
    }
    const uint32_t count = list_lengths(code, last, r->items);
    uint32_t often[CODE_LENGTHS] = {0};
    for (uint32_t i = 0; i < count; ++i) {
        often[r->items[i].symbol] += 1U;
    }
    tab_prefix_code small[CODE_LENGTHS];
    tab_prefix_assign_lengths(often, CODE_LENGTHS, MOST_SMALL_BITS, small, scratch_in(r));
    const bool is_single = often[r->items[0].symbol] == count;
    if (is_single) {
        small[r->items[0].symbol].len = 1;
    }
    tab_prefix_assign_bits(small, CODE_LENGTHS);
    uint32_t listed = CODE_LENGTHS;
    while (listed > 4U && small[order[listed - 1U]].len == 0U) {
        listed -= 1U;
    }
    tab_bits_put(b, (listed - 4U) << 1U, 5);
    for (uint32_t s = 0; s < listed; ++s) {
        tab_bits_put(b, small[order[s]].len, 3);
    }
    /* How many items there are, which is at least two: a code of one symbol from 256 on has a gap before it. */
    uint32_t half = 0;
    while (count - 2U >= 1U << (2U + 2U * half)) {
        half += 1U;
    }
    tab_bits_put(b, 1U | half << 1U | (count - 2U) << 4U, 6U + 2U * half);
    for (uint32_t i = 0; i < count; ++i) {
        const tab_prefix_code c = small[r->items[i].symbol];
        const uint32_t len = is_single ? 0U : c.len;
        tab_bits_put(b, (uint64_t)c.bits | (uint64_t)r->items[i].extra << len, len + r->items[i].extra_bits);
    }
}

static void write_code(tab_bits *b, const uint32_t *n, uint32_t symbols, tab_prefix_code *code, room *r) {
    uint32_t used[3] = {0};
    uint32_t kinds = 0;
    for (uint32_t s = 0; s < symbols && kinds < 3U; ++s) {
        if (n[s] != 0U) {
            used[kinds++] = s;
        }
    }
    memset(code, 0, symbols * sizeof *code);
    if (kinds <= 2U && used[0] < 256U && used[1] < 256U) {
        write_simply(b, used, (kinds == 2U) ? 2U : 1U, code);
        return;
    }
    if (kinds == 1U) {
        code[used[0]].len = 1;
        write_lengths(b, code, symbols, r);
        code[used[0]].len = 0;
        return;
    }
    tab_prefix_assign_lengths(n, symbols, MOST_BITS, code, scratch_in(r));
    tab_prefix_assign_bits(code, symbols);
    write_lengths(b, code, symbols, r);
}

void tab_codes_write(tab_out *o, const tab_counts *c, uint32_t greens, tab_codes *k) {
    room r;
    /* A length takes at most 7 bits and 7 more, which few of them do. */
    if (!tab_out_reserve(o, 2U * sizeof(tab_codes) / sizeof(tab_prefix_code))) {
        return;
    }
    write_code(&o->bits, c->green, greens, k->green, &r);
    write_code(&o->bits, c->red, 256, k->red, &r);
    write_code(&o->bits, c->blue, 256, k->blue, &r);
    write_code(&o->bits, c->alpha, 256, k->alpha, &r);
    write_code(&o->bits, c->distance, TAB_DISTANCE_SYMBOLS, k->distance, &r);
}
