#define _POSIX_C_SOURCE 200809L
#include "auth_task.h"
#include "network.h"
#include "oauth.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static pthread_t ui_thread;
static atomic_int mode, started;

int oauth_test_token(const char *json, OAuthOptions *options);
int oauth_test_wait(GCancellable *cancel);
int __real_oauth_authorize_ex(const Account *, const char *, char *, size_t, char *, size_t, OAuthOptions *);

static void tick(void)
{ struct timespec delay = {.tv_nsec = 1000000}; (void)nanosleep(&delay, NULL); }

int __wrap_oauth_authorize_ex(const Account *account, const char *secret,
    char *access, size_t capacity, char *error, size_t error_capacity, OAuthOptions *options)
{
    (void)secret;
    assert(!pthread_equal(pthread_self(), ui_thread));
    assert(strcmp(account->email, "test@example.invalid") == 0);
    atomic_store(&started, 1);
    if (atomic_load(&mode) == 2) {
        assert(options->refresh_only);
        while (!g_cancellable_is_cancelled(options->cancellable)) tick();
        return -1;
    }
    if (atomic_load(&mode) == 3) {
        options->notify(options->context, "Use the synthetic confirmation code");
        char code[64] = {0};
        if (options->read_code(options->context, code, sizeof(code)) != 0) return -1;
        assert(strcmp(code, "1234") == 0);
    }
    if (atomic_load(&mode) == 4) {
        (void)snprintf(error, error_capacity, "OAuth timeout or invalid_grant");
        return -1;
    }
    options->expires_in = 30;
    options->valid_until = oauth_access_deadline(time(NULL), 30);
    (void)snprintf(access, capacity, "synthetic-access-token");
    return 0;
}

int __wrap_network_imap_authenticate_cancelable(const Account *account, const char *user,
    const char *secret, int oauth, char *error, size_t capacity, atomic_bool *cancel)
{
    (void)account; (void)user; (void)secret; (void)oauth;
    assert(!pthread_equal(pthread_self(), ui_thread));
    atomic_store(&started, 1);
    if (atomic_load(&mode) == 2) {
        while (!atomic_load(cancel)) tick();
        return -1;
    }
    if (atomic_load(&mode) == 5) {
        (void)snprintf(error, capacity, "Login denied");
        return -1;
    }
    return 0;
}

static void task_case(int oauth, int test_mode, int cancel)
{
    char email[64] = "test@example.invalid";
    Account account = {.email = email, .imap_host = "example.invalid", .imap_port = 993};
    atomic_store(&mode, test_mode);
    atomic_store(&started, 0);
    AuthTask *task = auth_task_start(&account, email, "synthetic-password", oauth, test_mode == 2);
    assert(task != NULL);
    memset(email, 'x', strlen(email)); /* Worker owns its account and username. */
    int done = 0, code_supplied = 0;
    for (int attempt = 0; attempt < 2000; ++attempt) {
        char notice[1024]; int needs_code = 0;
        done = auth_task_poll(task, notice, sizeof(notice), &needs_code);
        if (done) break;
        if (needs_code && !code_supplied) {
            assert(strstr(notice, "synthetic") != NULL);
            if (cancel) auth_task_cancel(task);
            else auth_task_code(task, "1234");
            code_supplied = 1;
        } else if (cancel && test_mode != 3 && atomic_load(&started)) auth_task_cancel(task);
        tick();
    }
    assert(done);
    AuthResult result;
    assert(auth_task_finish(task, &result) == 0);
    if (cancel || test_mode >= 4) {
        assert(result.status != 0 && result.secret[0] == '\0');
    } else {
        assert(result.status == 0 && result.secret[0] != '\0');
        if (oauth) assert(result.valid_until > time(NULL) && result.valid_until <= time(NULL) + 30);
    }
}

static void *wait_worker(void *context)
{
    atomic_store(&started, 1);
    assert(oauth_test_wait(context) == -1);
    return NULL;
}

int main(void)
{
    ui_thread = pthread_self();
    task_case(0, 0, 0);
    task_case(1, 0, 0);
    task_case(0, 2, 1);
    task_case(1, 2, 1);
    task_case(1, 3, 0);
    task_case(1, 3, 1);
    task_case(1, 4, 0);
    task_case(1, 5, 0);
    OAuthOptions options = {0};
    assert(oauth_test_token("{\"access_token\":\"test\",\"expires_in\":60}", &options) == 0);
    assert(options.expires_in == 60 && options.valid_until <= time(NULL) + 54);
    assert(oauth_test_token("{\"access_token\":\"test\"}", &options) == 0);
    assert(options.expires_in == 300);
    assert(oauth_test_token("{\"access_token\":\"\"}", &options) == -1);
    assert(oauth_test_token("{\"access_token\":\"test\",\"expires_in\":0}", &options) == -1);
    assert(oauth_test_token("{\"access_token\":\"test\",\"expires_in\":-1}", &options) == -1);
    assert(oauth_test_token("{\"access_token\":\"test\",\"expires_in\":\"3600\"}", &options) == -1);
    assert(oauth_test_token("{\"access_token\":\"test\",\"expires_in\":9223372036854775807}", &options) == 0);
    assert(options.expires_in == 86400);
    assert(oauth_access_deadline(1000, 1) == 1001);
    assert(oauth_access_deadline(1000, 3600) == 4540);
    GCancellable *cancellable = g_cancellable_new();
    pthread_t thread;
    atomic_store(&started, 0);
    assert(pthread_create(&thread, NULL, wait_worker, cancellable) == 0);
    while (!atomic_load(&started)) tick();
    g_cancellable_cancel(cancellable);
    assert(pthread_join(thread, NULL) == 0);
    options.cancellable = cancellable;
    char token[128] = "must be cleared", error[256];
    Account account = {.email = "test@example.invalid", .oauth_client_id = "synthetic"};
    assert(__real_oauth_authorize_ex(&account, NULL, token, sizeof(token), error, sizeof(error), &options) != 0);
    assert(token[0] == '\0');
    g_object_unref(cancellable);
    puts("Authentication worker and OAuth expiry/cancellation tests passed");
    return 0;
}
