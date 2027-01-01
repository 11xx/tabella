#ifndef TABELLA_H
#define TABELLA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Writes lossless WebP pictures and animations of 8 bits a channel, and reads lossless and lossy ones.
 *
 * Unless a comment says otherwise, pointers are not null and are used only during the call that they are passed to. A
 * function that fails leaves its results as they were, all but the pixels of a picture that it was reading. There is no
 * global state: any number of threads may use the library at once, each with its own arguments. Rows go from top to
 * bottom, each one stride bytes behind the one before. A stride is at least the bytes of the pixels in a row. Pixels
 * take a stride for each row but the last, and for that one only the bytes of its pixels.
 */
#ifdef __cplusplus
extern "C" {
#endif

/*
 * The longest sides. Lossless pictures of others can be one pixel longer than what this library writes: take the size
 * of memory for reading from tabella_read_info.
 */
#define TABELLA_MOST_SIDE_WRITTEN 16383
#define TABELLA_MOST_SIDE_READ 16384

typedef enum tabella_status {
    TABELLA_OK = 0,
    TABELLA_NO_MEMORY,
    TABELLA_BAD_ARGUMENT,
    TABELLA_TOO_LARGE, /* more than the format, this library or a limit of memory allows */
    TABELLA_NOT_WEBP,
    TABELLA_CUT_OFF, /* the file ends too early */
    TABELLA_DAMAGED, /* the file breaks the rules of the format */
} tabella_status;

/* A short English sentence. */
const char *tabella_status_text(tabella_status status);

/*
 * The bytes of a pixel in the order in which they stand in memory. The byte X is ignored, or written as 255. Alpha is
 * straight, for writing and for reading: the colours beside it have not been multiplied by it.
 */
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
    uint32_t threads; /* at most this many, with the calling one; 0 chooses. Files and pixels do not depend on it. */
    /*
     * Most bytes that reading may take beside file, pixels and what threads need for themselves, or all that
     * tabella_read_extras may take. 0 stands for 256 MiB and 16 bytes for each pixel, or 24 for a player. A file that
     * needs more is TABELLA_TOO_LARGE, and nothing beyond the limit is asked for.
     */
    size_t memory;
    const tabella_extras *extras; /* for writing, or null */
} tabella_options;

/* Writes a complete file to memory that tabella_free releases. Colours are kept where alpha is 0. */
tabella_status tabella_write(const tabella_picture *picture, const tabella_options *options, uint8_t **file,
                             size_t *size);

/* In the first part of an animation, only the frames that are there count. */
typedef struct tabella_info {
    uint32_t width;
    uint32_t height;
    /*
     * As the file says, which is only a hint: alpha may be 255 everywhere when this is true, and a lossless picture may
     * have other alpha when it is false. Read a layout with alpha to be sure. Animations are also clear where none of
     * their frames has been, whatever this says.
     */
    bool has_alpha;
    bool is_lossy; /* the pixels, or those of any frame, are only close to what the file was made from */
    bool has_profile; /* the file holds an ICC profile, which says what the colours mean */
    /*
     * False for an animation with a side above TABELLA_MOST_SIDE_READ, which is TABELLA_TOO_LARGE. True speaks of the
     * sides alone: the file can still be damaged, or need more memory than the limit.
     */
    bool can_read;
    bool is_animation;
    uint32_t frames; /* 1 for a still picture */
    uint32_t loops; /* how often players should show an animation, or 0 for no end */
    uint8_t background[4]; /* red, green, blue and alpha that an animation proposes, and players ignore */
} tabella_info;

/* Looks at the headers of a file, of which the first part may do. That they are sound says nothing about the rest. */
tabella_status tabella_read_info(const uint8_t *file, size_t size, tabella_info *info);

/*
 * Reads a picture, or the first of an animation, into the caller's memory with the size that tabella_read_info gives.
 * Layouts without alpha get the colours as they are, laid over nothing. What no frame covers is black, with an alpha of
 * 0. The pixels are exact, for lossy files those of libwebp. They are undefined when reading fails.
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

/* The most times that a file can ask to be shown. */
#define TABELLA_MOST_LOOPS 65535

typedef struct tabella_animation {
    uint32_t width;
    uint32_t height;
    uint32_t loops; /* how often players should show it, or 0 for no end */
    /*
     * Once so many have passed, the next change is written as a full picture, which needs none before it. A player that
     * has lost its place can go on from there. 0 stands for ten seconds.
     */
    uint32_t full_milliseconds;
} tabella_animation;

/* Writes one picture after another into a file. One thread at a time may use a writer. */
typedef struct tabella_animation_writer tabella_animation_writer;

/* The options say what they say for a still picture. The writer copies what stands beside the pixels. */
tabella_status tabella_animation_writer_open(const tabella_animation *animation, const tabella_options *options,
                                             tabella_animation_writer **writer);

/*
 * Adds a full picture of the size of the animation, in any layout, and how long to show it. The library finds out what
 * has changed. One that is like the one before lets that one last longer. A time may be 0, but browsers take 100 in
 * place of 10 and less. After any failure but a wrong argument, the writer can only be closed.
 */
tabella_status tabella_animation_writer_add(tabella_animation_writer *writer, const tabella_picture *picture,
                                            uint32_t milliseconds);

/* Gives the file, with at least one picture, in memory that tabella_free releases. Then the writer can be closed. */
tabella_status tabella_animation_writer_finish(tabella_animation_writer *writer, uint8_t **file, size_t *size);

/* Null is allowed. */
void tabella_animation_writer_close(tabella_animation_writer *writer);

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

/*
 * Plays an animation from the first frame to the last. One thread at a time may use a player.
 *
 * It shows what libwebp shows, and with it the browsers, also where RFC 9649 says something else:
 * - A full frame takes the place of all before it, whatever its alpha is, when its header says that it has none.
 * - Where a pixel without any alpha is laid over another, that one keeps its colour, also when it has no alpha either.
 * - Colours are mixed as they are stored, not as light. Parts of less than 1 are dropped at each step, so that a colour
 *   laid over the same one can become darker by 1, and hardly visible pixels lose what is below them.
 * Only a frame whose picture has another size than the frame says is TABELLA_DAMAGED here, while libwebp shows it.
 */
typedef struct tabella_player tabella_player;

/*
 * A still picture plays as one frame. The file has to stay as it is until the player is closed. Frames are given in the
 * layout, and have the size that tabella_read_info gives.
 */
tabella_status tabella_player_open(const uint8_t *file, size_t size, const tabella_options *options,
                                   tabella_layout layout, tabella_player **player);

/*
 * Reads the next frame, as a full picture. Only pixels in the changed rectangle are written, which is all of the first
 * frame, so that the memory has to hold the frame before. After any failure but a bad argument no more frames come.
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
