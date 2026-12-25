#include "thread_pool.h"
#include "test_util.h"

#include <pthread.h>

#define TASK_COUNT 2000

typedef struct {
    int offset;
    int values[TASK_COUNT];
    pthread_mutex_t mutex;
    int order_check;
} PoolTest;

static void task_write(void *ctx, int task)
{
    PoolTest *test = ctx;
    if (task < 0 || task >= TASK_COUNT) {
        pthread_mutex_lock(&test->mutex);
        test->order_check = -1;
        pthread_mutex_unlock(&test->mutex);
        return;
    }
    test->values[task] = task * 3 + test->offset;
}

static void test_inline_fallback(void)
{
    PoolTest test;
    memset(&test, 0, sizeof(test));
    test.offset = 5;
    pthread_mutex_init(&test.mutex, NULL);

    thread_pool_parallel_for(NULL, TASK_COUNT, task_write, &test);
    for (int i = 0; i < TASK_COUNT; i++)
        TEST_CHECK_INT(test.values[i], i * 3 + 5);
    TEST_CHECK_INT(test.order_check, 0);

    ThreadPool *single = thread_pool_create(1);
    TEST_CHECK(single != NULL);
    if (single) {
        TEST_CHECK_INT(thread_pool_worker_count(single), 0);
        memset(test.values, 0, sizeof(test.values));
        test.offset = 7;
        thread_pool_parallel_for(single, TASK_COUNT, task_write, &test);
        for (int i = 0; i < TASK_COUNT; i++)
            TEST_CHECK_INT(test.values[i], i * 3 + 7);
        thread_pool_destroy(single);
    }
    pthread_mutex_destroy(&test.mutex);
}

static void test_parallel_pool(void)
{
    ThreadPool *pool = thread_pool_create(4);
    TEST_CHECK(pool != NULL);
    if (!pool)
        return;
    int workers = thread_pool_worker_count(pool);
    TEST_CHECK(workers >= 0 && workers <= 3);

    PoolTest test;
    memset(&test, 0, sizeof(test));
    pthread_mutex_init(&test.mutex, NULL);
    for (int round = 0; round < 8; round++) {
        test.offset = round * 11;
        memset(test.values, 0xff, sizeof(test.values));
        thread_pool_parallel_for(pool, TASK_COUNT, task_write, &test);
        for (int i = 0; i < TASK_COUNT; i++)
            TEST_CHECK_INT(test.values[i], i * 3 + test.offset);
    }
    TEST_CHECK_INT(test.order_check, 0);

    /* Fewer tasks than workers and zero tasks must both work. */
    test.offset = 1;
    memset(test.values, 0, sizeof(test.values));
    thread_pool_parallel_for(pool, 2, task_write, &test);
    TEST_CHECK_INT(test.values[0], 1);
    TEST_CHECK_INT(test.values[1], 4);
    thread_pool_parallel_for(pool, 0, task_write, &test);
    thread_pool_parallel_for(pool, 5, NULL, &test);

    pthread_mutex_destroy(&test.mutex);
    thread_pool_destroy(pool);
}

int main(void)
{
    test_inline_fallback();
    test_parallel_pool();
    return test_summary("thread_pool");
}
