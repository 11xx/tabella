#ifndef TAB_LITTLE_H
#define TAB_LITTLE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Numbers that are copied to or from memory have their lowest byte first there, on all machines. These turn one that
 * was just copied into what it stands for, and one that is about to be copied into what has to be copied.
 */
static inline uint32_t tab_little32(uint32_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(v);
#else
    return v;
#endif
}

static inline uint64_t tab_little64(uint64_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap64(v);
#else
    return v;
#endif
}

/* The same for pixels in their place, which are numbers here and bytes of blue, green, red and alpha there. */
static inline void tab_little_pixels(uint32_t *pixels, size_t count) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    for (size_t i = 0; i < count; ++i) {
        pixels[i] = tab_little32(pixels[i]);
    }
#else
    (void)pixels;
    (void)count;
#endif
}

#endif
