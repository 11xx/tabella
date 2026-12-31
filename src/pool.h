#ifndef TAB_POOL_H
#define TAB_POOL_H

#include <stdint.h>

enum {
    TAB_MOST_THREADS = 64,
};

/* Threads that share out numbered pieces of work. The one that opens a pool is one of them. */
typedef struct tab_pool tab_pool;

/* One piece of work. worker is below the number of threads and belongs to one thread. */
typedef void (*tab_task)(void *context, uint32_t worker, uint32_t index);

/* The number that the caller asks for, or for 0 that of the processors, up to a few. */
uint32_t tab_pool_choose(uint32_t threads);

/* Null without memory. Threads that do not start are done without. */
tab_pool *tab_pool_open(uint32_t threads);
void tab_pool_close(tab_pool *pool);
uint32_t tab_pool_threads(const tab_pool *pool);

/* Returns when task has been called once for each index below count. Each thread gets its indices in rising order. */
void tab_pool_run(tab_pool *pool, uint32_t count, tab_task task, void *context);

#endif
