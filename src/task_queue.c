#include "task_queue.h"
#include <pthread.h>
#include <stdlib.h>

struct MailTask {
    void *(*run)(void *);
    void *payload;
    atomic_bool *cancel;
    MailTaskState state;
};
static struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    pthread_t workers[MAIL_TASK_WORKERS];
    MailTask *queue[MAIL_TASK_CAPACITY];
    size_t head, count, handles, workers_count;
    int stopping;
} pool = {.mutex = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

static void *worker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&pool.mutex);
    for (;;) {
        while (pool.count == 0 && !pool.stopping)
            pthread_cond_wait(&pool.changed, &pool.mutex);
        if (pool.count == 0 && pool.stopping) break;
        MailTask *task = pool.queue[pool.head];
        pool.head = (pool.head + 1) % MAIL_TASK_CAPACITY;
        pool.count--;
        task->state = MAIL_TASK_RUNNING;
        pthread_mutex_unlock(&pool.mutex);
        /* Even cancelled jobs run to publish their typed cancellation result. */
        task->run(task->payload);
        pthread_mutex_lock(&pool.mutex);
        task->state = MAIL_TASK_DONE;
        pthread_cond_broadcast(&pool.changed);
    }
    pthread_mutex_unlock(&pool.mutex);
    return NULL;
}

int mail_task_submit(MailTask **output, void *(*run)(void *), void *payload,
                     atomic_bool *cancel)
{
    if (!output || !run || !cancel) return -1;
    *output = NULL;
    MailTask *task = calloc(1, sizeof(*task));
    if (!task) return -1;
    *task = (MailTask){.run = run, .payload = payload, .cancel = cancel,
        .state = MAIL_TASK_QUEUED};
    pthread_mutex_lock(&pool.mutex);
    if (pool.stopping || pool.handles == MAIL_TASK_CAPACITY) goto fail;
    /* A partial pool is still usable if the OS refuses an additional worker. */
    while (pool.workers_count < MAIL_TASK_WORKERS) {
        if (pthread_create(&pool.workers[pool.workers_count], NULL, worker, NULL) != 0) break;
        pool.workers_count++;
    }
    if (!pool.workers_count) goto fail;
    pool.queue[(pool.head + pool.count) % MAIL_TASK_CAPACITY] = task;
    pool.count++;
    pool.handles++;
    *output = task;
    pthread_cond_broadcast(&pool.changed);
    pthread_mutex_unlock(&pool.mutex);
    return 0;
fail:
    pthread_mutex_unlock(&pool.mutex);
    free(task);
    return -1;
}

MailTaskState mail_task_state(MailTask *task)
{
    pthread_mutex_lock(&pool.mutex);
    MailTaskState state = task->state;
    pthread_mutex_unlock(&pool.mutex);
    return state;
}

void mail_task_cancel(MailTask *task)
{
    if (task) atomic_store(task->cancel, 1);
}

int mail_task_join(MailTask *task)
{
    if (!task) return -1;
    pthread_mutex_lock(&pool.mutex);
    while (task->state != MAIL_TASK_DONE)
        pthread_cond_wait(&pool.changed, &pool.mutex);
    pool.handles--;
    pthread_mutex_unlock(&pool.mutex);
    free(task);
    return 0;
}

int mail_tasks_shutdown(void)
{
    pthread_mutex_lock(&pool.mutex);
    if (pool.handles || pool.stopping) {
        pthread_mutex_unlock(&pool.mutex);
        return -1;
    }
    pool.stopping = 1;
    size_t count = pool.workers_count;
    pthread_cond_broadcast(&pool.changed);
    pthread_mutex_unlock(&pool.mutex);
    for (size_t i = 0; i < count; ++i) pthread_join(pool.workers[i], NULL);
    pthread_mutex_lock(&pool.mutex);
    pool.workers_count = 0;
    pool.stopping = 0;
    pool.head = 0;
    pthread_mutex_unlock(&pool.mutex);
    return 0;
}
