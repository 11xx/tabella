#ifndef TAB_LOSSY_TABLES_H
#define TAB_LOSSY_TABLES_H

#include <stdint.h>

enum {
    TAB_TOKEN_CHANCES = 11, /* one for each fork on the way to a token */
    TAB_BLOCK_MODES = 10,
};

/* Numbers that RFC 6386 gives. A chance is that of a 0, in 256ths. */

/* By the kind of block, band of the coefficient and what is around it. */
extern const uint8_t tab_lossy_usual_chances[4][8][3][TAB_TOKEN_CHANCES];
/* That one of those stays as it is. */
extern const uint8_t tab_lossy_change_chances[4][8][3][TAB_TOKEN_CHANCES];
/* For the mode of a small block, by the modes above and to the left. */
extern const uint8_t tab_lossy_mode_chances[TAB_BLOCK_MODES][TAB_BLOCK_MODES][TAB_BLOCK_MODES - 1];
/* What the first coefficient of a block and the other ones are multiplied with, by quality. */
extern const uint8_t tab_lossy_first_steps[128];
extern const uint16_t tab_lossy_other_steps[128];

#endif
