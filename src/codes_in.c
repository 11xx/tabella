#include "codes_in.h"

#include <stdlib.h>
#include <string.h>

enum {
    MOST_BITS = 15,
    LENGTH_CODES = 19,
    LENGTH_CODE_BITS = 7, /* the longest code of a code length */
    MOST_SYMBOLS = TAB_FIRST_CACHED + (1 << TAB_MOST_CACHE_BITS),
};

tab_in tab_in_refilled_at_end(tab_in in) {
    if (in.last == NULL) {
        const size_t left = (size_t)(in.end - in.next);
        memcpy(in.tail, in.next, left);
        memset(in.tail + left, 0, TAB_TAIL - left);
        in.next = in.tail;
        in.last = in.tail + left;
        in.end = in.tail + TAB_TAIL;
    } else {
        in.next = in.end - 8; /* there are only zeros, and more of them were taken than are held */
    }
    tab_in_refill(&in);
    return in;
}

/* The symbols that a code has, in rising order, and how long their codes are. */
typedef struct lengths {
    uint32_t used;
    uint32_t count[MOST_BITS + 1]; /* of symbols with this length */
    uint16_t symbol[MOST_SYMBOLS];
    uint8_t bits[MOST_SYMBOLS];
} lengths;

static inline void add_symbol(lengths *l, uint32_t symbol, uint32_t bits) {
    l->symbol[l->used] = (uint16_t)symbol;
    l->bits[l->used++] = (uint8_t)bits;
    l->count[bits] += 1U;
}

static tab_result make_room(tab_groups *g, uint32_t more) {
    if (g->room - g->used >= more) {
        return TAB_FINE;
    }
    const uint64_t room = (uint64_t)g->room * 2U + more;
    if (room > UINT32_MAX || room * sizeof *g->parts > g->most) { /* the old ones are still there for a while */
        return TAB_FULL;
    }
    uint32_t *parts = realloc(g->parts, (size_t)room * sizeof *parts);
    if (parts == NULL) {
        return TAB_NO_MEMORY;
    }
    g->parts = parts;
    g->most = g->most + g->room * sizeof *parts - (size_t)room * sizeof *parts;
    g->room = (uint32_t)room;
    return TAB_FINE;
}

/* A code of so many bits is kept with its first bit lowest. This is the one that follows. */
static inline uint32_t next_code(uint32_t code, uint32_t bits) {
    uint32_t bit = 1U << (bits - 1U);
    while ((code & bit) != 0U) {
        code ^= bit;
        bit >>= 1U;
    }
    return code | bit;
}

/* What an entry says of a length or a distance: the two bits that lead its value, and how many follow. */
static inline uint32_t prefix_of(uint32_t symbol) {
    return (symbol < 4U) ? symbol : (2U + (symbol & 1U)) | (symbol - 2U) >> 1U << 2U;
}

static inline uint32_t entry_of(tab_code code, uint32_t symbol, uint32_t bits) {
    if (code == TAB_GREEN_CODE && symbol >= TAB_FIRST_LENGTH) {
        symbol = (symbol >= TAB_FIRST_CACHED) ? symbol - TAB_FIRST_CACHED + TAB_KEPT_CACHED
                                              : prefix_of(symbol - TAB_FIRST_LENGTH) + TAB_FIRST_LENGTH;
    } else if (code == TAB_DISTANCE_CODE) {
        symbol = prefix_of(symbol);
    }
    return symbol << TAB_ENTRY_SHIFT | bits;
}

/* Sorts the symbols by the lengths of their codes. False unless these use up all bits. */
static bool sort(const lengths *l, uint32_t *longest, uint16_t *sorted) {
    uint32_t place[MOST_BITS + 2] = {0};
    uint32_t space = 0;
    for (uint32_t bits = 1; bits <= MOST_BITS; ++bits) {
        space += l->count[bits] << (MOST_BITS - bits);
        *longest = (l->count[bits] != 0U) ? bits : *longest;
        place[bits + 1U] = place[bits] + l->count[bits];
    }
    if (space != 1U << MOST_BITS) {
        return false;
    }
    for (uint32_t i = 0; i < l->used; ++i) {
        sorted[place[l->bits[i]]++] = l->symbol[i];
    }
    return true;
}

typedef struct table {
    void *entries; /* of 4 bytes for green, and of 2 for the others */
    uint32_t bits;
    bool is_wide;
} table;

static inline void put(const table *t, uint32_t at, uint32_t entry) {
    if (t->is_wide) {
        ((uint32_t *)t->entries)[at] = entry;
    } else {
        ((uint16_t *)t->entries)[at] = (uint16_t)entry;
    }
}

/* Repeats the first count entries until the table is full. */
static void repeat(const table *t, uint32_t count, uint32_t end) {
    const size_t size = t->is_wide ? 4U : 2U;
    for (; count < end; count *= 2U) {
        memcpy((uint8_t *)t->entries + count * size, t->entries, count * size);
    }
}

/* Fills parts with the codes from sorted[n] on, which are longer than the table looks. */
static tab_result build_parts(tab_groups *g, tab_group *o, tab_code code, const table *t, const lengths *l,
                              uint32_t longest, const uint16_t *sorted, uint32_t n, uint32_t next) {
    const uint32_t deeper = longest - t->bits;
    const uint32_t left = l->used - n;
    const uint32_t most = (left < 1U << t->bits) ? left : 1U << t->bits;
    const tab_result result = make_room(g, most << deeper);
    if (result != TAB_FINE) {
        return result;
    }
    o->first_part[code] = g->used;
    o->part_bits[code] = (uint8_t)deeper;
    uint32_t *part = g->parts + g->used;
    const uint32_t mask = (1U << t->bits) - 1U;
    uint32_t begin = UINT32_MAX; /* the bits that lead to the part being filled */
    uint32_t parts = 0;
    for (uint32_t bits = t->bits + 1U; bits <= longest; ++bits) {
        for (uint32_t i = 0; i < l->count[bits]; ++i) {
            if ((next & mask) != begin) {
                begin = next & mask;
                put(t, begin, parts << TAB_ENTRY_SHIFT | TAB_ENTRY_GOES_ON);
                part = g->parts + g->used + (parts++ << deeper);
            }
            const uint32_t entry = entry_of(code, sorted[n++], bits);
            for (uint32_t k = next >> t->bits; k < 1U << deeper; k += 1U << (bits - t->bits)) {
                part[k] = entry;
            }
            next = (n < l->used) ? next_code(next, bits) : 0U;
        }
    }
    g->used += parts << deeper;
    return TAB_FINE;
}

/* Makes the table of a code, which has to use up all bits or have only one symbol. */
static tab_result build(tab_groups *g, tab_group *o, tab_code code, const table *t, const lengths *l) {
    if (l->used == 1U) {
        const uint32_t entry = entry_of(code, l->symbol[0], 0);
        for (uint32_t i = 0; t->is_wide && i < 1U << t->bits; ++i) {
            ((uint32_t *)t->entries)[i] = entry;
        }
        for (uint32_t i = 0; !t->is_wide && i < 1U << t->bits; ++i) {
            ((uint16_t *)t->entries)[i] = (uint16_t)entry;
        }
        return TAB_FINE;
    }
    uint16_t sorted[MOST_SYMBOLS];
    uint32_t longest = 0;
    if (!sort(l, &longest, sorted)) {
        return TAB_BROKEN;
    }
    uint32_t n = 0;
    uint32_t next = 0;
    uint32_t filled = 1;
    for (uint32_t bits = 1; bits <= t->bits; ++bits) {
        if (n > 0U) {
            repeat(t, filled, filled * 2U);
        }
        filled *= 2U;
        for (uint32_t i = 0; i < l->count[bits]; ++i) {
            put(t, next, entry_of(code, sorted[n++], bits));
            if (n == l->used) {
                repeat(t, filled, 1U << t->bits);
                return TAB_FINE;
            }
            next = next_code(next, bits);
        }
    }
    return build_parts(g, o, code, t, l, longest, sorted, n, next);
}

static tab_result read_lengths(tab_in *in, lengths *l, uint32_t symbols) {
    static const uint8_t order[LENGTH_CODES] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8_t small[LENGTH_CODES] = {0};
    const uint32_t listed = 4U + tab_in_take(in, 4);
    for (uint32_t i = 0; i < listed; ++i) {
        small[order[i]] = (uint8_t)tab_in_take(in, 3);
    }
    for (uint32_t s = 0; s < LENGTH_CODES; ++s) {
        if (small[s] != 0U) {
            add_symbol(l, s, small[s]);
        }
    }
    uint32_t most = symbols;
    if (tab_in_take(in, 1) != 0U) {
        const uint32_t bits = 2U + 2U * tab_in_take(in, 3);
        most = 2U + tab_in_take(in, bits);
        if (most > symbols) {
            return TAB_BROKEN;
        }
    }
    uint16_t entries[1 << LENGTH_CODE_BITS];
    const table t = {.entries = entries, .bits = LENGTH_CODE_BITS};
    if (l->used == 0U || build(NULL, NULL, TAB_RED_CODE, &t, l) != TAB_FINE) {
        return TAB_BROKEN;
    }
    l->used = 0;
    memset(l->count, 0, sizeof l->count);
    uint32_t before = 8;
    for (uint32_t s = 0; s < symbols && most > 0U; --most) {
        tab_in_refill(in);
        const uint32_t e = entries[in->held & ((1U << LENGTH_CODE_BITS) - 1U)];
        tab_in_drop(in, e & TAB_ENTRY_BITS);
        const uint32_t item = e >> TAB_ENTRY_SHIFT;
        if (item < 16U) {
            if (item != 0U) {
                add_symbol(l, s, item);
                before = item;
            }
            s += 1U;
            continue;
        }
        const uint32_t repeats = (item == 16U)   ? 3U + tab_in_take(in, 2)
                                 : (item == 17U) ? 3U + tab_in_take(in, 3)
                                                 : 11U + tab_in_take(in, 7);
        if (repeats > symbols - s) {
            return TAB_BROKEN;
        }
        for (uint32_t i = 0; item == 16U && i < repeats; ++i) {
            add_symbol(l, s + i, before);
        }
        s += repeats;
    }
    return (l->used != 0U) ? TAB_FINE : TAB_BROKEN;
}

static tab_result read_code(tab_groups *g, tab_group *o, tab_code code, tab_in *in, uint32_t symbols, const table *t) {
    lengths l;
    l.used = 0;
    memset(l.count, 0, sizeof l.count);
    if (tab_in_take(in, 1) == 0U) {
        const tab_result result = read_lengths(in, &l, symbols);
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
        add_symbol(&l, (first < second) ? first : second, 1);
        if (first != second) {
            add_symbol(&l, (first < second) ? second : first, 1);
        }
    }
    return tab_in_is_over(in) ? TAB_BROKEN : build(g, o, code, t, &l);
}

/* The only symbol of a code, or more than a byte when it has several. */
static inline uint32_t only_symbol(const uint16_t *entries) {
    const bool is_only = (entries[0] & (TAB_ENTRY_BITS | TAB_ENTRY_GOES_ON)) == 0U;
    return is_only ? (uint32_t)entries[0] >> TAB_ENTRY_SHIFT : 256U;
}

static tab_result read_group(tab_groups *g, tab_group *o, tab_in *in, uint32_t greens) {
    const uint32_t symbols[TAB_CODES] = {greens, 256, 256, 256, TAB_DISTANCE_SYMBOLS};
    const table tables[TAB_CODES] = {
        {.entries = o->green, .bits = TAB_GREEN_BITS, .is_wide = true},
        {.entries = o->red, .bits = TAB_BYTE_BITS},
        {.entries = o->blue, .bits = TAB_BYTE_BITS},
        {.entries = o->alpha, .bits = TAB_BYTE_BITS},
        {.entries = o->distance, .bits = TAB_DISTANCE_BITS},
    };
    for (uint32_t code = 0; code < TAB_CODES; ++code) {
        const tab_result result = read_code(g, o, (tab_code)code, in, symbols[code], &tables[code]);
        if (result != TAB_FINE) {
            return result;
        }
    }
    const uint32_t red = only_symbol(o->red);
    const uint32_t blue = only_symbol(o->blue);
    const uint32_t alpha = only_symbol(o->alpha);
    o->has_one_alpha = alpha < 256U;
    o->is_green_only = o->has_one_alpha && red < 256U && blue < 256U;
    o->rest = (o->has_one_alpha ? alpha << 24U : 0U) | (o->is_green_only ? red << 16U | blue : 0U);
    return TAB_FINE;
}

tab_result tab_groups_read(tab_groups *g, tab_in *in, uint32_t listed, const uint32_t *places, uint32_t count,
                           uint32_t cache_bits) {
    const bool has_unused = places != NULL && count < listed;
    const size_t size = ((size_t)count + (has_unused ? 1U : 0U)) * sizeof *g->at;
    if (size > g->most) {
        return TAB_FULL;
    }
    g->at = malloc(size);
    if (g->at == NULL) {
        return TAB_NO_MEMORY;
    }
    g->count = count;
    g->most -= size;
    const uint32_t greens = TAB_FIRST_CACHED + ((cache_bits != 0U) ? 1U << cache_bits : 0U);
    for (uint32_t i = 0; i < listed; ++i) {
        const uint32_t place = (places != NULL) ? places[i] : i;
        const uint32_t used = g->used;
        const tab_result result = read_group(g, &g->at[(place < count) ? place : count], in, greens);
        if (result != TAB_FINE) {
            return result;
        }
        g->used = (place < count) ? g->used : used;
    }
    return TAB_FINE;
}

void tab_groups_free(tab_groups *g) {
    free(g->at);
    free(g->parts);
    *g = (tab_groups){0};
}
