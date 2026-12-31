#ifndef TABELLA_H
#define TABELLA_H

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
#define TABELLA_MOST_SIDE 16383

typedef enum tabella_status {
    TABELLA_OK = 0,
    TABELLA_NO_MEMORY,
    TABELLA_BAD_ARGUMENT,
    TABELLA_TOO_LARGE, /* more than the format or a limit of the caller allows */
    TABELLA_NOT_WEBP,
    TABELLA_CUT_OFF, /* the file ends too early */
    TABELLA_DAMAGED, /* the file breaks the rules of the format */
    TABELLA_UNSUPPORTED, /* a sound file, as far as is known, that is lossy */
} tabella_status;

/* A short English sentence. */
const char *tabella_status_text(tabella_status status);

/* The bytes of a pixel in the order in which they stand in memory. The byte X is ignored, or written as 255. */
typedef enum tabella_layout {
    TABELLA_RGB = 0,
    TABELLA_RGBA,
    TABELLA_RGBX,
    TABELLA_BGRA,
    TABELLA_BGRX,
    TABELLA_BGR,
} tabella_layout;

typedef struct tabella_picture {
    const uint8_t *pixels;
    size_t stride;
    uint32_t width;
    uint32_t height;
    tabella_layout layout;
} tabella_picture;

/*
 * What a file says beside its pixels. A part without a size is not there. The library passes all this on to the byte
 * and never acts on it. Without a profile the colours are sRGB.
 */
typedef struct tabella_extras {
    const uint8_t *icc; /* an ICC profile */
    size_t icc_size;
    const uint8_t *exif; /* begins with the byte order, "II" or "MM" */
    size_t exif_size;
    const uint8_t *xmp; /* text in UTF-8 */
    size_t xmp_size;
} tabella_extras;

/* Null takes the usual ones, which are those of a structure full of zeros. */
typedef struct tabella_options {
    uint32_t threads; /* at most this many, with the calling one; 0 chooses. The file does not depend on it. */
    /* Most bytes that reading may take beside file and pixels. 0 stands for 256 MiB and 16 bytes for each pixel. */
    size_t memory;
    const tabella_extras *extras; /* for writing, or null */
} tabella_options;

/* Writes a complete file to memory that tabella_free releases. Colours are kept where alpha is 0. */
tabella_status tabella_write(const tabella_picture *picture, const tabella_options *options, uint8_t **file,
                             size_t *size);

/* Looked up in the first part of an animation, only what is there counts. */
typedef struct tabella_info {
    uint32_t width;
    uint32_t height;
    bool has_alpha; /* as the file says; it may still be 255 everywhere */
    bool has_profile; /* the file holds an ICC profile, which says what the colours mean */
    bool can_read; /* false for a file with a lossy picture, or an animation larger than this library reads */
    bool is_animation;
    uint32_t frames; /* 1 for a still picture */
    uint32_t loops; /* how often players should show an animation, or 0 for no end */
    uint8_t background[4]; /* red, green, blue and alpha that an animation proposes, and players ignore */
} tabella_info;

/* Looks at the headers of a file, of which the first part may do. */
tabella_status tabella_read_info(const uint8_t *file, size_t size, tabella_info *info);

/*
 * Reads a picture, or the first of an animation, into the caller's memory with the size that tabella_read_info gives. Alpha is left out of layouts
 * without it. The pixels are exact, or undefined when reading fails.
 */
tabella_status tabella_read(const uint8_t *file, size_t size, const tabella_options *options, tabella_layout layout,
                            uint8_t *pixels, size_t stride);

/* The same into new memory that tabella_free releases, whose rows follow without gaps. info may be null. */
tabella_status tabella_read_new(const uint8_t *file, size_t size, const tabella_options *options, tabella_layout layout,
                                uint8_t **pixels, tabella_info *info);

/*
 * Gives what a file says beside its pixels, in one block of memory that tabella_free releases, and which can be written
 * again as it is. What a file that ends early has lost is left out.
 */
tabella_status tabella_read_extras(const uint8_t *file, size_t size, const tabella_options *options,
                                   tabella_extras **extras);

typedef struct tabella_rectangle {
    uint32_t left;
    uint32_t top;
    uint32_t width;
    uint32_t height;
} tabella_rectangle;

/* A frame as it is played. */
typedef struct tabella_shown {
    bool is_end; /* there is none, and of the rest only start counts */
    uint64_t start; /* in milliseconds since the first frame */
    uint32_t milliseconds; /* may be 0. Browsers take 100 in place of 10 and less. */
    tabella_rectangle changed; /* holds all pixels that may differ from the frame before */
} tabella_shown;

/* Plays an animation from the first frame to the last. One thread at a time may use a player. */
typedef struct tabella_player tabella_player;

/*
 * A still picture plays as one frame. The file has to stay as it is until the player is closed. Frames are given in the
 * layout, and have the size that tabella_read_info gives.
 */
tabella_status tabella_player_open(const uint8_t *file, size_t size, const tabella_options *options,
                                   tabella_layout layout, tabella_player **player);

/*
 * Reads the next frame, as a full picture. Only pixels in the changed rectangle are written, which is all of the first
 * frame, so that the memory has to hold the frame before. After any failure but a bad argument there are no more frames.
 */
tabella_status tabella_player_next(tabella_player *player, uint8_t *pixels, size_t stride, tabella_shown *shown);

/* Null is allowed. */
void tabella_player_close(tabella_player *player);

/* Releases memory that this library returned; null is allowed. */
void tabella_free(void *memory);

#ifdef __cplusplus
}
#endif

#endif
