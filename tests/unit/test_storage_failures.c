#define _POSIX_C_SOURCE 200809L
#include "storage.h"
#include "mailbox_service.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int scalar(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    assert(sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW);
    int value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}
static void integrity(sqlite3 *db)
{
    sqlite3_stmt *stmt = NULL;
    assert(sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW);
    assert(strcmp((const char *)sqlite3_column_text(stmt, 0), "ok") == 0);
    sqlite3_finalize(stmt);
    assert(scalar(db, "SELECT count(*) FROM pragma_foreign_key_check") == 0);
}
static int migration_action;
static int authorize(void *unused, int action, const char *arg1, const char *arg2,
    const char *database, const char *trigger)
{
    (void)unused; (void)database; (void)trigger;
    if (action == SQLITE_PRAGMA && arg1 && arg2 && strcmp(arg1, "user_version") == 0 &&
        strcmp(arg2, "15") == 0) {
        if (migration_action == 2) _exit(73);
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}
static int migration_extension(sqlite3 *db, char **error, const sqlite3_api_routines *api)
{
    (void)error; (void)api;
    return sqlite3_set_authorizer(db, authorize, NULL);
}
void test_storage_failures(void)
{
    char path[] = "/tmp/mailcli-failures-XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0); close(fd);
    sqlite3 *db = NULL, *other = NULL;
    assert(storage_open(&db, path) == 0);
    Account account = {"fault@example.invalid", "Fault", "imap.example.invalid", 993,
        "smtp.example.invalid", 465, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    assert(storage_account_add(db, &account) == 0);
    MailMessage first = {.uid = 10, .category = MAIL_CATEGORY_PRIMARY};
    assert(storage_messages_save_checkpoint_modseq(db, account.email, "INBOX", 42,
        &first, 1, 11, 22) == 0);
    assert(storage_open(&other, path) == 0);
    sqlite3_busy_timeout(other, 1);
    assert(sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
    assert(storage_messages_save_checkpoint(other, account.email, "INBOX", 43, &first, 1, 50) != 0);
    assert(sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(other);
    MailMessage output[2]; MailSnapshot snapshot;
    assert(mail_mailbox_load(db, account.email, "INBOX", output, 2, &snapshot) == 0);
    assert(snapshot.uidnext == 11 && snapshot.highestmodseq == 22 &&
        snapshot.uidvalidity == 42 && snapshot.count == 1);
    snapshot.status = MAIL_SYNC_INCOMPLETE;
    assert(mail_mailbox_publish(db, account.email, "INBOX", output, &snapshot) != 0);
    /* Real SQLITE_FULL from a disposable database with its page ceiling fixed. */
    int pages = scalar(db, "PRAGMA page_count");
    char pragma[80]; snprintf(pragma, sizeof(pragma), "PRAGMA max_page_count=%d", pages);
    assert(sqlite3_exec(db, pragma, NULL, NULL, NULL) == SQLITE_OK);
    MailMessage *many = calloc(MAILCLI_INBOX_LIMIT, sizeof(*many)); assert(many);
    for (size_t i = 0; i < MAILCLI_INBOX_LIMIT; ++i) {
        many[i].uid = i + 1; many[i].category = MAIL_CATEGORY_PRIMARY;
        memset(many[i].body, 'x', sizeof(many[i].body) - 1);
    }
    assert(storage_messages_save_checkpoint(db, account.email, "INBOX", 99, many, MAILCLI_INBOX_LIMIT, 301) != 0);
    free(many);
    assert(mail_mailbox_load(db, account.email, "INBOX", output, 2, &snapshot) == 0);
    assert(snapshot.uidnext == 11 && snapshot.uidvalidity == 42 && snapshot.count == 1);
    integrity(db); sqlite3_close(db);
    /* Kill a transaction after changing persistent rows, before COMMIT. */
    pid_t child = fork(); assert(child >= 0);
    if (child == 0) {
        assert(storage_open(&db, path) == 0);
        assert(sqlite3_exec(db, "BEGIN IMMEDIATE; DELETE FROM cached_messages; UPDATE mailbox_cache SET uidnext=999,highestmodseq=888;", NULL, NULL, NULL) == SQLITE_OK);
        _exit(72);
    }
    int status; assert(waitpid(child, &status, 0) == child && WEXITSTATUS(status) == 72);
    assert(storage_open(&db, path) == 0);
    assert(mail_mailbox_load(db, account.email, "INBOX", output, 2, &snapshot) == 0);
    assert(snapshot.uidnext == 11 && snapshot.highestmodseq == 22 && snapshot.count == 1); integrity(db);
    /* Build the immediately previous schema without relying on DROP COLUMN. */
    assert(sqlite3_exec(db, "PRAGMA foreign_keys=OFF; BEGIN;"
        "CREATE TABLE old_cache(account_id INTEGER NOT NULL,mailbox TEXT NOT NULL,uidvalidity INTEGER NOT NULL,synced_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,PRIMARY KEY(account_id,mailbox));"
        "INSERT INTO old_cache SELECT account_id,mailbox,uidvalidity,synced_at FROM mailbox_cache;"
        "DROP TABLE mailbox_cache; ALTER TABLE old_cache RENAME TO mailbox_cache; PRAGMA user_version=12; COMMIT;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    for (int mode = 1; mode <= 2; ++mode) {
        child = fork(); assert(child >= 0);
        if (child == 0) {
            migration_action = mode;
            assert(sqlite3_auto_extension((void (*)(void))migration_extension) == SQLITE_OK);
            assert(storage_open(&db, path) != 0 && db == NULL);
            _exit(74);
        }
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
        assert(WEXITSTATUS(status) == (mode == 2 ? 73 : 74));
        assert(sqlite3_open(path, &db) == SQLITE_OK);
        storage_test_apply_key(db);
        assert(scalar(db, "PRAGMA user_version") == 12);
        assert(scalar(db, "SELECT count(*) FROM pragma_table_info('mailbox_cache') WHERE name='uidnext'") == 0);
        integrity(db); sqlite3_close(db);
    }
    assert(storage_open(&db, path) == 0 && scalar(db, "PRAGMA user_version") == 15);
    assert(mail_mailbox_load(db, account.email, "INBOX", output, 2, &snapshot) == 0);
    assert(snapshot.uidnext == 0 && snapshot.highestmodseq == 0 && snapshot.count == 1); integrity(db);
    sqlite3_close(db); unlink(path);
    char lock_path[sizeof(path) + 8]; (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path); unlink(lock_path);
    puts("Storage contention, SQLITE_FULL, interrupted writes/migrations and checkpoint recovery passed");
}
