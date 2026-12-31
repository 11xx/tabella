#ifndef TAB_LOSSY_ALPHA_H
#define TAB_LOSSY_ALPHA_H

#include "codes_in.h"

/* Is told how many rows are done, now and then and at the end. */
typedef void (*tab_rows_done)(void *context, uint32_t rows);

/* Reads the content of a chunk ALPH into rows that follow without gaps, taking at most so many bytes of memory. */
tab_result tab_lossy_read_alpha(const uint8_t *data, size_t size, uint32_t width, uint32_t height, size_t memory,
                                uint8_t *out, tab_rows_done tell, void *context);

#endif
