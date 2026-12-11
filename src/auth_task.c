#define _POSIX_C_SOURCE 200809L
#include "auth_task.h"
#include "task_queue.h"
#include "network.h"
#include "oauth.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct AuthTask {
    MailTask *thread;
    pthread_mutex_t mutex;
    pthread_cond_t input;
    atomic_bool cancel;
    GCancellable *cancellable;
    Account account;
    char *owned[6];
    char username[256], secret[4096], code[1024], notice[1024];
    int oauth, refresh_only, done, needs_code, code_ready;
    AuthResult result;
};

static void wipe(void *data, size_t size)
{ volatile unsigned char *p = data; while (size--) *p++ = 0; }

static void notify(void *context, const char *notice)
{
    AuthTask *task = context;
    (void)pthread_mutex_lock(&task->mutex);
    (void)snprintf(task->notice, sizeof(task->notice), "%s", notice);
    (void)pthread_mutex_unlock(&task->mutex);
}

static int read_code(void *context, char *code, size_t capacity)
{
    AuthTask *task = context;
    (void)pthread_mutex_lock(&task->mutex);
    task->needs_code = 1;
    while (!task->code_ready && !atomic_load(&task->cancel))
        (void)pthread_cond_wait(&task->input, &task->mutex);
    int result = -1;
    if (!atomic_load(&task->cancel) && task->code[0] && strlen(task->code) < capacity) {
        (void)snprintf(code, capacity, "%s", task->code);
        result = 0;
    }
    task->needs_code = 0;
    wipe(task->code, sizeof(task->code));
    (void)pthread_mutex_unlock(&task->mutex);
    return result;
}

static void *authorize(void *context)
{
    AuthTask *task = context;
    OAuthOptions options = {.cancellable = task->cancellable, .notify = notify,
        .read_code = read_code, .context = task, .refresh_only = task->refresh_only};
    int status = 0;
    if (task->oauth) {
        status = oauth_authorize_ex(&task->account, task->secret,
            task->result.secret, sizeof(task->result.secret), task->result.error,
            sizeof(task->result.error), &options);
        task->result.valid_until = options.valid_until;
    } else {
        memcpy(task->result.secret, task->secret, sizeof(task->result.secret));
    }
    if (status == 0) {
        char error[256] = {0};
        status = network_imap_authenticate_cancelable(&task->account, task->username,
            task->result.secret, task->oauth, error, sizeof(error), &task->cancel);
        if (status != 0) (void)snprintf(task->result.error, sizeof(task->result.error), "%s", error);
    }
    if (atomic_load(&task->cancel)) {
        status = -1;
        (void)snprintf(task->result.error, sizeof(task->result.error), "Autorização cancelada.");
    }
    task->result.status = status;
    if (status != 0) wipe(task->result.secret, sizeof(task->result.secret));
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

AuthTask *auth_task_start(const Account *account, const char *username,
    const char *secret, int oauth, int refresh_only)
{
    if (!account || !username || !secret || strlen(username) >= 256 || strlen(secret) >= 4096)
        return NULL;
    AuthTask *task = calloc(1, sizeof(*task));
    if (!task) return NULL;
    if (pthread_mutex_init(&task->mutex, NULL) != 0) { free(task); return NULL; }
    if (pthread_cond_init(&task->input, NULL) != 0) {
        (void)pthread_mutex_destroy(&task->mutex); free(task); return NULL;
    }
    atomic_init(&task->cancel, 0);
    task->account = *account;
    const char **fields[] = {&task->account.email, &task->account.imap_host,
        &task->account.smtp_host, &task->account.tls_ca_file,
        &task->account.oauth_client_id, &task->account.display_name};
    for (size_t i = 0; i < 6; ++i) {
        task->owned[i] = strdup(*fields[i] ? *fields[i] : "");
        if (!task->owned[i]) goto fail;
        *fields[i] = task->owned[i];
    }
    (void)snprintf(task->username, sizeof(task->username), "%s", username);
    (void)snprintf(task->secret, sizeof(task->secret), "%s", secret);
    task->oauth = oauth;
    task->refresh_only = refresh_only;
    task->cancellable = g_cancellable_new();
    if (mail_task_submit(&task->thread, authorize, task, &task->cancel) == 0) return task;
fail:
    for (size_t i = 0; i < 6; ++i) free(task->owned[i]);
    if (task->cancellable) g_object_unref(task->cancellable);
    (void)pthread_cond_destroy(&task->input);
    (void)pthread_mutex_destroy(&task->mutex);
    wipe(task, sizeof(*task)); free(task); return NULL;
}

int auth_task_poll(AuthTask *task, char *notice, size_t capacity, int *needs_code)
{
    (void)pthread_mutex_lock(&task->mutex);
    if (notice && capacity) (void)snprintf(notice, capacity, "%s", task->notice);
    *needs_code = task->needs_code;
    int done = task->done;
    (void)pthread_mutex_unlock(&task->mutex);
    return done;
}

void auth_task_code(AuthTask *task, const char *code)
{
    (void)pthread_mutex_lock(&task->mutex);
    (void)snprintf(task->code, sizeof(task->code), "%s", code);
    task->code_ready = 1;
    task->needs_code = 0;
    (void)pthread_cond_broadcast(&task->input);
    (void)pthread_mutex_unlock(&task->mutex);
}

void auth_task_cancel(AuthTask *task)
{
    atomic_store(&task->cancel, 1);
    g_cancellable_cancel(task->cancellable);
    (void)pthread_mutex_lock(&task->mutex);
    (void)pthread_cond_broadcast(&task->input);
    (void)pthread_mutex_unlock(&task->mutex);
}

int auth_task_finish(AuthTask *task, AuthResult *result)
{
    if (mail_task_join(task->thread) != 0) return -1;
    *result = task->result;
    for (size_t i = 0; i < 6; ++i) free(task->owned[i]);
    g_object_unref(task->cancellable);
    (void)pthread_cond_destroy(&task->input);
    (void)pthread_mutex_destroy(&task->mutex);
    wipe(task, sizeof(*task)); free(task);
    return 0;
}
