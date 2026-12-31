#ifndef TAB_LOSSY_READ_H
#define TAB_LOSSY_READ_H

#include "codes_in.h"
#include "read.h"

/* Reads a lossy picture with at most so many threads, 0 for as many as pay, and so many bytes of memory. */
tab_result tab_lossy_read(const tab_coded *c, const tab_target *target, uint32_t threads, size_t memory);

#endif
