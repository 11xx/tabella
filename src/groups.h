#ifndef TAB_GROUPS_H
#define TAB_GROUPS_H

#include "codes_out.h"
#include "pool.h"

enum {
    TAB_TRAITS = 64,
    TAB_MOST_GROUPS = 24,
    TAB_PRICED_GROUPS = 32, /* room for so many, which vector code takes at once */
    TAB_FIRST_RED = TAB_GREENS,
    TAB_FIRST_BLUE = TAB_FIRST_RED + 256,
    TAB_FIRST_ALPHA = TAB_FIRST_BLUE + 256,
    TAB_FIRST_DISTANCE = TAB_FIRST_ALPHA + 256,
    TAB_ALL_SYMBOLS = TAB_FIRST_DISTANCE + TAB_DISTANCE_SYMBOLS,
};

/* What the symbols of a tile are like, in few numbers. */
typedef struct tab_traits {
    uint16_t of[TAB_TRAITS];
} tab_traits;

/* Sorts tiles into groups that shall share their codes. Returns how many there are; 0 without memory. */
uint32_t tab_groups_sort(tab_pool *pool, const tab_traits *traits, uint32_t tiles, uint8_t *group);

/*
 * Joins groups as long as that saves bits, and says what each is called then. Returns how many are left, of which each
 * has tokens.
 */
uint32_t tab_groups_join(tab_pool *pool, tab_counts *c, uint32_t groups, uint32_t greens, uint8_t *renamed);

/* What each symbol costs in each group, in 1/8 of a bit. Symbols of all five codes follow each other. */
typedef struct tab_group_prices {
    uint8_t of[TAB_ALL_SYMBOLS][TAB_PRICED_GROUPS];
} tab_group_prices;

void tab_groups_price(const tab_counts *c, uint32_t groups, uint32_t greens, tab_group_prices *prices);

/*
 * Gives each tile the group that is best for all of them in a row, from what each would cost in every group. Costs are
 * written over.
 */
void tab_groups_assign(uint32_t (*costs)[TAB_PRICED_GROUPS], uint32_t tiles, uint32_t groups, uint8_t *group);

bool tab_traits_are_empty(const tab_traits *t);

void tab_counts_add(tab_counts *to, const tab_counts *from, uint32_t greens);

#endif
