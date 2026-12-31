#ifndef TAB_LOSSY_PREDICT_H
#define TAB_LOSSY_PREDICT_H

#include "lossy_tokens.h"

/*
 * Where one large block is put together, before any edge is smoothed. Around each plane is a line of pixels above and
 * one to the left, and luma has 4 more to the right of the line above.
 */
enum {
    TAB_WORK_STRIDE = 32,
    TAB_WORK_LUMA = TAB_WORK_STRIDE + 8,
    TAB_WORK_U = TAB_WORK_LUMA + 17 * TAB_WORK_STRIDE,
    TAB_WORK_V = TAB_WORK_U + 16,
    TAB_WORK_SIZE = 27 * TAB_WORK_STRIDE,
};

/* Guesses the pixels and adds the coefficients, which are 0 afterwards. */
void tab_lossy_rebuild(uint8_t work[TAB_WORK_SIZE], const tab_lossy_block *m, int16_t *coefficients, bool has_above,
                       bool has_left);

#endif
