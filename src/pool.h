#ifndef WT_POOL_H
#define WT_POOL_H

#include <stdint.h>

enum {
    WT_MOST_THREADS = 64,
};

/* Threads that share out numbered pieces of work. The one that opens a pool is one of them. */
typedef struct wt_pool wt_pool;

/* One piece of work. worker is below the number of threads and belongs to one thread. */
typedef void (*wt_task)(void *context, uint32_t worker, uint32_t index);

/* Null without memory. Threads that do not start are done without. */
wt_pool *wt_pool_open(uint32_t threads);
void wt_pool_close(wt_pool *pool);
uint32_t wt_pool_threads(const wt_pool *pool);

/* Returns when task has been called once for each index below count. Each thread gets its indices in rising order. */
void wt_pool_run(wt_pool *pool, uint32_t count, wt_task task, void *context);

#endif
