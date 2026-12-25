#ifndef THREAD_POOL_H
#define THREAD_POOL_H

/* A small persistent worker pool used for data-parallel rendering work.
 * The calling thread always participates, so the pool never needs more
 * than (cores - 1) background threads. */

typedef struct ThreadPool ThreadPool;

typedef void (*ThreadTaskFn)(void *ctx, int task);

ThreadPool *thread_pool_create(int threads);
void thread_pool_destroy(ThreadPool *pool);
int thread_pool_worker_count(const ThreadPool *pool);
void thread_pool_parallel_for(ThreadPool *pool, int tasks, ThreadTaskFn fn, void *ctx);

#endif /* THREAD_POOL_H */
