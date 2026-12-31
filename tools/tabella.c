/*
 * Turns PNG pictures into lossless WebP, and all WebP files into PNG. pagella, which reads and writes the PNG side, is
 * for this tool alone.
 */
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <unistd.h>

#include <pagella.h>

#include "extras.h"
#include "files.h"
#include "film.h"
#include "tabella.h"

enum {
    USAGE = 2,
    STRETCHED = 10, /* browsers show a frame of so many milliseconds, or fewer, for 100 */
};

/* What all tasks share. Set before the threads start. */
static struct arguments {
    bool is_trial, replaces, any_colours;
    uint32_t threads;
    const char *to;
} arguments;

static int print_usage(FILE *to) {
    (void)fputs("usage: tabella [-o place] [-f] [-n] [-s] [-j threads] picture...\n"
                "writes each PNG picture as picture.webp, and each WebP picture as picture.png, with the same pixels\n"
                "animations stay animations, with the same times\n"
                "-o is the folder for the new files, or the name of the only one\n"
                "-f replaces other files that are there already\n"
                "-n writes nothing and says what would happen\n"
                "-s takes colours for sRGB, whatever the file says about them\n"
                "- in the place of a file is the standard input or output; behind -- all are names of files\n",
                to);
    return USAGE;
}

/* A writer of either format. */
typedef struct maker {
    const film_info *info; /* of the source; the other format is written */
    uint32_t threads;
    tabella_extras for_webp;
    pagella_extras for_png;
    tabella_animation_writer *webp;
    pagella_animation_writer *png;
} maker;

static const char *png_error(pagella_status status) {
    return (status == PAGELLA_OK) ? NULL : pagella_status_text(status);
}

static const char *webp_error(tabella_status status) {
    return (status == TABELLA_OK) ? NULL : tabella_status_text(status);
}

/* The libraries leave out an alpha that is full. What a file says about it is a hint that may be wrong. */
static const char *write_still(const maker *m, const film *f, buffer *out) {
    const film_info *i = m->info;
    if (i->is_webp) {
        const pagella_picture p = {f->pixels, f->stride, i->width, i->height, PAGELLA_RGBA};
        const pagella_options options = {.threads = m->threads, .extras = &m->for_png};
        return png_error(pagella_write(&p, &options, &out->data, &out->size));
    }
    const tabella_picture p = {f->pixels, f->stride, i->width, i->height, TABELLA_RGBA};
    const tabella_options options = {.threads = m->threads, .extras = &m->for_webp};
    return webp_error(tabella_write(&p, &options, &out->data, &out->size));
}

static const char *open_writer(maker *m) {
    const film_info *i = m->info;
    if (i->is_webp) {
        const pagella_animation a = {.width = i->width, .height = i->height, .loops = i->loops};
        const pagella_options options = {.threads = m->threads, .extras = &m->for_png};
        return png_error(pagella_animation_writer_open(&a, &options, &m->png));
    }
    if (i->loops > TABELLA_MOST_LOOPS) {
        return "is repeated more often than WebP can say";
    }
    const tabella_animation a = {.width = i->width, .height = i->height, .loops = i->loops};
    const tabella_options options = {.threads = m->threads, .extras = &m->for_webp};
    return webp_error(tabella_animation_writer_open(&a, &options, &m->webp));
}

static const char *add_frame(const maker *m, const film *f) {
    const film_info *i = m->info;
    if (i->is_webp) {
        const pagella_picture p = {f->pixels, f->stride, i->width, i->height, PAGELLA_RGBA};
        return png_error(pagella_animation_writer_add(m->png, &p, f->milliseconds));
    }
    const tabella_picture p = {f->pixels, f->stride, i->width, i->height, TABELLA_RGBA};
    return webp_error(tabella_animation_writer_add(m->webp, &p, f->milliseconds));
}

/* Frames that are alike are joined, which players would notice if one of them was very short. */
static const char *write_moving(maker *m, film *f, buffer *out) {
    uint32_t frames = 0;
    bool has_short = false;
    const char *error = open_writer(m);
    for (; error == NULL && !f->is_over; error = (error == NULL) ? next_frame(f) : error) {
        error = add_frame(m, f);
        has_short = has_short || f->milliseconds <= STRETCHED;
        frames += 1U;
    }
    if (error == NULL) {
        error = m->info->is_webp ? png_error(pagella_animation_writer_finish(m->png, &out->data, &out->size))
                                 : webp_error(tabella_animation_writer_finish(m->webp, &out->data, &out->size));
    }
    film_info made = {0};
    if (error == NULL) {
        error = read_film_info(out, &made);
    }
    return (error == NULL && has_short && made.frames < frames) ? "has very short frames that would be joined" : error;
}

static const char *find_extras(maker *m, const buffer *old, void **said, losses *lost) {
    if (m->info->is_webp) {
        tabella_extras *e = NULL;
        const char *error = webp_error(tabella_read_extras(old->data, old->size, NULL, &e));
        *said = e;
        return (error != NULL) ? error : extras_for_png(old, e, arguments.any_colours, &m->for_png, lost);
    }
    pagella_extras *e = NULL;
    const char *error = png_error(pagella_read_extras(old->data, old->size, NULL, &e));
    *said = e;
    return (error != NULL) ? error
                           : extras_for_webp(old, m->info->is_animation, e, arguments.any_colours, &m->for_webp, lost);
}

static const char *convert(const buffer *old, uint32_t threads, buffer *out, losses *lost) {
    film_info info;
    const char *error = read_film_info(old, &info);
    if (error != NULL) {
        return error;
    }
    if (info.bits == 16U) {
        return "has 16 bits a channel, which WebP cannot have";
    }
    maker m = {.info = &info, .threads = threads};
    film f = {0};
    void *said = NULL;
    error = find_extras(&m, old, &said, lost);
    if (error == NULL) {
        error = open_film(old, &info, threads, &f);
    }
    if (error == NULL) {
        error = next_frame(&f);
    }
    if (error == NULL) {
        error = info.is_animation ? write_moving(&m, &f, out) : write_still(&m, &f, out);
    }
    if (error == NULL && !are_same(old, out, threads)) {
        error = "came back differently, and is not written";
    }
    close_film(&f);
    pagella_animation_writer_close(m.png);
    tabella_animation_writer_close(m.webp);
    info.is_webp ? tabella_free(said) : pagella_free(said);
    return error;
}

/* The memory of a new file belongs to the library that made it. */
static void free_file(buffer *file) {
    is_webp(file->data, file->size) ? tabella_free(file->data) : pagella_free(file->data);
}

static void run(task *t) {
    buffer old;
    buffer made = {0};
    struct stat was;
    losses lost = {{0}};
    const char *error = load_file(t->from, &old, &was);
    if (error != NULL) {
        fail(t, error);
        return;
    }
    error = convert(&old, t->threads, &made, &lost);
    if (error != NULL) {
        fail(t, error);
    } else {
        t->before = old.size;
        t->after = made.size;
        say(t, "%zu bytes%s %zu as %s%s%s", old.size, arguments.is_trial ? " would become" : " became", made.size,
            is_webp(made.data, made.size) ? "WebP" : "PNG", (lost.names[0] != '\0') ? ", without " : "", lost.names);
        const save_way way = arguments.replaces ? SAVE_OVER : SAVE_NEW;
        error = arguments.is_trial ? check_place(t->to, way, &was) : save_file(t->to, &made, way, &was);
        if (error != NULL) {
            fail(t, "");
            say(t, "%s %s", t->to, error);
        }
    }
    free_file(&made);
    free(old.data);
}

static bool parse_threads(const char *text, uint32_t *threads) {
    char *end = NULL;
    const unsigned long v = strtoul(text, &end, 10);
    *threads = (uint32_t)v;
    return text[0] >= '0' && text[0] <= '9' && *end == '\0' && v <= 1024U;
}

/* Returns where the names begin, or 0 if the call makes no sense. */
static int parse(int argc, char **argv) {
    for (int option; (option = getopt(argc, argv, "fnso:j:")) != -1;) {
        switch (option) {
        case 'f':
            arguments.replaces = true;
            break;
        case 'n':
            arguments.is_trial = true;
            break;
        case 's':
            arguments.any_colours = true;
            break;
        case 'o':
            arguments.to = optarg;
            break;
        case 'j':
            if (!parse_threads(optarg, &arguments.threads)) {
                return 0;
            }
            break;
        default:
            return 0;
        }
    }
    return (optind < argc) ? optind : 0;
}

/* The name of the new file, by what the old one holds. A file that cannot be read is told of later. */
static char *new_name(const char *path, const char *folder) {
    uint8_t head[12] = {0};
    struct stat found; /* what is read from a pipe is gone, so only files are looked into */
    const bool is_file = stat(path, &found) == 0 && S_ISREG(found.st_mode);
    const int file = is_file ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    const ssize_t got = (file < 0) ? 0 : read(file, head, sizeof head);
    if (file >= 0) {
        (void)close(file);
    }
    const bool from_webp = got == (ssize_t)sizeof head && is_webp(head, sizeof head);
    return name_beside(path, folder, from_webp ? ".webp" : ".png", from_webp ? ".png" : ".webp");
}

/* Finds out where the new files go. Returns null, or why they cannot. */
static const char *place_all(task *tasks, size_t count) {
    struct stat found;
    const bool is_folder = arguments.to != NULL && stat(arguments.to, &found) == 0 && S_ISDIR(found.st_mode);
    if (arguments.to != NULL && !is_folder && count > 1U) {
        return "-o has to be a folder for several pictures";
    }
    for (size_t i = 0; i < count; ++i) {
        task *t = &tasks[i];
        if (strcmp(t->from, "-") == 0 && (arguments.to == NULL || is_folder)) {
            return "a picture from the standard input needs -o and a name";
        }
        t->to = (arguments.to != NULL && !is_folder) ? strdup(arguments.to)
                                                     : new_name(t->from, is_folder ? arguments.to : NULL);
        if (t->to == NULL) {
            return "there is not enough memory";
        }
    }
    if (arguments.replaces && strcmp(tasks[0].to, "-") != 0 && find_clash(tasks, count) != NULL) {
        return "with -f, one picture would replace another one of these";
    }
    return NULL;
}

static void free_tasks(task *tasks, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        free(tasks[i].to);
    }
    free(tasks);
}

static void print_total(const task *tasks, size_t count, FILE *to) {
    uint64_t before = 0;
    uint64_t after = 0;
    for (size_t i = 0; i < count; ++i) {
        before += tasks[i].before;
        after += tasks[i].after;
    }
    if (count > 1U && before != 0U) {
        (void)fprintf(to, "all: %llu bytes %s %llu\n", (unsigned long long)before,
                      arguments.is_trial ? "would become" : "became", (unsigned long long)after);
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        (void)print_usage(stdout);
        return 0;
    }
    const int first = parse(argc, argv);
    if (first == 0) {
        return print_usage(stderr);
    }
    const size_t count = (size_t)(argc - first);
    task *tasks = calloc(count, sizeof *tasks);
    if (tasks == NULL) {
        return 1;
    }
    for (size_t i = 0; i < count; ++i) {
        tasks[i].from = argv[(size_t)first + i];
    }
    const char *error = place_all(tasks, count);
    if (error != NULL) {
        (void)fprintf(stderr, "tabella: %s\n", error);
        free_tasks(tasks, count);
        return USAGE;
    }
    FILE *stream = (strcmp(tasks[0].to, "-") == 0) ? NULL : stdout; /* which may be taken by a picture */
    bool is_fine = run_tasks("tabella", tasks, count, arguments.threads, run, stream);
    if (stream != NULL) {
        print_total(tasks, count, stream);
        is_fine = fflush(stream) == 0 && ferror(stream) == 0 && is_fine;
    }
    free_tasks(tasks, count);
    return is_fine ? 0 : 1;
}
