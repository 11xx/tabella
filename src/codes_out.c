#include "codes_out.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum {
    CODE_LENGTHS = 19,
    MOST_BITS = 15,
    MOST_SMALL_BITS = 7,
    LONGEST = 10, /* codes are tried whose longest length is less */
    SLACK = 4, /* neighbours count the same up to twice the least of them */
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
    uint32_t even[TAB_GREENS];
    tab_prefix_code other[TAB_GREENS];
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

/* The code of the lengths of another one. */
typedef struct length_code {
    tab_prefix_code small[CODE_LENGTHS];
    uint32_t count; /* items */
    uint32_t listed; /* lengths of small that are written */
    uint32_t half; /* so many pairs of bits say how many items there are, or HAS_ALL */
    uint32_t bits; /* that all of it takes */
    bool is_single; /* there is only one kind of item, which takes no bits */
} length_code;

enum {
    HAS_ALL = 8, /* the lengths go on to the last symbol, so that nobody has to say how many there are */
};

static const uint8_t length_order[CODE_LENGTHS] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

/* Plans how the lengths of a code are written, up to a symbol. */
static length_code plan_part(const tab_prefix_code *code, uint32_t symbols, uint32_t last, room *r) {
    length_code l = {.count = list_lengths(code, last, r->items), .half = HAS_ALL};
    uint32_t often[CODE_LENGTHS] = {0};
    for (uint32_t i = 0; i < l.count; ++i) {
        often[r->items[i].symbol] += 1U;
        l.bits += r->items[i].extra_bits;
    }
    tab_prefix_assign_lengths(often, CODE_LENGTHS, MOST_SMALL_BITS, l.small, scratch_in(r));
    l.is_single = often[r->items[0].symbol] == l.count;
    if (l.is_single) {
        l.small[r->items[0].symbol].len = 1;
    }
    tab_prefix_assign_bits(l.small, CODE_LENGTHS);
    l.listed = CODE_LENGTHS;
    while (l.listed > 4U && l.small[length_order[l.listed - 1U]].len == 0U) {
        l.listed -= 1U;
    }
    for (uint32_t s = 0; s < CODE_LENGTHS && !l.is_single; ++s) {
        l.bits += often[s] * l.small[s].len;
    }
    l.bits += 6U + 3U * l.listed;
    if (last < symbols) {
        /* There are at least two items: a code of one symbol from 256 on has a gap before it. */
        for (l.half = 0; l.count - 2U >= 1U << (2U + 2U * l.half);) {
            l.half += 1U;
        }
        l.bits += 5U + 2U * l.half;
    }
    return l;
}

static length_code plan_lengths(const tab_prefix_code *code, uint32_t symbols, uint32_t *last, room *r) {
    uint32_t end = symbols;
    while (code[end - 1U].len == 0U) {
        end -= 1U;
    }
    const length_code all = plan_part(code, symbols, symbols, r);
    const length_code some = plan_part(code, symbols, end, r);
    const bool takes_all = all.bits <= some.bits || some.count < 2U;
    *last = takes_all ? symbols : end;
    return takes_all ? all : some;
}

static void write_lengths(tab_bits *b, const tab_prefix_code *code, uint32_t symbols, room *r) {
    uint32_t last;
    const length_code l = plan_lengths(code, symbols, &last, r);
    (void)list_lengths(code, last, r->items);
    tab_bits_put(b, (l.listed - 4U) << 1U, 5);
    for (uint32_t s = 0; s < l.listed; ++s) {
        tab_bits_put(b, l.small[length_order[s]].len, 3);
    }
    if (l.half == HAS_ALL) {
        tab_bits_put(b, 0, 1);
    } else {
        tab_bits_put(b, 1U | l.half << 1U | (l.count - 2U) << 4U, 6U + 2U * l.half);
    }
    for (uint32_t i = 0; i < l.count; ++i) {
        const tab_prefix_code c = l.small[r->items[i].symbol];
        const uint32_t len = l.is_single ? 0U : c.len;
        tab_bits_put(b, (uint64_t)c.bits | (uint64_t)r->items[i].extra << len, len + r->items[i].extra_bits);
    }
}

/* Bits for all that is written with a code, and for the code. */
static uint64_t bits_with(const tab_prefix_code *code, const uint32_t *n, uint32_t symbols, room *r) {
    uint32_t last;
    uint64_t bits = plan_lengths(code, symbols, &last, r).bits;
    for (uint32_t s = 0; s < symbols; ++s) {
        bits += (uint64_t)n[s] * code[s].len;
    }
    return bits;
}

/* Lets neighbours that occur about as often count the same, so that their lengths can be written as runs. */
static void even_out(const uint32_t *n, uint32_t symbols, uint32_t slack, uint32_t *out) {
    for (uint32_t s = 0; s < symbols;) {
        uint32_t end = s + 1U;
        if (n[s] == 0U) {
            out[s++] = 0;
            continue;
        }
        uint64_t sum = n[s];
        uint32_t least = n[s];
        uint32_t most = n[s];
        while (end < symbols && n[end] != 0U) {
            const uint32_t low = (n[end] < least) ? n[end] : least;
            const uint32_t high = (n[end] > most) ? n[end] : most;
            if ((uint64_t)high * 4U > (uint64_t)low * (4U + slack) + 4U) {
                break;
            }
            least = low;
            most = high;
            sum += n[end++];
        }
        const uint32_t mean = (uint32_t)((sum + (end - s) / 2U) / (end - s));
        for (; s < end; ++s) {
            out[s] = (mean == 0U) ? 1U : mean;
        }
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
    uint32_t all = 0;
    uint32_t longest = 0;
    for (uint32_t s = 0; s < symbols; ++s) {
        all += n[s] != 0U;
        longest = (code[s].len > longest) ? code[s].len : longest;
    }
    uint64_t least = bits_with(code, n, symbols, r);
    even_out(n, symbols, SLACK, r->even);
    tab_prefix_assign_lengths(r->even, symbols, MOST_BITS, r->other, scratch_in(r));
    const uint64_t bits_even = bits_with(r->other, n, symbols, r);
    if (bits_even < least) {
        least = bits_even;
        memcpy(code, r->other, symbols * sizeof *code);
    }
    for (uint32_t most = (longest < LONGEST) ? longest - 1U : LONGEST - 1U; most > 3U && all <= 1U << most; --most) {
        tab_prefix_assign_lengths(n, symbols, most, r->other, scratch_in(r));
        const uint64_t bits = bits_with(r->other, n, symbols, r);
        if (bits < least) {
            least = bits;
            memcpy(code, r->other, symbols * sizeof *code);
        } else {
            break;
        }
    }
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
