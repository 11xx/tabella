#ifndef TAB_FILES_H
#define TAB_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <sys/stat.h>

/* What goes wrong with a file is told as the rest of a sentence, or null when nothing has. */

typedef struct buffer {
    uint8_t *data;
    size_t size;
} buffer;

/* Takes a whole file, or the standard input for "-". was is what is known of the file, to be handed to save_file. */
const char *load_file(const char *path, buffer *out, struct stat *was);

typedef enum save_way {
    SAVE_NEW, /* where nothing is yet */
    SAVE_OVER, /* whatever is there, but not the source */
    SAVE_IN_PLACE, /* of the source, if that has not changed since */
} save_way;

/*
 * Writes a file beside its place, reads it back, and only then puts it there. What was there stays until the new file is
 * complete, and stays for good if anything fails. A link stays, and what it leads to is replaced. "-" is the standard
 * output, and pipes and devices are written to at once.
 */
const char *save_file(const char *path, const buffer *file, save_way way, const struct stat *was);

/* Why save_file would refuse this place before it writes anything, or null. */
const char *check_place(const char *path, save_way way, const struct stat *was);

typedef struct task {
    const char *from;
    char *to;
    uint32_t threads; /* that may be used for this one */
    char text[512]; /* what there is to say of it, without its name */
    bool has_failed;
    uint64_t before, after; /* bytes; 0 before for a file that does not count */
} task;

void say(task *t, const char *format, ...) __attribute__((format(printf, 2, 3)));

/* Says why a file could not be used. */
void fail(task *t, const char *why);

/*
 * Runs all tasks on several threads, 0 for as many as there are processors. Prints what they say in the order of the
 * tasks: failures to the standard error, the rest to stream unless it is null. False if one failed.
 */
bool run_tasks(const char *program, task *tasks, size_t count, uint32_t threads, void (*run)(task *t), FILE *stream);

/* A name in the folder, or beside the file without one: that of the file without old_ending, with new_ending. */
char *name_beside(const char *path, const char *folder, const char *old_ending, const char *new_ending);

/* The first name that two tasks would write to, or that one writes and another reads. Null if there is none. */
const char *find_clash(const task *tasks, size_t count);

#endif
