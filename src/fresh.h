#ifndef TAB_FRESH_H
#define TAB_FRESH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TAB_FRESH_STEP = 1 << 18, /* bytes that are worth a step of their own */
};

/* Whether the system has yet to find memory for what p points to, which takes longer than to write there. */
bool tab_is_fresh(const uint8_t *p, size_t size);

/*
 * Memory for what is large and written to all over. It lies so that the system can find it in few large pages when it
 * has some. It is not asked to make them, which can take longer than all of the work. *memory is what to free, or null.
 */
void *tab_large_open(size_t size, void **memory);

/* Asks for memory without a change to what is there. Another thread may write there at the same time. */
void tab_freshen(uint8_t *p, size_t size);

#endif
