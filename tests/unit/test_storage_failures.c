#define _POSIX_C_SOURCE 200809L
#include "storage.h"
#include "mailbox_service.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void test_real_cache_key_flow(void)
{
    char directory[] = "/tmp/mailcli-key-flow-XXXXXX";
    assert(mkdtemp(directory) != NULL);
    char path[256], key_path[260], saved_key[266], legacy[256];
    assert(snprintf(path, sizeof(path), "%s/cache.sqlite3", directory) > 0);
    assert(snprintf(key_path, sizeof(key_path), "%s.key", path) > 0);
    assert(snprintf(saved_key, sizeof(saved_key), "%s.saved", key_path) > 0);
    assert(snprintf(legacy, sizeof(legacy), "%s/legacy.sqlite3", directory) > 0);
    sqlite3 *db = NULL;
    storage_test_cache_flow("correct-test-passphrase", 0);
    assert(storage_open(&db, path) == 0);
    assert(sqlite3_exec(db, "CREATE TABLE key_flow_marker(value INTEGER); INSERT INTO key_flow_marker VALUES(7)",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    struct stat info;
    assert(stat(key_path, &info) == 0 && S_ISREG(info.st_mode) && (info.st_mode & 077) == 0);
    storage_test_cache_flow("incorrect-test-passphrase", 0);
    assert(storage_open(&db, path) != 0 && db == NULL);
    assert(stat(key_path, &info) == 0);
    storage_test_cache_flow("correct-test-passphrase", 0);
    assert(storage_open(&db, path) == 0);
    assert(scalar(db, "SELECT value FROM key_flow_marker") == 7);
    sqlite3_close(db);
    assert(rename(key_path, saved_key) == 0);
    storage_test_cache_flow("correct-test-passphrase", 0);
    assert(storage_open(&db, path) != 0 && db == NULL);
    assert(rename(saved_key, key_path) == 0);
    storage_test_cache_flow("correct-test-passphrase", 0);
    assert(storage_open(&db, path) == 0);
    assert(scalar(db, "SELECT value FROM key_flow_marker") == 7);
    sqlite3_close(db);

    assert(sqlite3_open(legacy, &db) == SQLITE_OK);
    assert(sqlite3_exec(db, "CREATE TABLE marker(value INTEGER); INSERT INTO marker VALUES(11)",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    pid_t child = fork(); assert(child >= 0);
    if (child == 0) {
        storage_test_cache_flow("correct-test-passphrase", 1);
        assert(storage_open(&db, legacy) != 0);
        _exit(78);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 79);
    assert(sqlite3_open(legacy, &db) == SQLITE_OK);
    assert(scalar(db, "SELECT value FROM marker") == 11);
    sqlite3_close(db);
    storage_test_cache_flow("correct-test-passphrase", 0);
    assert(storage_open(&db, legacy) == 0);
    assert(scalar(db, "SELECT value FROM marker") == 11);
    sqlite3_close(db);
    storage_test_cache_flow(NULL, 0);

    DIR *entries = opendir(directory); assert(entries != NULL);
    struct dirent *entry;
    while ((entry = readdir(entries)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        char file[300];
        assert(snprintf(file, sizeof(file), "%s/%s", directory, entry->d_name) > 0);
        assert(unlink(file) == 0);
    }
    closedir(entries);
    assert(rmdir(directory) == 0);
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
    test_real_cache_key_flow();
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
    /* Older encrypted exports kept all tables but lost the user_version header. */
    assert(sqlite3_exec(db, "PRAGMA user_version=0", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    assert(storage_open(&db, path) == 0 && scalar(db, "PRAGMA user_version") == 15);
    assert(mail_mailbox_load(db, account.email, "INBOX", output, 2, &snapshot) == 0);
    assert(snapshot.count == 1); integrity(db);
    sqlite3_close(db); unlink(path);
    char lock_path[sizeof(path) + 8]; (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path); unlink(lock_path);
    puts("Storage contention, SQLITE_FULL, interrupted writes/migrations and checkpoint recovery passed");
}
