#include "pool.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>

#include <pthread.h>
#include <unistd.h>

enum {
    USUAL_THREADS = 8,
};

typedef struct helper {
    tab_pool *pool;
    uint32_t worker;
    pthread_t thread;
} helper;

struct tab_pool {
    uint32_t threads;
    uint32_t started; /* helpers */
    pthread_mutex_t lock; /* guards what follows, but for next */
    pthread_cond_t wake;
    pthread_cond_t done;
    tab_task task;
    void *context;
    uint32_t count;
    uint32_t run; /* how many there have been */
    uint32_t busy; /* helpers that have not finished this one */
    bool is_closing;
    _Atomic uint32_t next;
    helper helpers[TAB_MOST_THREADS];
};

static void work(tab_pool *pool, tab_task task, void *context, uint32_t count, uint32_t worker) {
    for (;;) {
        const uint32_t index = atomic_fetch_add_explicit(&pool->next, 1U, memory_order_relaxed);
        if (index >= count) {
            return;
        }
        task(context, worker, index);
    }
}

static void *help(void *arg) {
    const helper *self = arg;
    tab_pool *pool = self->pool;
    uint32_t seen = 0;
    pthread_mutex_lock(&pool->lock);
    for (;;) {
        while (pool->run == seen && !pool->is_closing) {
            pthread_cond_wait(&pool->wake, &pool->lock);
        }
        if (pool->is_closing) {
            break;
        }
        seen = pool->run;
        const tab_task task = pool->task;
        void *context = pool->context;
        const uint32_t count = pool->count;
        pthread_mutex_unlock(&pool->lock);
        work(pool, task, context, count, self->worker);
        pthread_mutex_lock(&pool->lock);
        pool->busy -= 1U;
        if (pool->busy == 0U) {
            pthread_cond_signal(&pool->done);
        }
    }
    pthread_mutex_unlock(&pool->lock);
    return NULL;
}

uint32_t tab_pool_choose(uint32_t threads) {
    if (threads != 0U) {
        return threads;
    }
#ifdef _WIN32
    const long online = pthread_num_processors_np();
#else
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
#endif
    return (online < 1) ? 1U : (online < USUAL_THREADS) ? (uint32_t)online : USUAL_THREADS;
}

tab_pool *tab_pool_open(uint32_t threads) {
    tab_pool *pool = calloc(1, sizeof *pool);
    if (pool == NULL) {
        return NULL;
    }
    threads = (threads > TAB_MOST_THREADS) ? TAB_MOST_THREADS : threads;
    pthread_mutex_init(&pool->lock, NULL);
    pthread_cond_init(&pool->wake, NULL);
    pthread_cond_init(&pool->done, NULL);
    while (pool->started + 1U < threads) {
        helper *h = &pool->helpers[pool->started];
        *h = (helper){.pool = pool, .worker = pool->started + 1U};
        if (pthread_create(&h->thread, NULL, help, h) != 0) {
            break;
        }
        pool->started += 1U;
    }
    pool->threads = pool->started + 1U;
    return pool;
}

void tab_pool_close(tab_pool *pool) {
    if (pool == NULL) {
        return;
    }
    pthread_mutex_lock(&pool->lock);
    pool->is_closing = true;
    pthread_cond_broadcast(&pool->wake);
    pthread_mutex_unlock(&pool->lock);
    for (uint32_t i = 0; i < pool->started; ++i) {
        pthread_join(pool->helpers[i].thread, NULL);
    }
    pthread_cond_destroy(&pool->done);
    pthread_cond_destroy(&pool->wake);
    pthread_mutex_destroy(&pool->lock);
    free(pool);
}

uint32_t tab_pool_threads(const tab_pool *pool) {
    return pool->threads;
}

void tab_pool_run(tab_pool *pool, uint32_t count, tab_task task, void *context) {
    if (count <= 1U || pool->started == 0U) {
        for (uint32_t i = 0; i < count; ++i) {
            task(context, 0, i);
        }
        return;
    }
    pthread_mutex_lock(&pool->lock);
    pool->task = task;
    pool->context = context;
    pool->count = count;
    atomic_store_explicit(&pool->next, 0U, memory_order_relaxed);
    pool->busy = pool->started;
    pool->run += 1U;
    pthread_cond_broadcast(&pool->wake);
    pthread_mutex_unlock(&pool->lock);
    work(pool, task, context, count, 0);
    pthread_mutex_lock(&pool->lock);
    while (pool->busy > 0U) {
        pthread_cond_wait(&pool->done, &pool->lock);
    }
    pthread_mutex_unlock(&pool->lock);
}
