/* Turns PNG pictures into lossless WebP and back. pagella, which reads and writes the PNG side, is for this tool alone. */
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <unistd.h>

#include <pagella.h>

#include "extras.h"
#include "files.h"
#include "tabella.h"

enum {
    USAGE = 2,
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
                "-o is the folder for the new files, or the name of the only one\n"
                "-f replaces other files that are there already\n"
                "-n writes nothing and says what would happen\n"
                "-s takes colours for sRGB, whatever the file says about them\n"
                "- in the place of a file is the standard input or output; behind -- all are names of files\n",
                to);
    return USAGE;
}

static bool is_webp(const uint8_t *file, size_t size) {
    return size >= 12U && memcmp(file, "RIFF", 4) == 0 && memcmp(file + 8, "WEBP", 4) == 0;
}

/* The pixels on their way from one format to the other. */
typedef struct picture {
    uint8_t *pixels;
    uint32_t width, height;
    bool has_alpha;
} picture;

static size_t size_of(const picture *p) {
    return (size_t)p->width * p->height * (p->has_alpha ? 4U : 3U);
}

/* These give null, or what went wrong. */
static const char *read_png(const buffer *file, uint32_t threads, picture *out) {
    const pagella_options options = {.threads = threads};
    pagella_info info;
    pagella_status status = pagella_read_info(file->data, file->size, &info);
    if (status == PAGELLA_OK && info.bits == 16U) {
        return "has 16 bits a channel, which WebP cannot have";
    }
    uint8_t *pixels = NULL;
    if (status == PAGELLA_OK) {
        status = pagella_read_new(file->data, file->size, &options, info.has_alpha ? PAGELLA_RGBA : PAGELLA_RGB,
                                  &pixels, NULL);
    }
    if (status == PAGELLA_NOT_PNG) {
        return "is neither PNG nor WebP";
    }
    *out = (picture){.pixels = pixels, .width = info.width, .height = info.height, .has_alpha = info.has_alpha};
    return (status == PAGELLA_OK) ? NULL : pagella_status_text(status);
}

static const char *read_webp(const buffer *file, uint32_t threads, picture *out) {
    const tabella_options options = {.threads = threads};
    tabella_info info;
    tabella_status status = tabella_read_info(file->data, file->size, &info);
    uint8_t *pixels = NULL;
    if (status == TABELLA_OK) {
        status = tabella_read_new(file->data, file->size, &options, info.has_alpha ? TABELLA_RGBA : TABELLA_RGB,
                                  &pixels, NULL);
    }
    *out = (picture){.pixels = pixels, .width = info.width, .height = info.height, .has_alpha = info.has_alpha};
    return (status == TABELLA_OK) ? NULL : tabella_status_text(status);
}

static const char *write_webp(const picture *p, uint32_t threads, buffer *out) {
    const tabella_picture from = {
        .pixels = p->pixels,
        .stride = (size_t)p->width * (p->has_alpha ? 4U : 3U),
        .width = p->width,
        .height = p->height,
        .layout = p->has_alpha ? TABELLA_RGBA : TABELLA_RGB,
    };
    const tabella_status status = tabella_write(&from, &(tabella_options){.threads = threads}, &out->data, &out->size);
    return (status == TABELLA_OK) ? NULL : tabella_status_text(status);
}

static const char *write_png(const picture *p, uint32_t threads, buffer *out) {
    const pagella_picture from = {
        .pixels = p->pixels,
        .stride = (size_t)p->width * (p->has_alpha ? 4U : 3U),
        .width = p->width,
        .height = p->height,
        .layout = p->has_alpha ? PAGELLA_RGBA : PAGELLA_RGB,
    };
    const pagella_status status = pagella_write(&from, &(pagella_options){.threads = threads}, &out->data, &out->size);
    return (status == PAGELLA_OK) ? NULL : pagella_status_text(status);
}

/* Whether two pictures look the same. One may lack an alpha that is 255 everywhere in the other. */
static bool are_same(const picture *a, const picture *b) {
    if (a->width != b->width || a->height != b->height) {
        return false;
    }
    if (a->has_alpha == b->has_alpha) {
        return memcmp(a->pixels, b->pixels, size_of(a)) == 0;
    }
    const picture *four = a->has_alpha ? a : b;
    const picture *three = a->has_alpha ? b : a;
    const uint8_t *p = four->pixels;
    const uint8_t *q = three->pixels;
    for (const uint8_t *end = p + size_of(four); p < end; p += 4, q += 3) {
        if (p[0] != q[0] || p[1] != q[1] || p[2] != q[2] || p[3] != 255U) {
            return false;
        }
    }
    return true;
}

static const char *convert(const buffer *old, uint32_t threads, buffer *out, losses *lost) {
    const bool from_webp = is_webp(old->data, old->size);
    picture p = {0};
    picture back = {0};
    buffer made = {0};
    const char *error = from_webp ? read_webp(old, threads, &p) : read_png(old, threads, &p);
    if (error == NULL && !from_webp) {
        error = check_png(old, arguments.any_colours);
    }
    if (error == NULL) {
        error = from_webp ? write_png(&p, threads, &made) : write_webp(&p, threads, &made);
    }
    if (error == NULL) {
        error =
            from_webp ? add_to_png(old, arguments.any_colours, &made, out, lost) : add_to_webp(old, &made, out, lost);
    }
    if (error == NULL) {
        error = from_webp ? read_png(out, threads, &back) : read_webp(out, threads, &back);
        error = (error == NULL && are_same(&p, &back)) ? NULL : "came back differently, and is not written";
    }
    if (from_webp) {
        tabella_free(p.pixels);
        pagella_free(made.data);
        pagella_free(back.pixels);
    } else {
        pagella_free(p.pixels);
        tabella_free(made.data);
        tabella_free(back.pixels);
    }
    return error;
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
    free(made.data);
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
