#define _XOPEN_SOURCE 700

#include "files.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

static const char early_name[] = ".tabella-XXXXXX"; /* mkstemp fills it in */
static const char no_memory[] = "needs more memory than there is";
static const char not_written[] = "cannot be written";

static const char *load_all(int file, buffer *out) {
    size_t room = 1U << 16U;
    struct stat found;
    if (fstat(file, &found) == 0 && found.st_size > 0 && (uintmax_t)found.st_size < SIZE_MAX / 2U) {
        room = (size_t)found.st_size + 1U; /* one more, so that the end is seen */
    }
    for (;;) {
        uint8_t *grown = (room > SIZE_MAX / 2U) ? NULL : realloc(out->data, room);
        if (grown == NULL) {
            return no_memory;
        }
        out->data = grown;
        while (out->size < room) {
            const ssize_t got = read(file, out->data + out->size, room - out->size);
            if (got == 0) {
                return NULL;
            }
            if (got < 0 && errno != EINTR) {
                return (errno == EISDIR) ? "is a folder" : "cannot be read";
            }
            out->size += (got > 0) ? (size_t)got : 0U;
        }
        room *= 2U;
    }
}

const char *load_file(const char *path, buffer *out, struct stat *was) {
    *out = (buffer){0};
    const bool is_input = strcmp(path, "-") == 0;
    const int file = is_input ? STDIN_FILENO : open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return (errno == ENOENT) ? "is not there" : "cannot be read";
    }
    const char *error = (fstat(file, was) != 0) ? "cannot be read" : load_all(file, out);
    if (!is_input) {
        (void)close(file);
    }
    if (error != NULL) {
        free(out->data);
        *out = (buffer){0};
    }
    return error;
}

static bool write_all(int file, const buffer *b) {
    for (size_t done = 0; done < b->size;) {
        const ssize_t put = write(file, b->data + done, b->size - done);
        if (put < 0 && errno != EINTR) {
            return false;
        }
        done += (put > 0) ? (size_t)put : 0U;
    }
    return true;
}

static bool is_on_disk(int file, const buffer *b) {
    buffer back = {0};
    const bool is_same = lseek(file, 0, SEEK_SET) == 0 && load_all(file, &back) == NULL && back.size == b->size &&
                         memcmp(back.data, b->data, b->size) == 0;
    free(back.data);
    return is_same;
}

/* What new files are not allowed. It can only be read by changing it, so that is done before there are threads. */
static mode_t usual_mask = S_IWGRP | S_IWOTH;

static bool is_same_file(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static bool has_changed(const char *path, const struct stat *was) {
    struct stat now;
    return stat(path, &now) != 0 || !is_same_file(&now, was) || now.st_size != was->st_size ||
           now.st_mtime != was->st_mtime || now.st_ctime != was->st_ctime;
}

/* Gives a finished file its name. A new one never takes the place of a file that came in the meantime. */
static const char *put_in_place(const char *early, const char *path, save_way way, const struct stat *was) {
    if (way == SAVE_IN_PLACE && has_changed(path, was)) {
        return "has changed in the meantime, and is left alone";
    }
    if (way == SAVE_NEW) {
        if (link(early, path) == 0) {
            (void)unlink(early);
            return NULL;
        }
        if (errno == EEXIST || access(path, F_OK) == 0) {
            return "is there already; -f replaces it";
        }
    }
    return (rename(early, path) == 0) ? NULL : not_written;
}

static const char *save_beside(const char *path, const buffer *b, mode_t mode, save_way way, const struct stat *was) {
    const char *slash = strrchr(path, '/');
    const size_t folder = (slash != NULL) ? (size_t)(slash - path) + 1U : 0U;
    char *early = malloc(folder + sizeof early_name);
    if (early == NULL) {
        return no_memory;
    }
    memcpy(early, path, folder);
    memcpy(early + folder, early_name, sizeof early_name);
    const int file = mkstemp(early);
    if (file < 0) {
        free(early);
        return not_written;
    }
    const bool is_fine = fchmod(file, mode) == 0 && write_all(file, b) && fsync(file) == 0 && is_on_disk(file, b);
    const bool is_closed = close(file) == 0;
    const char *error = (is_fine && is_closed) ? put_in_place(early, path, way, was) : not_written;
    if (error != NULL) {
        (void)unlink(early);
    }
    free(early);
    return error;
}

const char *check_place(const char *path, save_way way, const struct stat *was) {
    struct stat found;
    if (strcmp(path, "-") == 0) {
        return NULL;
    }
    if (stat(path, &found) != 0) {
        return (way == SAVE_IN_PLACE) ? not_written : NULL;
    }
    if (S_ISDIR(found.st_mode)) {
        return "is a folder";
    }
    if (!S_ISREG(found.st_mode)) {
        return (way == SAVE_IN_PLACE) ? "is no file that can be replaced" : NULL;
    }
    if (way != SAVE_IN_PLACE && is_same_file(&found, was)) {
        return "is the picture itself";
    }
    if (way == SAVE_NEW) {
        return "is there already; -f replaces it";
    }
    return (access(path, W_OK) == 0) ? NULL : not_written;
}

const char *save_file(const char *path, const buffer *b, save_way way, const struct stat *was) {
    if (strcmp(path, "-") == 0) {
        return write_all(STDOUT_FILENO, b) ? NULL : not_written;
    }
    const char *error = check_place(path, way, was);
    if (error != NULL) {
        return error;
    }
    struct stat found;
    if (stat(path, &found) != 0) {
        return save_beside(path, b, 0666U & ~usual_mask, way, was);
    }
    if (!S_ISREG(found.st_mode)) {
        const int file = open(path, O_WRONLY | O_CLOEXEC);
        const bool is_written = file >= 0 && write_all(file, b);
        return (file >= 0 && close(file) == 0 && is_written) ? NULL : not_written;
    }
    char *real = realpath(path, NULL);
    error = (real == NULL) ? not_written : save_beside(real, b, found.st_mode & 0777U, way, was);
    free(real);
    return error;
}

void say(task *t, const char *format, ...) {
    const size_t used = strlen(t->text);
    va_list values;
    va_start(values, format);
    (void)vsnprintf(t->text + used, sizeof t->text - used, format, values);
    va_end(values);
}

void fail(task *t, const char *why) {
    t->has_failed = true;
    t->text[0] = '\0';
    say(t, "%s", why);
}

typedef struct queue {
    const char *program;
    task *tasks;
    size_t count;
    void (*run)(task *t);
    FILE *stream;
    pthread_mutex_t lock; /* guards the rest, and the streams */
    size_t next; /* to be run */
    size_t told;
    bool *done;
} queue;

/* Names may hold anything, so what a terminal would obey is not shown to it. */
static void print_name(const char *name, FILE *to) {
    for (; *name != '\0'; ++name) {
        const unsigned char c = (unsigned char)*name;
        (void)fputc((c < 0x20U || c == 0x7FU) ? '?' : c, to);
    }
}

static void tell(const queue *q, const task *t) {
    FILE *to = t->has_failed ? stderr : q->stream;
    if (to == NULL || t->text[0] == '\0') {
        return;
    }
    if (t->has_failed) {
        (void)fprintf(to, "%s: ", q->program);
    }
    print_name(t->from, to);
    (void)fprintf(to, ": %s\n", t->text);
}

static void *work(void *arg) {
    queue *q = arg;
    pthread_mutex_lock(&q->lock);
    while (q->next < q->count) {
        const size_t index = q->next++;
        pthread_mutex_unlock(&q->lock);
        q->run(&q->tasks[index]);
        pthread_mutex_lock(&q->lock);
        q->done[index] = true;
        for (; q->told < q->count && q->done[q->told]; ++q->told) {
            tell(q, &q->tasks[q->told]);
        }
    }
    pthread_mutex_unlock(&q->lock);
    return NULL;
}

bool run_tasks(const char *program, task *tasks, size_t count, uint32_t threads, void (*run)(task *t), FILE *stream) {
    enum { MOST = 64 };
    queue q = {.program = program, .tasks = tasks, .count = count, .run = run, .stream = stream};
    q.done = calloc(count, sizeof *q.done);
    if (q.done == NULL) {
        return false;
    }
    usual_mask = umask(0);
    (void)umask(usual_mask);
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    const uint32_t all = (threads != 0U) ? threads : (cores < 1) ? 1U : (uint32_t)cores;
    size_t workers = (all < count) ? all : count;
    workers = (workers < MOST) ? workers : MOST;
    for (size_t i = 0; i < count; ++i) {
        tasks[i].threads = (count == 1U) ? threads : all / (uint32_t)workers;
    }
    pthread_mutex_init(&q.lock, NULL);
    pthread_t others[MOST];
    size_t started = 0;
    while (started + 1U < workers && pthread_create(&others[started], NULL, work, &q) == 0) {
        started += 1U;
    }
    (void)work(&q);
    for (size_t i = 0; i < started; ++i) {
        (void)pthread_join(others[i], NULL);
    }
    pthread_mutex_destroy(&q.lock);
    free(q.done);
    bool is_fine = true;
    for (size_t i = 0; i < count; ++i) {
        is_fine = is_fine && !tasks[i].has_failed;
    }
    return is_fine;
}

static bool ends_in(const char *name, size_t length, const char *end) {
    const size_t size = strlen(end);
    if (length <= size) {
        return false;
    }
    for (size_t i = 0; i < size; ++i) {
        const char c = name[length - size + i];
        if (c != end[i] && !(c >= 'A' && c <= 'Z' && c + ('a' - 'A') == end[i])) {
            return false;
        }
    }
    return true;
}

char *name_beside(const char *path, const char *folder, const char *old_ending, const char *new_ending) {
    const char *slash = strrchr(path, '/');
    const char *name = (folder != NULL && slash != NULL) ? slash + 1 : path;
    size_t length = strlen(name);
    const size_t own = strlen((slash != NULL) ? slash + 1 : path); /* of the name without its folder */
    if (ends_in(name + (length - own), own, old_ending)) {
        length -= strlen(old_ending);
    }
    const size_t front = (folder != NULL) ? strlen(folder) : 0U;
    char *made = malloc(front + 1U + length + strlen(new_ending) + 1U);
    if (made == NULL) {
        return NULL;
    }
    char *to = made;
    if (folder != NULL) {
        memcpy(to, folder, front);
        to += front;
        *to++ = '/';
    }
    memcpy(to, name, length);
    memcpy(to + length, new_ending, strlen(new_ending) + 1U);
    return made;
}

static int by_name(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

const char *find_clash(const task *tasks, size_t count) {
    const char **names = malloc(count * 2U * sizeof *names);
    size_t used = 0;
    for (size_t i = 0; names != NULL && i < count; ++i) {
        if (tasks[i].to != NULL) {
            names[used++] = tasks[i].from;
            names[used++] = tasks[i].to;
        }
    }
    const char *clash = NULL;
    if (names != NULL) {
        qsort(names, used, sizeof *names, by_name);
        for (size_t i = 1; clash == NULL && i < used; ++i) {
            clash = (strcmp(names[i - 1U], names[i]) == 0) ? names[i] : NULL;
        }
    }
    free(names);
    return clash;
}
