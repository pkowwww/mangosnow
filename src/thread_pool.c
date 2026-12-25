#include "thread_pool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#define MAX_POOL_THREADS 32

struct ThreadPool {
    pthread_mutex_t mutex;
    pthread_cond_t start_cv;
    pthread_cond_t done_cv;
    pthread_t *threads;
    int worker_count;
    unsigned generation;
    int active;
    int task_count;
    _Atomic int next_task;
    ThreadTaskFn fn;
    void *ctx;
    bool shutdown;
};

static void run_tasks(ThreadPool *pool)
{
    for (;;) {
        int task = atomic_fetch_add_explicit(&pool->next_task, 1, memory_order_relaxed);
        if (task >= pool->task_count)
            break;
        pool->fn(pool->ctx, task);
    }
    pthread_mutex_lock(&pool->mutex);
    pool->active--;
    if (pool->active == 0)
        pthread_cond_signal(&pool->done_cv);
    pthread_mutex_unlock(&pool->mutex);
}

static void *worker_main(void *arg)
{
    ThreadPool *pool = arg;
    unsigned seen = 0;
    for (;;) {
        pthread_mutex_lock(&pool->mutex);
        while (!pool->shutdown && pool->generation == seen)
            pthread_cond_wait(&pool->start_cv, &pool->mutex);
        if (pool->shutdown) {
            pthread_mutex_unlock(&pool->mutex);
            return NULL;
        }
        seen = pool->generation;
        pthread_mutex_unlock(&pool->mutex);
        run_tasks(pool);
    }
}

ThreadPool *thread_pool_create(int threads)
{
    if (threads <= 0) {
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);
        threads = cpus > 0 ? (int)cpus : 1;
    }
    if (threads > MAX_POOL_THREADS)
        threads = MAX_POOL_THREADS;
    if (threads < 1)
        threads = 1;

    ThreadPool *pool = calloc(1, sizeof(*pool));
    if (!pool)
        return NULL;
    if (pthread_mutex_init(&pool->mutex, NULL) != 0) {
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->start_cv, NULL) != 0) {
        pthread_mutex_destroy(&pool->mutex);
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->done_cv, NULL) != 0) {
        pthread_cond_destroy(&pool->start_cv);
        pthread_mutex_destroy(&pool->mutex);
        free(pool);
        return NULL;
    }
    atomic_init(&pool->next_task, 0);

    int workers = threads - 1;
    if (workers > 0) {
        pool->threads = calloc((size_t)workers, sizeof(pthread_t));
        if (!pool->threads) {
            workers = 0;
        } else {
            for (int i = 0; i < workers; i++) {
                if (pthread_create(&pool->threads[i], NULL, worker_main, pool) != 0)
                    break;
                pool->worker_count++;
            }
        }
    }
    return pool;
}

void thread_pool_destroy(ThreadPool *pool)
{
    if (!pool)
        return;
    pthread_mutex_lock(&pool->mutex);
    pool->shutdown = true;
    pool->generation++;
    pthread_cond_broadcast(&pool->start_cv);
    pthread_mutex_unlock(&pool->mutex);
    for (int i = 0; i < pool->worker_count; i++)
        pthread_join(pool->threads[i], NULL);
    free(pool->threads);
    pthread_cond_destroy(&pool->done_cv);
    pthread_cond_destroy(&pool->start_cv);
    pthread_mutex_destroy(&pool->mutex);
    free(pool);
}

int thread_pool_worker_count(const ThreadPool *pool)
{
    return pool ? pool->worker_count : 0;
}

void thread_pool_parallel_for(ThreadPool *pool, int tasks, ThreadTaskFn fn, void *ctx)
{
    if (tasks <= 0 || !fn)
        return;
    if (!pool || pool->worker_count <= 0 || tasks == 1) {
        for (int i = 0; i < tasks; i++)
            fn(ctx, i);
        return;
    }

    pthread_mutex_lock(&pool->mutex);
    pool->fn = fn;
    pool->ctx = ctx;
    pool->task_count = tasks;
    atomic_store_explicit(&pool->next_task, 0, memory_order_relaxed);
    /* The calling thread participates in run_tasks() below and decrements
     * active just like every worker, so account for it here. */
    pool->active = pool->worker_count + 1;
    pool->generation++;
    pthread_cond_broadcast(&pool->start_cv);
    pthread_mutex_unlock(&pool->mutex);

    run_tasks(pool);

    pthread_mutex_lock(&pool->mutex);
    while (pool->active > 0)
        pthread_cond_wait(&pool->done_cv, &pool->mutex);
    pool->fn = NULL;
    pool->ctx = NULL;
    pthread_mutex_unlock(&pool->mutex);
}
