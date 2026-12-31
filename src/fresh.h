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

/* Asks for memory without a change to what is there. Another thread may write there at the same time. */
void tab_freshen(uint8_t *p, size_t size);

#endif
