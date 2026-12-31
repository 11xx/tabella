#include "film.h"

#include <stdlib.h>
#include <string.h>

#include <pagella.h>

#include "tabella.h"

static const char *png_error(pagella_status status) {
    return (status == PAGELLA_OK)        ? NULL
           : (status == PAGELLA_NOT_PNG) ? "is neither PNG nor WebP"
                                         : pagella_status_text(status);
}

static const char *webp_error(tabella_status status) {
    return (status == TABELLA_OK) ? NULL : tabella_status_text(status);
}

bool is_webp(const uint8_t *file, size_t size) {
    return size >= 12U && memcmp(file, "RIFF", 4) == 0 && memcmp(file + 8, "WEBP", 4) == 0;
}

const char *read_film_info(const buffer *file, film_info *info) {
    if (!is_webp(file->data, file->size)) {
        pagella_info i;
        const char *error = png_error(pagella_read_info(file->data, file->size, &i));
        if (error == NULL) {
            *info = (film_info){false, i.is_animation, i.width, i.height, i.bits, i.frames, i.loops};
        }
        return error;
    }
    tabella_info i;
    const char *error = webp_error(tabella_read_info(file->data, file->size, &i));
    if (error == NULL) {
        *info = (film_info){true, i.is_animation, i.width, i.height, 8, i.frames, i.loops};
    }
    return error;
}

const char *open_film(const buffer *file, const film_info *info, uint32_t threads, film *f) {
    *f = (film){.stride = (size_t)info->width * 4U, .height = info->height};
    f->pixels = calloc(info->height, f->stride);
    if (f->pixels == NULL) {
        return "needs more memory than there is";
    }
    if (info->is_webp) {
        const tabella_options options = {.threads = threads};
        return webp_error(tabella_player_open(file->data, file->size, &options, TABELLA_RGBA, &f->webp));
    }
    const pagella_options options = {.threads = threads};
    return png_error(pagella_player_open(file->data, file->size, &options, PAGELLA_RGBA, &f->png));
}

const char *next_frame(film *f) {
    if (f->webp != NULL) {
        tabella_shown shown = {0};
        const char *error = webp_error(tabella_player_next(f->webp, f->pixels, f->stride, &shown));
        f->is_over = shown.is_end;
        f->start = shown.start;
        f->milliseconds = shown.is_end ? 0U : shown.milliseconds;
        return error;
    }
    pagella_shown shown = {0};
    const char *error = png_error(pagella_player_next(f->png, f->pixels, f->stride, &shown));
    f->is_over = shown.is_end;
    f->start = shown.start;
    f->milliseconds = shown.is_end ? 0U : shown.milliseconds;
    return error;
}

void close_film(film *f) {
    pagella_player_close(f->png);
    tabella_player_close(f->webp);
    free(f->pixels);
}

static uint64_t end_of(const film *f) {
    return f->start + f->milliseconds;
}

static bool show_same(const film *a, const film *b) {
    return !b->is_over && memcmp(a->pixels, b->pixels, a->stride * a->height) == 0;
}

/* The new film may have joined frames that are alike, or have cut one that is long. */
static bool play_same(film *old, film *made, bool is_animation) {
    bool is_first = true;
    for (; next_frame(old) == NULL; is_first = false) {
        if (old->is_over) {
            return next_frame(made) == NULL && made->is_over && made->start == old->start;
        }
        const bool is_over = end_of(made) <= old->start;
        if ((is_first || (is_over && (old->milliseconds != 0U || !show_same(old, made)))) && next_frame(made) != NULL) {
            return false;
        }
        while (is_animation && show_same(old, made) && end_of(made) < end_of(old)) {
            if (next_frame(made) != NULL) {
                return false;
            }
        }
        if (!show_same(old, made) || made->start > end_of(old)) {
            return false;
        }
    }
    return false;
}

bool are_same(const buffer *old, const buffer *made, uint32_t threads) {
    film_info a;
    film_info b;
    if (read_film_info(old, &a) != NULL || read_film_info(made, &b) != NULL || a.width != b.width ||
        a.height != b.height || a.is_animation != b.is_animation || (a.is_animation && a.loops != b.loops)) {
        return false;
    }
    film first = {0};
    film second = {0};
    const bool is_same = open_film(old, &a, threads, &first) == NULL && open_film(made, &b, threads, &second) == NULL &&
                         play_same(&first, &second, a.is_animation);
    close_film(&second);
    close_film(&first);
    return is_same;
}
