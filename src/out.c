#include "out.h"

#include <stdlib.h>

enum {
    SPARE = 16, /* bytes behind the last bit that writing may touch */
};

bool tab_out_reserve(tab_out *o, size_t bytes) {
    if (o->has_failed) {
        return false;
    }
    const size_t used = tab_out_size(o);
    if (o->room - used >= bytes + SPARE && o->start != NULL) {
        return true;
    }
    const uint64_t room = (uint64_t)o->room + o->room / 2U + bytes + SPARE; /* may be more than 32 bits can say */
    uint8_t *start = (room <= SIZE_MAX) ? realloc(o->start, (size_t)room) : NULL;
    if (start == NULL) {
        o->has_failed = true;
        return false;
    }
    o->start = start;
    o->room = (size_t)room;
    o->bits.next = start + used;
    return true;
}

void tab_out_align(tab_out *o) {
    if (!o->has_failed && o->bits.count != 0U) {
        tab_bits_put(&o->bits, 0, 8U - o->bits.count);
    }
}

void tab_out_bytes(tab_out *o, const void *from, size_t size) {
    if (tab_out_reserve(o, size)) {
        memcpy(o->bits.next, from, size);
        o->bits.next += size;
    }
}

void tab_out_number(tab_out *o, uint32_t number, uint32_t bytes) {
    if (tab_out_reserve(o, bytes)) {
        tab_bits_put(&o->bits, number, bytes * 8U);
    }
}

void tab_out_append(tab_out *o, const uint8_t *from, uint64_t count) {
    if (!tab_out_reserve(o, (size_t)(count / 8U) + 1U)) {
        return;
    }
    uint64_t word;
    for (; count >= 56U; count -= 56U, from += 7) {
        memcpy(&word, from, 8);
        tab_bits_put(&o->bits, tab_little64(word) & ((UINT64_C(1) << 56U) - 1U), 56);
    }
    memcpy(&word, from, 8);
    tab_bits_put(&o->bits, tab_little64(word) & ((UINT64_C(1) << count) - 1U), (uint32_t)count);
}
