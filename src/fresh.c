#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE /* for what follows, which is not in POSIX */
#endif

#include "fresh.h"

#include <stdlib.h>

#if defined(__linux__)
#include <sys/mman.h>
#endif

enum {
    PAGE = 1 << 16, /* no system has larger ones for all memory */
    LARGE_PAGE = 1 << 21,
};

bool tab_is_fresh(const uint8_t *p, size_t size) {
#if defined(__linux__) && defined(MADV_POPULATE_WRITE)
    unsigned char is_there = 1;
    const uint8_t *middle = p + size / 2U;
    middle += -(uintptr_t)middle % PAGE;
    return size >= 4U * PAGE && mincore((void *)(uintptr_t)middle, 1, &is_there) == 0 && (is_there & 1U) == 0U;
#else
    (void)p, (void)size;
    return false;
#endif
}

void *tab_large_open(size_t size, void **memory) {
#if defined(__linux__)
    if (size >= LARGE_PAGE / 2U) {
        size = (size + LARGE_PAGE - 1U) & ~(size_t)(LARGE_PAGE - 1);
        *memory = malloc(size + LARGE_PAGE);
        return (*memory != NULL) ? (uint8_t *)*memory + -(uintptr_t)*memory % LARGE_PAGE : NULL;
    }
#endif
    *memory = malloc(size);
    return *memory;
}

void tab_freshen(uint8_t *p, size_t size) {
#if defined(__linux__) && defined(MADV_POPULATE_WRITE)
    const size_t skipped = -(uintptr_t)p % PAGE;
    if (size >= skipped + PAGE) {
        (void)madvise(p + skipped, (size - skipped) & ~(size_t)(PAGE - 1), MADV_POPULATE_WRITE);
    }
#else
    (void)p, (void)size;
#endif
}
