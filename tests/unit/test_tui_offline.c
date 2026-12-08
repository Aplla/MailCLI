#define _XOPEN_SOURCE 600
#include "../../src/ui.c"

#include <assert.h>
#include <pty.h>
#include <stdatomic.h>
#include <sys/wait.h>

static atomic_int sync_test_mode;
static atomic_int sync_test_started;
static atomic_int sync_test_finished;

int __wrap_network_imap_authenticate(const Account *account, const char *username,
    const char *secret, int oauth2, char *error, size_t error_size)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)error; (void)error_size;
    _exit(41);
}

int __wrap_network_imap_fetch_mailbox_cached_cancelable(const Account *account, const char *username,
    const char *secret, int oauth2, const char *mailbox, const MailMessage *cached_messages,
    size_t cached_count, unsigned long cached_uidvalidity, MailMessage *messages,
    size_t capacity, size_t *message_count, unsigned long *uidvalidity,
    char *error, size_t error_size, atomic_bool *cancel_requested)
{
    if (atomic_load(&sync_test_mode)) {
        atomic_store(&sync_test_started, 1);
        while (!atomic_load(cancel_requested)) {
            struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000L};
            (void)nanosleep(&delay, NULL);
        }
        atomic_store(&sync_test_finished, 1);
        return -1;
    }
    (void)account; (void)username; (void)secret; (void)oauth2; (void)mailbox;
    (void)cached_messages; (void)cached_count; (void)cached_uidvalidity; (void)messages;
    (void)capacity; (void)message_count; (void)uidvalidity; (void)error; (void)error_size;
    _exit(42);
}

static void test_sync_shutdown_join(sqlite3 *db, const Account *account)
{
    MailSession session = {0};
    session.active = 1;
    (void)snprintf(session.email, sizeof(session.email), "%s", account->email);
    (void)snprintf(session.imap_username, sizeof(session.imap_username), "%s", account->email);
    (void)snprintf(session.secret, sizeof(session.secret), "%s", "test-secret");
    session.account = *account;
    atomic_store(&sync_test_mode, 1);
    update_inbox(db, &session);
    for (int attempt = 0; attempt < 100 && !atomic_load(&sync_test_started); ++attempt) {
        struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000L};
        (void)nanosleep(&delay, NULL);
    }
    assert(atomic_load(&sync_test_started));
    stop_inbox_sync();
    assert(atomic_load(&sync_test_finished));
    assert(!inbox_sync_is_active());
    atomic_store(&sync_test_mode, 0);
}

int __wrap_oauth_login_mode_load(const char *email, char *mode, size_t capacity)
{
    (void)email; (void)mode; (void)capacity;
    _exit(43);
}

int __wrap_oauth_password_load(const char *email, char *password, size_t capacity)
{
    (void)email; (void)password; (void)capacity;
    _exit(44);
}

int __wrap_oauth_has_refresh_token(const char *email)
{
    (void)email;
    _exit(45);
}

int __wrap_oauth_authorize(sqlite3 *db, const Account *account, char *access_token,
    size_t token_capacity, char *error, size_t error_capacity)
{
    (void)db; (void)account; (void)access_token; (void)token_capacity;
    (void)error; (void)error_capacity;
    _exit(46);
}

int __wrap_network_smtp_send_with_copy(const Account *account, const char *username,
        const char *secret, int oauth2, const char *recipient, const char *subject,
        const char *body, const char *reply, const char *attachment,
        char *error, size_t error_size, atomic_bool *cancel_requested,
        const char *imap_username, const char *sent_mailbox)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)recipient;
    (void)subject; (void)body; (void)reply; (void)attachment; (void)cancel_requested;
    assert(imap_username && imap_username[0]);
    assert(sent_mailbox && strcmp(sent_mailbox, "Sent") == 0);
    (void)snprintf(error, error_size, "Sent copy unconfirmed");
    return 1;
}

static void test_sent_copy_result(sqlite3 *db, Account *account)
{
    assert(storage_feature_save(db, account->email, "preferences", "sent-mailbox", "Sent", "", "", "") == 0);
    assert(storage_feature_save(db, account->email, "schedule", "1-test", "dest@example.invalid", "Test", "body", "") == 0);
    char error[256];
    assert(smtp_send_background(db, account, account->email, "test-secret", 0,
        "dest@example.invalid", "Test", "body", NULL, NULL, "1-test", error, sizeof(error)) == 1);
    finish_smtp_send(db, 1); /* joins even when shutdown overlaps the result */
    assert(!smtp_send_task.active);
    char names[2][256]; size_t count = 0;
    assert(storage_feature_list(db, account->email, "schedule", names, 2, &count) == 0);
    assert(count == 0);
    assert(strstr(inbox_notice, "Do not resend"));
    assert(storage_feature_delete(db, account->email, "preferences", "sent-mailbox") == 0);
}

int main(void)
{
    char path[] = "/tmp/mailcli-tui-offline-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    sqlite3 *db = NULL;
    assert(storage_open(&db, path) == 0);
    Account account = {"offline@example.org", "Offline", "imap.example.org", 993,
        "smtp.example.org", 465, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    assert(storage_account_add(db, &account) == 0);
    MailMessage message = {0};
    message.uid = 73;
    (void)snprintf(message.subject, sizeof(message.subject), "Cached subject");
    (void)snprintf(message.body, sizeof(message.body), "Cached body");
    assert(storage_messages_save_recent_mailbox(db, account.email, "INBOX", 991,
        &message, 1) == 0);
    test_sync_shutdown_join(db, &account);
    test_sent_copy_result(db, &account);
    sqlite3_close(db);

    struct winsize size = {.ws_row = 24, .ws_col = 100};
    int terminal = -1;
    pid_t child = forkpty(&terminal, NULL, NULL, &size);
    assert(child >= 0);
    if (child == 0) {
        (void)setenv("TERM", "xterm-256color", 1);
        (void)setlocale(LC_ALL, "C.UTF-8");
        sqlite3 *child_db = NULL;
        if (storage_open(&child_db, path) != 0 || initscr() == NULL) _exit(50);
        cbreak(); noecho(); keypad(stdscr, TRUE);
        MailSession session = {0};
        if (start_session(child_db, account.email, &session, 1) != 0) _exit(51);
        if (!session.offline || inbox_message_count != 1 ||
            inbox_messages[0].uid != 73 || strcmp(inbox_messages[0].body, "Cached body") != 0)
            _exit(52);
        endwin();
        sqlite3_close(child_db);
        _exit(0);
    }
    char buffer[512];
    while (read(terminal, buffer, sizeof(buffer)) > 0) {}
    close(terminal);
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    unlink(path);
    char sidecar[sizeof(path) + 8];
    (void)snprintf(sidecar, sizeof(sidecar), "%s-wal", path); unlink(sidecar);
    (void)snprintf(sidecar, sizeof(sidecar), "%s-shm", path); unlink(sidecar);
    puts("TUI offline tests passed");
    return 0;
}
