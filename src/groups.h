#ifndef TAB_GROUPS_H
#define TAB_GROUPS_H

#include "codes_out.h"
#include "pool.h"

enum {
    TAB_TRAITS = 64,
    TAB_MOST_GROUPS = 24,
};

/* What the symbols of a tile are like, in few numbers. */
typedef struct tab_traits {
    uint16_t of[TAB_TRAITS];
} tab_traits;

/* Sorts tiles into groups that shall share their codes. Returns how many there are; 0 without memory. */
uint32_t tab_groups_sort(tab_pool *pool, const tab_traits *traits, uint32_t tiles, uint8_t *group);

/* Joins groups as long as that saves bits, and says what each is called then. Returns how many are left. */
uint32_t tab_groups_join(tab_pool *pool, tab_counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed);

bool tab_traits_are_empty(const tab_traits *t);

void tab_counts_add(tab_counts *to, const tab_counts *from, uint32_t greens);

#endif
