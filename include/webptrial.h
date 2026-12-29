#ifndef WEBPTRIAL_H
#define WEBPTRIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Writes and reads lossless WebP pictures of 8 bits a channel.
 *
 * Unless a comment says otherwise, pointers are not null and are used only during the call that they are passed to. A
 * function that fails leaves its results as they were, all but the pixels of a picture that it was reading. There is no
 * global state: any number of threads may use the library at once, each with its own arguments. Rows go from top to
 * bottom, each one stride bytes behind the one before. A stride is at least the bytes of the pixels in a row.
 */
#ifdef __cplusplus
extern "C" {
#endif

/* The longest side that the format allows. */
#define WEBPTRIAL_MOST_SIDE 16383

typedef enum webptrial_status {
    WEBPTRIAL_OK = 0,
    WEBPTRIAL_NO_MEMORY,
    WEBPTRIAL_BAD_ARGUMENT,
    WEBPTRIAL_TOO_LARGE, /* more than the format or a limit of the caller allows */
    WEBPTRIAL_NOT_WEBP,
    WEBPTRIAL_CUT_OFF, /* the file ends too early */
    WEBPTRIAL_DAMAGED, /* the file breaks the rules of the format */
    WEBPTRIAL_UNSUPPORTED, /* a sound file, as far as is known, that is lossy or moves */
} webptrial_status;

/* A short English sentence. */
const char *webptrial_status_text(webptrial_status status);

/* The bytes of a pixel in the order in which they stand in memory. The byte X is ignored, or written as 255. */
typedef enum webptrial_layout {
    WEBPTRIAL_RGB = 0,
    WEBPTRIAL_RGBA,
    WEBPTRIAL_RGBX,
    WEBPTRIAL_BGRA,
    WEBPTRIAL_BGRX,
    WEBPTRIAL_BGR,
} webptrial_layout;

typedef struct webptrial_picture {
    const uint8_t *pixels;
    size_t stride;
    uint32_t width;
    uint32_t height;
    webptrial_layout layout;
} webptrial_picture;

/* Null takes the usual ones, which are those of a structure full of zeros. */
typedef struct webptrial_options {
    uint32_t threads; /* at most this many, with the calling one; 0 chooses. The file does not depend on it. */
    /* Most bytes that reading may take beside file and pixels. 0 stands for 256 MiB and 16 bytes for each pixel. */
    size_t memory;
} webptrial_options;

/* Writes a complete file to memory that webptrial_free releases. Colours are kept where alpha is 0. */
webptrial_status webptrial_write(const webptrial_picture *picture, const webptrial_options *options, uint8_t **file,
                                 size_t *size);

typedef struct webptrial_info {
    uint32_t width;
    uint32_t height;
    bool has_alpha; /* as the file says; it may still be 255 everywhere */
    bool has_profile; /* the file holds an ICC profile, which says what the colours mean */
    bool can_read; /* false for a file that is lossy or moves, which is for another library */
} webptrial_info;

/* Looks at the headers of a file, of which the first part may do. */
webptrial_status webptrial_read_info(const uint8_t *file, size_t size, webptrial_info *info);

/*
 * Reads a picture into the caller's memory, with the size that webptrial_read_info gives. Alpha is left out of layouts
 * without it. The pixels are exact, or undefined when reading fails.
 */
webptrial_status webptrial_read(const uint8_t *file, size_t size, const webptrial_options *options,
                                webptrial_layout layout, uint8_t *pixels, size_t stride);

/* The same into new memory that webptrial_free releases, whose rows follow without gaps. info may be null. */
webptrial_status webptrial_read_new(const uint8_t *file, size_t size, const webptrial_options *options,
                                    webptrial_layout layout, uint8_t **pixels, webptrial_info *info);

/* Releases memory that this library returned; null is allowed. */
void webptrial_free(void *memory);

#ifdef __cplusplus
}
#endif

#endif
