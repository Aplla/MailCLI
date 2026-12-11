#ifndef MAILCLI_TASK_QUEUE_H
#define MAILCLI_TASK_QUEUE_H
#include <stdatomic.h>
#include <stdint.h>

#define MAIL_TASK_WORKERS 4
#define MAIL_TASK_CAPACITY 16

typedef struct MailTask MailTask;
typedef enum { MAIL_TASK_QUEUED, MAIL_TASK_RUNNING, MAIL_TASK_DONE } MailTaskState;
/* Single owner submits/joins each handle. The payload (including result/error)
 * and cancel flag must outlive join; workers never free caller data. No SQLite
 * or UI operations belong in callbacks. Poll DONE or join before reading output.
 * Submission is bounded and nonblocking. All workers use the same FIFO queue. */
int mail_task_submit(MailTask **task, void *(*run)(void *), void *payload,
                     atomic_bool *cancel);
MailTaskState mail_task_state(MailTask *task);
void mail_task_cancel(MailTask *task);
int mail_task_join(MailTask *task);
/* Call after joining owned tasks. Rejects shutdown with outstanding handles;
 * permits a later restart. Must be called before fork in tests. */
int mail_tasks_shutdown(void);
#endif
