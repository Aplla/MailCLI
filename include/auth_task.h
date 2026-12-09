#ifndef MAILCLI_AUTH_TASK_H
#define MAILCLI_AUTH_TASK_H
#include "storage.h"
#include <time.h>

typedef struct AuthTask AuthTask;
typedef struct {
    int status;
    char secret[4096];
    char error[256];
    time_t valid_until;
} AuthResult;

/* Owns a snapshot of inputs. Poll/input/cancel/finish belong to the UI thread;
 * workers never access ncurses or SQLite. Finish always joins before freeing. */
AuthTask *auth_task_start(const Account *account, const char *username,
    const char *secret, int oauth, int refresh_only);
int auth_task_poll(AuthTask *task, char *notice, size_t capacity, int *needs_code);
void auth_task_code(AuthTask *task, const char *code);
void auth_task_cancel(AuthTask *task);
int auth_task_finish(AuthTask *task, AuthResult *result);
#endif
