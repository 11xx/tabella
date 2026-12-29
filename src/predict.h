#ifndef WT_PREDICT_H
#define WT_PREDICT_H

#include <stdint.h>

#include "image.h"

enum {
    WT_RAW = 0, /* the predictor that is always opaque black */
};

/*
 * Chooses for each tile whether and how its pixels are guessed from those around them. Returns how many tiles are
 * guessed. modes has a byte for each tile, row by row.
 */
uint32_t wt_choose_predictors(const uint32_t *p, wt_marks marks, uint32_t width, uint32_t height, uint32_t tile_bits,
                              uint8_t *modes);

/* Writes to out what the guesses leave. */
void wt_predict(const uint32_t *p, uint32_t width, uint32_t height, uint32_t tile_bits, const uint8_t *modes,
                uint32_t *out);

#endif
