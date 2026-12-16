#define _XOPEN_SOURCE 600
#include "../../src/ui.c"

#include <assert.h>
#include <pty.h>
#include <stdatomic.h>
#include <sys/wait.h>

static atomic_int sync_test_mode;
static atomic_int sync_test_started;
static atomic_int sync_test_finished;
static int auth_test_wait;
static int action_test_calls;

int __wrap_network_imap_authenticate_cancelable(const Account *account, const char *username,
    const char *secret, int oauth2, char *error, size_t error_size, atomic_bool *cancel)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)error; (void)error_size;
    if (!auth_test_wait) _exit(41);
    while (!atomic_load(cancel)) {
        struct timespec delay = {.tv_nsec = 1000000};
        (void)nanosleep(&delay, NULL);
    }
    return -1;
}

int __wrap_mail_application_apply_action_cancelable(const Account *account, const char *username,
    const char *secret, int oauth2, const char *mailbox, unsigned long uid, MailMessageAction action,
    char *error, size_t error_size, atomic_bool *cancel)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)mailbox;
    (void)uid; (void)action; (void)error; (void)error_size;
    action_test_calls++;
    atomic_store(cancel, 1); /* First action was acknowledged; cancel remaining UIDs. */
    return 0;
}

static atomic_int transport_started;
static int blocking_transport(atomic_bool *cancel)
{
    atomic_store(&transport_started, 1);
    while (!atomic_load(cancel)) {
        struct timespec delay = {.tv_nsec = 1000000};
        nanosleep(&delay, NULL);
    }
    return -1;
}

int __wrap_network_imap_fetch_message_full_cancelable(const Account *account, const char *username,
                                   const char *secret, int oauth2, const char *mailbox,
                                   unsigned long uid, MailMessage *message,
                                   char **body, size_t *body_length,
                                   char *error, size_t error_size, atomic_bool *cancel_requested)
{
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)mailbox;
    (void)uid;
    (void)message;
    (void)body;
    (void)body_length;
    (void)error;
    (void)error_size;
    return blocking_transport(cancel_requested);
}

int __wrap_network_imap_search_mailbox_cancelable(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, const char *query,
                               MailMessage *messages, size_t capacity, size_t *message_count,
                               char *error, size_t error_size, atomic_bool *cancel_requested)
{
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)mailbox;
    (void)query;
    (void)messages;
    (void)capacity;
    (void)message_count;
    (void)error;
    (void)error_size;
    return blocking_transport(cancel_requested);
}

int __wrap_network_imap_download_attachments_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char filenames[][256], size_t capacity,
                                size_t *count, char *error, size_t error_size, atomic_bool *cancel_requested)
{
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)mailbox;
    (void)uid;
    (void)directory;
    (void)filenames;
    (void)capacity;
    (void)count;
    (void)error;
    (void)error_size;
    return blocking_transport(cancel_requested);
}

int __wrap_network_imap_export_message_eml_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char *filename, size_t filename_size,
                                char *error, size_t error_size, atomic_bool *cancel_requested)
{
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)mailbox;
    (void)uid;
    (void)directory;
    (void)filename;
    (void)filename_size;
    (void)error;
    (void)error_size;
    return blocking_transport(cancel_requested);
}

static void *queued_cancel_worker(void *context)
{
    atomic_bool *cancel = context;
    atomic_store(&transport_started, 1);
    while (!atomic_load(cancel)) {
        struct timespec delay = {.tv_nsec = 1000000};
        nanosleep(&delay, NULL);
    }
    return NULL;
}

static void test_task_cancellation(void)
{
    MailSession session = {.oauth2 = 1, .oauth_access_valid_until = 12345};
    invalidate_rejected_access(&session, "timeout");
    assert(session.oauth_access_valid_until == 12345);
    invalidate_rejected_access(&session, "Login denied");
    assert(session.oauth_access_valid_until == 0);
#define CHECK_STOP(task, stop) do { \
    atomic_store(&(task).cancel_requested, 0); \
    (task).active = 1; \
    atomic_store(&transport_started, 0); \
    assert(mail_task_submit(&(task).thread, queued_cancel_worker, &(task).cancel_requested, &(task).cancel_requested) == 0); \
    for (int attempt = 0; attempt < 1000 && !atomic_load(&transport_started); ++attempt) { \
        struct timespec delay = {.tv_nsec = 1000000}; nanosleep(&delay, NULL); \
    } \
    assert(atomic_load(&transport_started)); \
    stop(); \
    assert(!(task).active && atomic_load(&(task).cancel_requested)); \
} while (0)
    CHECK_STOP(message_fetch_task, stop_message_fetch);
    CHECK_STOP(attachment_download_task, stop_attachment_download);
    CHECK_STOP(eml_export_task, stop_eml_export);
    CHECK_STOP(inbox_search_task, stop_inbox_search);
#undef CHECK_STOP
    InboxActionTask task = {.mutex = PTHREAD_MUTEX_INITIALIZER, .uid_count = 3,
        .uids = {1, 2, 3}, .action = MAIL_ACTION_MARK_READ};
    atomic_init(&task.cancel_requested, 0);
    (void)inbox_action_worker(&task);
    assert(action_test_calls == 1 && task.changed_count == 1 && task.changed_uids[0] == 1);
    assert(task.done && task.status == 0);
    assert(pthread_mutex_destroy(&task.mutex) == 0);
}

static void *publish_stale_sync(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&inbox_sync_task.mutex);
    inbox_sync_task.result.status = 0;
    inbox_sync_task.result.count = 1;
    inbox_sync_task.result.uidvalidity = 991;
    inbox_sync_task.result.messages[0].uid = 999;
    inbox_sync_task.done = 1;
    pthread_mutex_unlock(&inbox_sync_task.mutex);
    return NULL;
}
static void test_stale_results(sqlite3 *db, const Account *account)
{
    MailSession session = {.active = 1, .offline = 1, .account = *account};
    snprintf(session.email, sizeof(session.email), "%s", account->email);
    for (int mismatch = 0; mismatch < 3; ++mismatch) {
        strcpy(inbox_mailbox, "Archive");
        snprintf(inbox_sync_task.owner_email, sizeof(inbox_sync_task.owner_email), "%s",
            mismatch == 0 ? "different@example.invalid" : account->email);
        strcpy(inbox_sync_task.mailbox, mismatch == 1 ? "archive" : "Archive");
        inbox_sync_task.discard_result = mismatch == 2;
        inbox_sync_task.active = 1; inbox_sync_task.done = 0;
        atomic_store(&inbox_sync_task.cancel_requested, 0);
        assert(mail_task_submit(&inbox_sync_task.thread, publish_stale_sync, NULL,
            &inbox_sync_task.cancel_requested) == 0);
        while (mail_task_state(inbox_sync_task.thread) != MAIL_TASK_DONE) {
            struct timespec delay = {.tv_nsec = 1000000}; nanosleep(&delay, NULL);
        }
        size_t count = inbox_message_count;
        unsigned long uid = inbox_messages[0].uid;
        /* Model the worker's result-ready publication after its payload exits. */
        pthread_mutex_lock(&inbox_sync_task.mutex);
        inbox_sync_task.done = 1;
        pthread_mutex_unlock(&inbox_sync_task.mutex);
        poll_inbox_sync(db, &session);
        assert(!inbox_sync_task.active && inbox_message_count == count && inbox_messages[0].uid == uid);
    }
    strcpy(inbox_mailbox, "INBOX");
    inbox_action_task.active = 1;
    update_inbox(db, &session);
    assert(!inbox_sync_task.active); /* Actions precede snapshot refresh. */
    inbox_action_task.active = 0;
    assert(mail_mailbox_equal("INBOX", "inbox") && !mail_mailbox_equal("Archive", "archive"));
}

static void test_auth_dialog_cancel(const Account *account)
{
    struct winsize size = {.ws_row = 24, .ws_col = 100};
    int terminal = -1;
    assert(mail_tasks_shutdown() == 0);
    pid_t child = forkpty(&terminal, NULL, NULL, &size);
    assert(child >= 0);
    if (child == 0) {
        (void)setenv("TERM", "xterm-256color", 1);
        assert(initscr() != NULL);
        cbreak(); noecho(); keypad(stdscr, TRUE);
        auth_test_wait = 1;
        MailSession session = {.account = *account};
        (void)snprintf(session.imap_username, sizeof(session.imap_username), "%s", account->email);
        char token[4096] = {0}, error[256] = {0};
        (void)ungetch(KEY_RESIZE);
        int result = run_auth_dialog(&session, "synthetic-password", 0, 0,
            token, sizeof(token), error, sizeof(error));
        endwin();
        _exit(result == -2 && token[0] == '\0' ? 0 : 1);
    }
    char output[2048];
    assert(read(terminal, output, sizeof(output)) > 0);
    assert(write(terminal, "\033", 1) == 1);
    /* Drain the PTY so redraw output cannot block the child. */
    while (read(terminal, output, sizeof(output)) > 0) {}
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    (void)close(terminal);
}

int __wrap_network_imap_authenticate(const Account *account, const char *username,
    const char *secret, int oauth2, char *error, size_t error_size)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)error; (void)error_size;
    _exit(41);
}

int __wrap_network_imap_sync_checkpoint_modseq(const Account *account, const char *username,
    const char *secret, int oauth2, const char *mailbox, const MailMessage *cached_messages,
    size_t cached_count, unsigned long cached_uidvalidity, MailMessage *messages,
    size_t capacity, size_t *message_count, unsigned long *uidvalidity,
    char *error, size_t error_size, atomic_bool *cancel_requested, unsigned long cached_uidnext, unsigned long *uidnext, unsigned long cached_highestmodseq, unsigned long *highestmodseq)
{
    (void)cancel_requested; (void)cached_uidnext; (void)cached_highestmodseq;
    if (uidnext) *uidnext = 0;
    if (highestmodseq) *highestmodseq = 0;
    if (atomic_load(&sync_test_mode) == 2) {
        assert(capacity > 0);
        messages[0].uid = 999;
        *message_count = 0;
        *uidvalidity = 0;
        (void)snprintf(error, error_size, "Sincronização incompleta");
        return MAIL_SYNC_INCOMPLETE;
    }
    if (atomic_load(&sync_test_mode) == 1) {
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
    return -1;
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

static void test_incomplete_sync_preserves_cache(sqlite3 *db, const Account *account)
{
    MailSession session = {.active = 1, .account = *account};
    (void)snprintf(session.email, sizeof(session.email), "%s", account->email);
    (void)snprintf(session.imap_username, sizeof(session.imap_username), "%s", account->email);
    (void)snprintf(session.secret, sizeof(session.secret), "test-secret");
    (void)snprintf(inbox_mailbox, sizeof(inbox_mailbox), "INBOX");
    assert(storage_messages_load_recent_mailbox(db, account->email, inbox_mailbox,
        inbox_messages, MAILCLI_INBOX_LIMIT, &inbox_message_count, &inbox_uidvalidity) == 0);
    assert(inbox_message_count == 1 && inbox_uidvalidity == 991);
    MailMessage original = inbox_messages[0];
    atomic_store(&sync_test_mode, 2);
    update_inbox(db, &session);
    for (int attempt = 0; attempt < 200 && inbox_sync_is_active(); ++attempt) {
        poll_inbox_sync(db, &session);
        struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000L};
        (void)nanosleep(&delay, NULL);
    }
    assert(!inbox_sync_is_active());
    assert(inbox_message_count == 1 && inbox_uidvalidity == 991);
    assert(memcmp(&inbox_messages[0], &original, sizeof(original)) == 0);
    assert(strstr(inbox_notice, _("Sincronização incompleta; cache anterior preservado.")) != NULL);
    MailMessage preserved = {0};
    size_t count = 0;
    unsigned long validity = 0;
    assert(storage_messages_load_recent_mailbox(db, account->email, "INBOX",
        &preserved, 1, &count, &validity) == 0);
    assert(count == 1 && validity == 991 && preserved.uid == original.uid);
    assert(strcmp(preserved.subject, original.subject) == 0);
    assert(strcmp(preserved.body, original.body) == 0);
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

static void test_editor_buffer(void)
{
    char body[8193] = "aé\nz";
    size_t length = strlen(body), cursor = 3;
    editor_delete(body, &length, &cursor, 1);
    assert(strcmp(body, "a\nz") == 0 && cursor == 1);
    assert(editor_insert(body, &length, &cursor, "é", 2) == 0);
    assert(strcmp(body, "aé\nz") == 0 && cursor == 3);
    editor_delete(body, &length, &cursor, 0);
    assert(strcmp(body, "aéz") == 0);
    size_t row = 0;
    int column = 0;
    editor_position("ab\ncd", 5, 3, 4, &row, &column);
    assert(row == 1 && column == 0);
    assert(editor_offset_on_row("ab\ncd", 5, 4, 1, 1) == 4);
    length = 8192;
    assert(editor_insert(body, &length, &cursor, "x", 1) == -1);
}

static void test_sidebar_layout(void)
{
    assert(sidebar_width(19, 120) == 0);
    assert(sidebar_width(24, 120) == 24);
    assert(sidebar_width(40, 160) == 30);
    assert(sidebar_nav_row(NAV_INBOX, 24) == 3);
    assert(sidebar_nav_row(NAV_TRASH, 24) == 13);
    assert(sidebar_nav_row(NAV_INBOX, 40) == 5);
    assert(sidebar_nav_row(NAV_PURCHASES, 40) == 12);
    assert(sidebar_nav_row(NAV_TRASH, 40) == 17);
    for (int rows = 20; rows <= 40; ++rows) {
        for (int nav = 0; nav < NAV_COUNT; ++nav) {
            int row = sidebar_nav_row(nav, rows);
            assert(row > 1 && row < rows - 6);
            assert(row != sidebar_add_row(rows));
            for (int other = nav + 1; other < NAV_COUNT; ++other)
                assert(row != sidebar_nav_row(other, rows));
        }
    }
}

static void test_date_filter_without_global_locale_change(void)
{
    char key[11];
    const char *locale_before = setlocale(LC_TIME, NULL);
    char saved_locale[128];
    (void)snprintf(saved_locale, sizeof(saved_locale), "%s",
        locale_before != NULL ? locale_before : "");
    assert(ui_message_date_key("Fri, 11 Dec 2026 01:11:56 +0000", key) == 0);
    assert(strcmp(key, "2026-12-11") == 0);
    assert(ui_message_date_key("29 Feb 2024 10:00", key) == 0);
    assert(strcmp(key, "2024-02-29") == 0);
    assert(ui_message_date_key("29 Feb 2025 10:00", key) != 0);
    assert(ui_message_date_key("not a date", key) != 0);
    const char *locale_after = setlocale(LC_TIME, NULL);
    assert(locale_after != NULL && strcmp(saved_locale, locale_after) == 0);
}

static void test_scrolled_thread_count(void)
{
    struct winsize size = {.ws_row = 30, .ws_col = 120};
    int terminal = -1;
    pid_t child = forkpty(&terminal, NULL, NULL, &size);
    assert(child >= 0);
    if (child == 0) {
        (void)setenv("TERM", "xterm-256color", 1);
        assert(initscr() != NULL);
        inbox_message_count = inbox_visible_count = 2;
        inbox_visible_messages[0] = 0;
        inbox_visible_messages[1] = 1;
        inbox_thread_counts[0] = 1;
        inbox_thread_counts[1] = 3;
        inbox_threaded = 1;
        inbox_scroll = inbox_selected = 1;
        (void)snprintf(inbox_messages[1].subject, sizeof(inbox_messages[1].subject),
            "Grouped subject");
        draw_screen(30, 120, 1);
        char row[120];
        assert(mvinnstr(6, 0, row, sizeof(row) - 1) != ERR);
        endwin();
        _exit(strstr(row, "Grouped subject") != NULL && strstr(row, "3") != NULL ? 0 : 1);
    }
    char output[2048];
    while (read(terminal, output, sizeof(output)) > 0) {}
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    (void)close(terminal);
}

int main(void)
{
    test_editor_buffer();
    test_sidebar_layout();
    test_date_filter_without_global_locale_change();
    test_scrolled_thread_count();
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
    test_incomplete_sync_preserves_cache(db, &account);
    test_sent_copy_result(db, &account);
    test_stale_results(db, &account);
    test_task_cancellation();
    test_auth_dialog_cancel(&account);
    sqlite3_close(db);

    struct winsize size = {.ws_row = 24, .ws_col = 100};
    int terminal = -1;
    int ready[2];
    assert(pipe(ready) == 0);
    assert(mail_tasks_shutdown() == 0);
    pid_t child = forkpty(&terminal, NULL, NULL, &size);
    assert(child >= 0);
    if (child == 0) {
        close(ready[0]);
        alarm(5);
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
        char edited[8193] = {0};
        if (write(ready[1], "!", 1) != 1) _exit(53);
        close(ready[1]);
        int action = edit_message_body(child_db, account.email, "test@example.org",
            "Subject", "", "", edited);
        if (action != EDITOR_SEND || strcmp(edited, "A\n\nB") != 0) _exit(54);
        endwin();
        sqlite3_close(child_db);
        _exit(0);
    }
    close(ready[1]);
    char signal_byte;
    assert(read(ready[0], &signal_byte, 1) == 1);
    close(ready[0]);
    const char *keys = "A\r\rB\033[13;2u";
    assert(write(terminal, keys, strlen(keys)) == (ssize_t)strlen(keys));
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
    (void)snprintf(sidecar, sizeof(sidecar), "%s.lock", path); unlink(sidecar);
    puts("TUI offline tests passed");
    return 0;
}
