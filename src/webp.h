#ifndef WT_WEBP_H
#define WT_WEBP_H

#include <stddef.h>
#include <stdint.h>

/* Writes 8-bit RGB or RGBA pixels as a lossless WebP file, which the caller frees. NULL without memory, or when a side
 * is over 16383. */
uint8_t *wt_write(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t channels, size_t *size);

#endif
