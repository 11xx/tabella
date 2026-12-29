#ifndef WT_NEAR_H
#define WT_NEAR_H

#include <stdint.h>

enum {
    WT_NEAR_CODES = 120, /* distances that stand for a pixel close by, as columns to the left and rows up */
};

extern const int8_t wt_near[WT_NEAR_CODES][2];

#endif
