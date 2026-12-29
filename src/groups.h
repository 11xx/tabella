#ifndef WT_GROUPS_H
#define WT_GROUPS_H

#include "codes_out.h"
#include "pool.h"

enum {
    WT_TRAITS = 64,
    WT_MOST_GROUPS = 24,
};

/* What the symbols of a tile are like, in few numbers. */
typedef struct wt_traits {
    uint16_t of[WT_TRAITS];
} wt_traits;

/* Sorts tiles into groups that shall share their codes. Returns how many there are; 0 without memory. */
uint32_t wt_groups_sort(wt_pool *pool, const wt_traits *traits, uint32_t tiles, uint8_t *group);

/* Joins groups as long as that saves bits, and says what each is called then. Returns how many are left. */
uint32_t wt_groups_join(wt_pool *pool, wt_counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed);

bool wt_traits_are_empty(const wt_traits *t);

void wt_counts_add(wt_counts *to, const wt_counts *from, uint32_t greens);

#endif
