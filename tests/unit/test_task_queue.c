#define _POSIX_C_SOURCE 200809L
#include "task_queue.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

typedef struct { atomic_bool cancel; atomic_int entered; int result; } Job;
static void *wait_cancel(void *context)
{
    Job *job = context;
    atomic_store(&job->entered, 1);
    while (!atomic_load(&job->cancel)) {
        struct timespec delay = {.tv_nsec = 1000000};
        nanosleep(&delay, NULL);
    }
    job->result = 42;
    return NULL;
}
int main(void)
{
    for (int cycle = 0; cycle < 3; ++cycle) {
        Job jobs[MAIL_TASK_CAPACITY + 1] = {0};
        MailTask *tasks[MAIL_TASK_CAPACITY + 1] = {0};
        for (size_t i = 0; i < MAIL_TASK_CAPACITY; ++i)
            assert(mail_task_submit(&tasks[i], wait_cancel, &jobs[i], &jobs[i].cancel) == 0);
        assert(mail_task_submit(&tasks[MAIL_TASK_CAPACITY], wait_cancel,
            &jobs[MAIL_TASK_CAPACITY], &jobs[MAIL_TASK_CAPACITY].cancel) == -1);
        assert(mail_tasks_shutdown() == -1); /* Cannot abandon borrowed payloads. */
        for (size_t i = 0; i < MAIL_TASK_CAPACITY; ++i) mail_task_cancel(tasks[i]);
        for (size_t i = 0; i < MAIL_TASK_CAPACITY; ++i) {
            assert(mail_task_join(tasks[i]) == 0);
            assert(jobs[i].result == 42 && atomic_load(&jobs[i].entered));
        }
        assert(mail_tasks_shutdown() == 0);
    }
    puts("Bounded task queue, queued cancellation and restart tests passed");
    return 0;
}
