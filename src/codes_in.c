#include "codes_in.h"

#include <stdlib.h>
#include <string.h>

enum {
    MOST_BITS = 15,
    MOST_ROOT = 10,
    CODE_LENGTHS = 19,
    MOST_SYMBOLS = TAB_FIRST_CACHED + (1 << TAB_MOST_CACHE_BITS),
    LEAST_PAIRED = 1 << 12, /* pixels */
    MOST_ENTRIES = 1 << (MOST_BITS + 1), /* of a table: its root, and up to 32 for each of those entries */
};

static bool make_room(tab_groups *g, uint32_t more) {
    if (g->room - g->used >= more) {
        return true;
    }
    const uint64_t room = (uint64_t)g->room * 2U + more;
    if (room > UINT32_MAX || room * sizeof *g->entries > g->most) {
        return false;
    }
    uint32_t *entries = realloc(g->entries, (size_t)room * sizeof *entries);
    if (entries == NULL) {
        return false;
    }
    g->entries = entries;
    g->room = (uint32_t)room;
    return true;
}

static uint32_t reversed(uint32_t code, uint32_t bits) {
    uint32_t r = 0;
    for (uint32_t i = 0; i < bits; ++i) {
        r = r << 1U | (code >> i & 1U);
    }
    return r;
}

/* Makes a table from the lengths of a code, which has to use up all bits or have only one symbol. */
static tab_result build(tab_groups *g, const uint8_t *lengths, uint32_t symbols, tab_table *out) {
    uint32_t count[MOST_BITS + 2] = {0};
    for (uint32_t s = 0; s < symbols; ++s) {
        count[lengths[s]] += 1U;
    }
    const uint32_t used = symbols - count[0];
    count[0] = 0;
    uint32_t space = 0;
    uint32_t longest = 0;
    uint32_t place[MOST_BITS + 2] = {0};
    for (uint32_t bits = 1; bits <= MOST_BITS; ++bits) {
        space += count[bits] << (MOST_BITS - bits);
        longest = (count[bits] != 0U) ? bits : longest;
        place[bits + 1U] = place[bits] + count[bits];
    }
    if (used == 0U || (space != 1U << MOST_BITS && used != 1U)) {
        return TAB_BROKEN;
    }
    uint16_t sorted[MOST_SYMBOLS];
    for (uint32_t s = 0; s < symbols; ++s) {
        if (lengths[s] != 0U) {
            sorted[place[lengths[s]]++] = (uint16_t)s;
        }
    }
    const uint32_t root = (used == 1U) ? 0U : (longest < MOST_ROOT) ? longest : MOST_ROOT;
    if (!make_room(g, (longest > MOST_ROOT) ? MOST_ENTRIES : 1U << root)) {
        return TAB_FULL;
    }
    uint32_t *table = g->entries + g->used;
    *out = (tab_table){.first = g->used, .mask = (1U << root) - 1U, .root = root};
    if (used == 1U) {
        table[0] = (uint32_t)sorted[0] << 16U;
        g->used += 1U;
        return TAB_FINE;
    }
    uint32_t end = 1U << root;
    uint32_t code = 0;
    uint32_t n = 0;
    uint32_t bits = 1;
    for (; bits <= root; ++bits, code <<= 1U) {
        for (uint32_t i = 0; i < count[bits]; ++i, ++code) {
            const uint32_t entry = (uint32_t)sorted[n++] << 16U | bits;
            for (uint32_t k = reversed(code, bits); k <= out->mask; k += 1U << bits) {
                table[k] = entry;
            }
        }
    }
    uint32_t part = UINT32_MAX; /* the bits of the root that lead to the part being filled */
    uint32_t begin = 0;
    uint32_t deeper = 0;
    for (; bits <= longest; ++bits, code <<= 1U) {
        for (uint32_t i = 0; i < count[bits]; ++i, ++code) {
            const uint32_t from = reversed(code, bits);
            if ((from & out->mask) != part) {
                part = from & out->mask;
                deeper = bits - root;
                /* As many bits as fill the part with the codes that are left, shortest first. */
                int64_t left = (INT64_C(1) << deeper) - (count[bits] - i);
                while (left > 0) {
                    deeper += 1U;
                    left = left * 2 - count[root + deeper];
                }
                begin = end;
                end += 1U << deeper;
                table[part] = begin << 16U | deeper << 8U;
            }
            const uint32_t entry = (uint32_t)sorted[n++] << 16U | bits;
            for (uint32_t k = from >> root; k < 1U << deeper; k += 1U << (bits - root)) {
                table[begin + k] = entry;
            }
        }
    }
    g->used += end;
    return TAB_FINE;
}

static tab_result read_lengths(tab_groups *g, tab_in *in, uint8_t *lengths, uint32_t symbols) {
    static const uint8_t order[CODE_LENGTHS] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8_t small[CODE_LENGTHS] = {0};
    const uint32_t listed = 4U + tab_in_take(in, 4);
    for (uint32_t i = 0; i < listed; ++i) {
        small[order[i]] = (uint8_t)tab_in_take(in, 3);
    }
    uint32_t most = symbols;
    if (tab_in_take(in, 1) != 0U) {
        const uint32_t bits = 2U + 2U * tab_in_take(in, 3);
        most = 2U + tab_in_take(in, bits);
        if (most > symbols) {
            return TAB_BROKEN;
        }
    }
    const uint32_t used = g->used;
    tab_table t;
    const tab_result result = build(g, small, CODE_LENGTHS, &t);
    if (result != TAB_FINE) {
        return result;
    }
    g->used = used; /* the table is only needed here */
    uint8_t before = 8;
    for (uint32_t s = 0; s < symbols && most > 0U; --most) {
        tab_in_refill(in);
        const uint32_t item = tab_take_symbol(in, g->entries, t);
        if (item < 16U) {
            lengths[s++] = (uint8_t)item;
            before = (item != 0U) ? (uint8_t)item : before;
            continue;
        }
        const uint32_t repeats = (item == 16U)   ? 3U + tab_in_take(in, 2)
                                 : (item == 17U) ? 3U + tab_in_take(in, 3)
                                                 : 11U + tab_in_take(in, 7);
        if (repeats > symbols - s) {
            return TAB_BROKEN;
        }
        memset(lengths + s, (item == 16U) ? before : 0, repeats);
        s += repeats;
    }
    return TAB_FINE;
}

static tab_result read_code(tab_groups *g, tab_in *in, uint32_t symbols, tab_table *out) {
    uint8_t lengths[MOST_SYMBOLS] = {0};
    if (tab_in_take(in, 1) == 0U) {
        const tab_result result = read_lengths(g, in, lengths, symbols);
        if (result != TAB_FINE) {
            return result;
        }
    } else {
        const bool has_two = tab_in_take(in, 1) != 0U;
        const uint32_t first = tab_in_take(in, (tab_in_take(in, 1) != 0U) ? 8 : 1);
        const uint32_t second = has_two ? tab_in_take(in, 8) : first;
        if (first >= symbols || second >= symbols) {
            return TAB_BROKEN;
        }
        lengths[first] = 1;
        lengths[second] = 1;
    }
    return tab_in_is_over(in) ? TAB_BROKEN : build(g, lengths, symbols, out);
}

/* The symbol that bits begin with, and its length, or a length over most when they are too few to tell. */
static uint32_t look_up(const uint32_t *entries, tab_table t, uint32_t bits, uint32_t *length) {
    const uint32_t *table = entries + t.first;
    uint32_t e = table[bits & t.mask];
    const uint32_t deeper = e >> 8U & 255U;
    if (deeper != 0U) {
        e = table[(e >> 16U) + (bits >> t.root & ((1U << deeper) - 1U))];
    }
    *length = e & 255U;
    return e >> 16U;
}

/* Builds the table for red and blue together where there are enough pixels to pay for it. */
static void build_pairs(const uint32_t *entries, tab_group *g, uint32_t pixels) {
    if (pixels < LEAST_PAIRED || g->is_green_only || g->alpha.mask != 0U) {
        return;
    }
    uint32_t *pairs = calloc((size_t)1 << TAB_PAIR_BITS, sizeof *pairs);
    if (pairs == NULL) {
        return; /* it goes without */
    }
    for (uint32_t i = 0; i < 1U << TAB_PAIR_BITS; ++i) {
        uint32_t red_bits;
        uint32_t blue_bits;
        const uint32_t red = look_up(entries, g->red, i, &red_bits);
        if (red_bits < TAB_PAIR_BITS) {
            const uint32_t blue = look_up(entries, g->blue, i >> red_bits, &blue_bits);
            if (red_bits + blue_bits <= TAB_PAIR_BITS) {
                pairs[i] = red << 16U | blue | (red_bits + blue_bits) << 8U;
            }
        }
    }
    g->rest = entries[g->alpha.first] >> 16U << 24U;
    g->pairs = pairs;
}

tab_result tab_groups_read(tab_groups *g, tab_in *in, uint32_t count, uint32_t cache_bits, uint32_t pixels) {
    if (count > g->most / sizeof *g->at) {
        return TAB_FULL;
    }
    g->at = calloc(count, sizeof *g->at);
    if (g->at == NULL) {
        return TAB_FULL;
    }
    g->count = count;
    const uint32_t greens = TAB_FIRST_CACHED + ((cache_bits != 0U) ? 1U << cache_bits : 0U);
    for (uint32_t i = 0; i < count; ++i) {
        tab_group *o = &g->at[i];
        tab_table *const tables[] = {&o->green, &o->red, &o->blue, &o->alpha, &o->distance};
        const uint32_t symbols[] = {greens, 256, 256, 256, TAB_DISTANCE_SYMBOLS};
        for (int t = 0; t < 5; ++t) {
            const tab_result result = read_code(g, in, symbols[t], tables[t]);
            if (result != TAB_FINE) {
                return result;
            }
        }
        o->is_green_only = o->red.mask == 0U && o->blue.mask == 0U && o->alpha.mask == 0U;
        if (o->is_green_only) {
            o->rest = (g->entries[o->red.first] >> 16U) << 16U | g->entries[o->blue.first] >> 16U |
                      (g->entries[o->alpha.first] >> 16U) << 24U;
        }
        build_pairs(g->entries, o, pixels / count);
    }
    return TAB_FINE;
}

void tab_groups_free(tab_groups *g) {
    for (uint32_t i = 0; i < g->count; ++i) {
        free(g->at[i].pairs);
    }
    free(g->at);
    free(g->entries);
    *g = (tab_groups){0};
}
