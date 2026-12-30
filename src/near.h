#ifndef TAB_NEAR_H
#define TAB_NEAR_H

#include <stdint.h>

enum {
    TAB_NEAR_CODES = 120, /* distances that stand for a pixel close by, as columns to the left and rows up */
};

extern const int8_t tab_near[TAB_NEAR_CODES][2];

#endif
