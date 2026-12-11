#define _POSIX_C_SOURCE 200809L
#include "storage.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static const char schema[] =
    "CREATE TABLE IF NOT EXISTS accounts ("
    "id INTEGER PRIMARY KEY,"
    "email TEXT NOT NULL COLLATE NOCASE UNIQUE,"
    "display_name TEXT NOT NULL,"
    "imap_host TEXT NOT NULL, imap_port INTEGER NOT NULL CHECK(imap_port BETWEEN 1 AND 65535),"
    "smtp_host TEXT NOT NULL, smtp_port INTEGER NOT NULL CHECK(smtp_port BETWEEN 1 AND 65535),"
    "provider INTEGER NOT NULL DEFAULT 0, imap_security INTEGER NOT NULL DEFAULT 1, smtp_security INTEGER NOT NULL DEFAULT 1,"
    "tls_ca_file TEXT NOT NULL DEFAULT '', oauth_client_id TEXT NOT NULL DEFAULT '',"
    "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP"
    ");";

static const char feature_schema[] =
    "CREATE TABLE IF NOT EXISTS feature_records ("
    "account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,"
    "kind TEXT NOT NULL, name TEXT NOT NULL,"
    "value1 TEXT NOT NULL DEFAULT '', value2 TEXT NOT NULL DEFAULT '',"
    "value3 TEXT NOT NULL DEFAULT '', value4 TEXT NOT NULL DEFAULT '',"
    "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
    "PRIMARY KEY(account_id,kind,name));"
    "CREATE INDEX IF NOT EXISTS feature_records_lookup ON feature_records(account_id,kind,updated_at);";

static int exec_sql(sqlite3 *db, const char *sql)
{
    char *message = NULL;
    int result = sqlite3_exec(db, sql, NULL, NULL, &message);
    if (result != SQLITE_OK) {
        fprintf(stderr, "Erro SQLite: %s\n", message != NULL ? message : sqlite3_errmsg(db));
        sqlite3_free(message);
    }
    return result == SQLITE_OK ? 0 : -1;
}

static int copy_column(sqlite3_stmt *statement, int column, char *output, size_t capacity);

static int resolve_ca_file(const char *input, char *output, size_t capacity)
{
    char resolved[PATH_MAX];
    struct stat info;
    size_t length;
    if (input == NULL || input[0] == '\0') {
        if (capacity == 0) return -1;
        output[0] = '\0';
        return 0;
    }
    if (realpath(input, resolved) == NULL || stat(resolved, &info) != 0 || !S_ISREG(info.st_mode) || access(resolved, R_OK) != 0)
        return -1;
    length = strlen(resolved);
    if (length >= capacity) return -1;
    memcpy(output, resolved, length + 1);
    return 0;
}

int storage_open(sqlite3 **db, const char *path)
{
    int result;
    sqlite3_stmt *version_statement = NULL;
    int schema_version = 0;
    int path_status;
    struct stat path_info;
    if (db == NULL || path == NULL) return -1;
    *db = NULL;
    path_status = lstat(path, &path_info);
    if ((path_status == 0 && !S_ISREG(path_info.st_mode)) ||
        (path_status != 0 && errno != ENOENT)) {
        fprintf(stderr, "O caminho do banco é inválido ou não é um arquivo regular.\n");
        return -1;
    }
    result = sqlite3_open_v2(path, db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
        SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW, NULL);
    if (result != SQLITE_OK) {
        fprintf(stderr, "Não foi possível abrir o banco: %s\n", *db != NULL ? sqlite3_errmsg(*db) : "erro de alocação");
        if (*db != NULL) sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (chmod(path, S_IRUSR | S_IWUSR) != 0) {
        fprintf(stderr, "Não foi possível restringir as permissões do banco: %s\n", strerror(errno));
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    (void)sqlite3_busy_timeout(*db, 5000);
    result = sqlite3_prepare_v2(*db, "PRAGMA user_version", -1, &version_statement, NULL);
    if (result == SQLITE_OK && sqlite3_step(version_statement) == SQLITE_ROW)
        schema_version = sqlite3_column_int(version_statement, 0);
    else result = SQLITE_ERROR;
    sqlite3_finalize(version_statement);
    if (result != SQLITE_OK || schema_version > 13) {
        fprintf(stderr, "Versão do banco mailcli não suportada.\n");
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (exec_sql(*db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;") != 0) {
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (schema_version == 13) return 0;
    if (
        exec_sql(*db, "BEGIN IMMEDIATE;") != 0 || exec_sql(*db, schema) != 0 ||
        (schema_version == 1 && exec_sql(*db,
            "ALTER TABLE accounts ADD COLUMN provider INTEGER NOT NULL DEFAULT 0;"
            "ALTER TABLE accounts ADD COLUMN imap_security INTEGER NOT NULL DEFAULT 1;"
            "ALTER TABLE accounts ADD COLUMN smtp_security INTEGER NOT NULL DEFAULT 1;") != 0) ||
        (schema_version > 0 && schema_version < 3 && exec_sql(*db, "ALTER TABLE accounts ADD COLUMN tls_ca_file TEXT NOT NULL DEFAULT '';") != 0) ||
        (schema_version > 0 && schema_version < 4 && exec_sql(*db, "ALTER TABLE accounts ADD COLUMN oauth_client_id TEXT NOT NULL DEFAULT ''; ") != 0) ||
        (schema_version < 5 && exec_sql(*db,
            "CREATE TABLE mailbox_cache (account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,"
            "mailbox TEXT NOT NULL, uidvalidity INTEGER NOT NULL CHECK(uidvalidity > 0),"
            "synced_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, PRIMARY KEY(account_id,mailbox));"
            "CREATE TABLE cached_messages (account_id INTEGER NOT NULL, mailbox TEXT NOT NULL,"
            "uidvalidity INTEGER NOT NULL, uid INTEGER NOT NULL CHECK(uid > 0),"
            "sender TEXT NOT NULL, subject TEXT NOT NULL, sent_at TEXT NOT NULL, body TEXT NOT NULL,"
            "PRIMARY KEY(account_id,mailbox,uidvalidity,uid),"
            "FOREIGN KEY(account_id,mailbox) REFERENCES mailbox_cache(account_id,mailbox) ON DELETE CASCADE);") != 0) ||
        (schema_version < 6 && exec_sql(*db,
            "CREATE TABLE local_drafts (account_id INTEGER PRIMARY KEY REFERENCES accounts(id) ON DELETE CASCADE,"
            "recipient TEXT NOT NULL DEFAULT '', subject TEXT NOT NULL DEFAULT '', body TEXT NOT NULL DEFAULT '',"
            "updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
            "CREATE TABLE contacts (account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,"
            "email TEXT NOT NULL COLLATE NOCASE, last_used TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
            "PRIMARY KEY(account_id,email));") != 0) ||
        (schema_version < 7 && exec_sql(*db,
            "ALTER TABLE cached_messages ADD COLUMN is_read INTEGER NOT NULL DEFAULT 0;"
            "ALTER TABLE cached_messages ADD COLUMN is_starred INTEGER NOT NULL DEFAULT 0;") != 0) ||
        (schema_version < 8 && exec_sql(*db,
            "ALTER TABLE cached_messages ADD COLUMN message_id TEXT NOT NULL DEFAULT '';") != 0) ||
        (schema_version < 9 && exec_sql(*db,
            "ALTER TABLE local_drafts ADD COLUMN in_reply_to TEXT NOT NULL DEFAULT '';") != 0) ||
        (schema_version < 10 && exec_sql(*db,
            "ALTER TABLE local_drafts ADD COLUMN attachment_path TEXT NOT NULL DEFAULT '';") != 0) ||
        (schema_version < 11 && exec_sql(*db,
            "ALTER TABLE cached_messages ADD COLUMN category INTEGER NOT NULL DEFAULT -1;") != 0) ||
        (schema_version < 12 && exec_sql(*db, feature_schema) != 0) ||
        (schema_version < 13 && exec_sql(*db, "ALTER TABLE mailbox_cache ADD COLUMN uidnext INTEGER NOT NULL DEFAULT 0 CHECK(uidnext BETWEEN 0 AND 4294967295);") != 0) ||
        exec_sql(*db, "PRAGMA user_version=13;") != 0 || exec_sql(*db, "COMMIT;") != 0) {
        (void)sqlite3_exec(*db, "ROLLBACK", NULL, NULL, NULL);
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    return 0;
}

int storage_feature_save(sqlite3 *db, const char *email, const char *kind, const char *name,
                         const char *value1, const char *value2,
                         const char *value3, const char *value4)
{
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "INSERT INTO feature_records(account_id,kind,name,value1,value2,value3,value4,updated_at) "
        "SELECT id,?,?,?,?,?,?,CURRENT_TIMESTAMP FROM accounts WHERE email=? COLLATE NOCASE "
        "ON CONFLICT(account_id,kind,name) DO UPDATE SET value1=excluded.value1,value2=excluded.value2,"
        "value3=excluded.value3,value4=excluded.value4,updated_at=CURRENT_TIMESTAMP";
    if (db == NULL || email == NULL || kind == NULL || name == NULL ||
        strlen(kind) > 32 || strlen(name) > 255) return -1;
    int result = sqlite3_prepare_v2(db, sql, -1, &statement, NULL);
    const char *values[] = {kind, name, value1 ? value1 : "", value2 ? value2 : "",
                            value3 ? value3 : "", value4 ? value4 : "", email};
    for (int i = 0; result == SQLITE_OK && i < 7; ++i)
        result = sqlite3_bind_text(statement, i + 1, values[i], -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_feature_load(sqlite3 *db, const char *email, const char *kind, const char *name,
                         char *value1, size_t value1_size, char *value2, size_t value2_size,
                         char *value3, size_t value3_size, char *value4, size_t value4_size)
{
    sqlite3_stmt *statement = NULL;
    const char *sql = "SELECT value1,value2,value3,value4 FROM feature_records "
        "WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) AND kind=? AND name=?";
    if (db == NULL || email == NULL || kind == NULL || name == NULL ||
        value1 == NULL || value1_size == 0 || value2 == NULL || value2_size == 0 ||
        value3 == NULL || value3_size == 0 || value4 == NULL || value4_size == 0) return -1;
    int result = sqlite3_prepare_v2(db, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 3, name, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        result = copy_column(statement, 0, value1, value1_size) == 0 &&
            copy_column(statement, 1, value2, value2_size) == 0 &&
            copy_column(statement, 2, value3, value3_size) == 0 &&
            copy_column(statement, 3, value4, value4_size) == 0 ? SQLITE_OK : SQLITE_TOOBIG;
    }
    sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : result == SQLITE_DONE ? 1 : -1;
}

int storage_feature_list(sqlite3 *db, const char *email, const char *kind,
                         char names[][256], size_t capacity, size_t *count)
{
    sqlite3_stmt *statement = NULL;
    if (db == NULL || email == NULL || kind == NULL || names == NULL || capacity == 0 || count == NULL) return -1;
    *count = 0;
    int result = sqlite3_prepare_v2(db,
        "SELECT name FROM feature_records WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) "
        "AND kind=? ORDER BY name LIMIT ?", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 3, (sqlite3_int64)capacity);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (copy_column(statement, 0, names[*count], sizeof(names[*count])) != 0) { result = SQLITE_TOOBIG; break; }
        (*count)++;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_feature_delete(sqlite3 *db, const char *email, const char *kind, const char *name)
{
    sqlite3_stmt *statement = NULL;
    if (db == NULL || email == NULL || kind == NULL || name == NULL) return -1;
    int result = sqlite3_prepare_v2(db,
        "DELETE FROM feature_records WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) AND kind=? AND name=?",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 3, name, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_messages_save_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
                                 unsigned long uidvalidity, const MailMessage *messages,
                                 size_t message_count, unsigned long uidnext)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || mailbox == NULL || mailbox[0] == '\0' ||
        uidvalidity == 0 || uidvalidity > UINT32_MAX || uidnext > UINT32_MAX ||
        (messages == NULL && message_count != 0) || message_count > MAILCLI_INBOX_LIMIT) return -1;
    for (size_t i = 0; i < message_count; ++i)
        if (messages[i].uid == 0 || messages[i].uid > INT64_MAX ||
            messages[i].category < MAIL_CATEGORY_UNKNOWN ||
            messages[i].category > MAIL_CATEGORY_PURCHASES) return -1;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    result = sqlite3_prepare_v2(db,
        "INSERT INTO mailbox_cache(account_id,mailbox,uidvalidity,synced_at,uidnext) "
        "SELECT id,?,?,CURRENT_TIMESTAMP,? FROM accounts WHERE email=? COLLATE NOCASE "
        "ON CONFLICT(account_id,mailbox) DO UPDATE SET uidvalidity=excluded.uidvalidity,synced_at=excluded.synced_at,uidnext=excluded.uidnext",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, mailbox, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 2, (sqlite3_int64)uidvalidity);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 3, (sqlite3_int64)uidnext);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 4, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    statement = NULL;
    if (result == SQLITE_DONE)
        result = sqlite3_prepare_v2(db,
            "DELETE FROM cached_messages WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) AND mailbox=?",
            -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, mailbox, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    statement = NULL;
    for (size_t i = 0; result == SQLITE_DONE && i < message_count; ++i) {
        result = sqlite3_prepare_v2(db,
            "INSERT INTO cached_messages(account_id,mailbox,uidvalidity,uid,sender,subject,sent_at,body,is_read,is_starred,message_id,category) "
            "SELECT id,?,?,?,?,?,?,?,?,?,?,? FROM accounts WHERE email=? COLLATE NOCASE",
            -1, &statement, NULL);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, mailbox, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 2, (sqlite3_int64)uidvalidity);
        if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 3, (sqlite3_int64)messages[i].uid);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 4, messages[i].from, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 5, messages[i].subject, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 6, messages[i].date, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 7, messages[i].body, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 8, messages[i].is_read != 0);
        if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 9, messages[i].is_starred != 0);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 10, messages[i].message_id, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 11, messages[i].category);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 12, email, -1, SQLITE_TRANSIENT);
        if (result == SQLITE_OK) result = sqlite3_step(statement);
        if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
        sqlite3_finalize(statement);
        statement = NULL;
    }
    if (result == SQLITE_DONE) result = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
    else (void)sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    if (result != SQLITE_OK && result != SQLITE_DONE) (void)sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return (result == SQLITE_OK || result == SQLITE_DONE) ? 0 : -1;
}

int storage_messages_save_recent_mailbox(sqlite3 *db, const char *email, const char *mailbox,
                                 unsigned long uidvalidity, const MailMessage *messages,
                                 size_t message_count)
{
    return storage_messages_save_checkpoint(db, email, mailbox, uidvalidity, messages,
        message_count, 0);
}

int storage_messages_save_recent(sqlite3 *db, const char *email, unsigned long uidvalidity,
                                 const MailMessage *messages, size_t message_count)
{
    return storage_messages_save_recent_mailbox(db, email, "INBOX", uidvalidity,
                                                 messages, message_count);
}

int storage_messages_load_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity, unsigned long *uidnext)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || mailbox == NULL || messages == NULL || capacity == 0 ||
        message_count == NULL || uidvalidity == NULL || uidnext == NULL) return -1;
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    *message_count = 0;
    *uidvalidity = 0;
    *uidnext = 0;
    result = sqlite3_prepare_v2(db,
        "SELECT mc.uidvalidity,cm.uid,cm.sender,cm.subject,cm.sent_at,cm.body,cm.is_read,cm.is_starred,cm.message_id,cm.category,mc.uidnext "
        "FROM mailbox_cache mc LEFT JOIN cached_messages cm "
        "ON cm.account_id=mc.account_id AND cm.mailbox=mc.mailbox AND cm.uidvalidity=mc.uidvalidity "
        "WHERE mc.account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) AND mc.mailbox=? "
        "ORDER BY cm.uid DESC LIMIT ?", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, mailbox, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 3, (sqlite3_int64)capacity);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        MailMessage *message = &messages[*message_count];
        *uidvalidity = (unsigned long)sqlite3_column_int64(statement, 0);
        *uidnext = (unsigned long)sqlite3_column_int64(statement, 10);
        if (sqlite3_column_type(statement, 1) == SQLITE_NULL) {
            /* The LEFT JOIN row still carries UIDVALIDITY for an empty cache. */
            result = SQLITE_OK;
            continue;
        }
        message->uid = (unsigned long)sqlite3_column_int64(statement, 1);
        (void)snprintf(message->from, sizeof(message->from), "%s", sqlite3_column_text(statement, 2));
        (void)snprintf(message->subject, sizeof(message->subject), "%s", sqlite3_column_text(statement, 3));
        (void)snprintf(message->date, sizeof(message->date), "%s", sqlite3_column_text(statement, 4));
        (void)snprintf(message->body, sizeof(message->body), "%s", sqlite3_column_text(statement, 5));
        message->is_read = sqlite3_column_int(statement, 6);
        message->is_starred = sqlite3_column_int(statement, 7);
        (void)snprintf(message->message_id, sizeof(message->message_id), "%s", sqlite3_column_text(statement, 8));
        message->category = (MailCategory)sqlite3_column_int(statement, 9);
        (*message_count)++;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) { *message_count = 0; *uidvalidity = 0; *uidnext = 0; return -1; }
    return 0;
}

int storage_messages_load_recent_mailbox(sqlite3 *db, const char *email, const char *mailbox,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity)
{
    unsigned long uidnext = 0;
    return storage_messages_load_checkpoint(db, email, mailbox, messages, capacity,
        message_count, uidvalidity, &uidnext);
}

int storage_messages_load_recent(sqlite3 *db, const char *email,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity)
{
    return storage_messages_load_recent_mailbox(db, email, "INBOX", messages,
        capacity, message_count, uidvalidity);
}

int storage_mailboxes_load_cached(sqlite3 *db, const char *email,
                                  char mailboxes[][256], size_t capacity, size_t *count)
{
    sqlite3_stmt *statement = NULL;
    if (db == NULL || email == NULL || mailboxes == NULL || capacity == 0 || count == NULL)
        return -1;
    *count = 0;
    int result = sqlite3_prepare_v2(db,
        "SELECT mailbox FROM mailbox_cache WHERE account_id="
        "(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) ORDER BY mailbox COLLATE NOCASE",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (*count == capacity || sqlite3_column_bytes(statement, 0) >= 256) {
            result = SQLITE_TOOBIG;
            break;
        }
        const unsigned char *mailbox = sqlite3_column_text(statement, 0);
        if (mailbox == NULL) { result = SQLITE_CORRUPT; break; }
        (void)snprintf(mailboxes[*count], 256, "%s", (const char *)mailbox);
        (*count)++;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) { *count = 0; return -1; }
    return 0;
}

int storage_account_add(sqlite3 *db, const Account *account)
{
    sqlite3_stmt *statement = NULL;
    char ca_path[PATH_MAX];
    const char *sql = "INSERT INTO accounts(email,display_name,imap_host,imap_port,smtp_host,smtp_port,provider,imap_security,smtp_security,tls_ca_file,oauth_client_id) VALUES(?,?,?,?,?,?,?,?,?,?,?)";
    int result;
    if (db == NULL || account == NULL || account->email == NULL || account->display_name == NULL ||
        account->imap_host == NULL || account->smtp_host == NULL || account->tls_ca_file == NULL ||
        !provider_valid_email(account->email) || !provider_valid_host(account->imap_host) ||
        !provider_valid_host(account->smtp_host) || strlen(account->display_name) > 255 ||
        (account->oauth_client_id != NULL && strlen(account->oauth_client_id) > 512) ||
        resolve_ca_file(account->tls_ca_file, ca_path, sizeof(ca_path)) != 0 || account->imap_port < 1 ||
        account->imap_port > 65535 || account->smtp_port < 1 || account->smtp_port > 65535 ||
        account->provider < MAIL_PROVIDER_CUSTOM || account->provider > MAIL_PROVIDER_ZOHO ||
        account->provider == MAIL_PROVIDER_PROTON_UNSUPPORTED ||
        (account->imap_security != MAIL_SECURITY_IMPLICIT_TLS && account->imap_security != MAIL_SECURITY_STARTTLS) ||
        (account->smtp_security != MAIL_SECURITY_IMPLICIT_TLS && account->smtp_security != MAIL_SECURITY_STARTTLS)) return -1;
    result = sqlite3_prepare_v2(db, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, account->email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, account->display_name, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 3, account->imap_host, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 4, account->imap_port);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 5, account->smtp_host, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 6, account->smtp_port);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 7, (int)account->provider);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 8, (int)account->imap_security);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 9, (int)account->smtp_security);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 10, ca_path, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 11, account->oauth_client_id != NULL ? account->oauth_client_id : "", -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_account_remove(sqlite3 *db, const char *email)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL) return -1;
    result = sqlite3_prepare_v2(db, "DELETE FROM accounts WHERE email=? COLLATE NOCASE", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result != SQLITE_DONE) fprintf(stderr, "Não foi possível remover a conta: %s\n", sqlite3_errmsg(db));
    else if (sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_account_set_ca_file(sqlite3 *db, const char *email, const char *ca_file)
{
    sqlite3_stmt *statement = NULL;
    char ca_path[PATH_MAX];
    int result;
    if (db == NULL || email == NULL || resolve_ca_file(ca_file, ca_path, sizeof(ca_path)) != 0 ||
        strlen(ca_path) >= 512) return -1;
    result = sqlite3_prepare_v2(db, "UPDATE accounts SET tls_ca_file=? WHERE email=? COLLATE NOCASE", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, ca_path, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    if (result != SQLITE_DONE) fprintf(stderr, "Não foi possível atualizar o certificado CA: %s\n", sqlite3_errmsg(db));
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_account_set_oauth_client(sqlite3 *db, const char *email, const char *client_id)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || client_id == NULL || strlen(client_id) > 512) return -1;
    result = sqlite3_prepare_v2(db, "UPDATE accounts SET oauth_client_id=? WHERE email=? COLLATE NOCASE", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, client_id, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_account_set_provider(sqlite3 *db, const char *email, MailProvider provider)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || provider == MAIL_PROVIDER_CUSTOM || provider == MAIL_PROVIDER_PROTON_UNSUPPORTED) return -1;
    result = sqlite3_prepare_v2(db, "UPDATE accounts SET provider=? WHERE email=? COLLATE NOCASE", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_int(statement, 1, (int)provider);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE && sqlite3_changes(db) == 0) result = SQLITE_NOTFOUND;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_accounts_print(sqlite3 *db)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(db, "SELECT email,display_name,imap_host,imap_port,smtp_host,smtp_port FROM accounts ORDER BY email", -1, &statement, NULL);
    int found = 0;
    if (result != SQLITE_OK) return -1;
    puts("E-mail                         IMAP                    SMTP");
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        (void)printf("%-30s %s:%d %s:%d\n",
            (const char *)sqlite3_column_text(statement, 0),
            (const char *)sqlite3_column_text(statement, 2), sqlite3_column_int(statement, 3),
            (const char *)sqlite3_column_text(statement, 4), sqlite3_column_int(statement, 5));
        found++;
    }
    if (result != SQLITE_DONE) fprintf(stderr, "Erro ao listar contas: %s\n", sqlite3_errmsg(db));
    else if (found == 0) puts("(nenhuma conta cadastrada)");
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_account_count(sqlite3 *db, int *count)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || count == NULL) return -1;
    result = sqlite3_prepare_v2(db, "SELECT count(*) FROM accounts", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_ROW) *count = sqlite3_column_int(statement, 0);
    sqlite3_finalize(statement);
    return result == SQLITE_ROW ? 0 : -1;
}

int storage_accounts_load(sqlite3 *db, char emails[][256], size_t capacity, size_t *count)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || emails == NULL || capacity == 0 || count == NULL) return -1;
    *count = 0;
    result = sqlite3_prepare_v2(db, "SELECT email FROM accounts ORDER BY email LIMIT ?", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 1, (sqlite3_int64)capacity);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        const unsigned char *email = sqlite3_column_text(statement, 0);
        if (email == NULL || strlen((const char *)email) >= sizeof(emails[0])) {
            result = SQLITE_TOOBIG;
            break;
        }
        (void)snprintf(emails[*count], sizeof(emails[0]), "%s", email);
        (*count)++;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static int copy_column(sqlite3_stmt *statement, int column, char *output, size_t capacity)
{
    const unsigned char *text = sqlite3_column_text(statement, column);
    size_t length;
    if (text == NULL || output == NULL || capacity == 0) return -1;
    length = strlen((const char *)text);
    if (length >= capacity) return -1;
    memcpy(output, text, length + 1);
    return 0;
}

int storage_account_get(sqlite3 *db, const char *email, Account *account,
                        char *email_buf, size_t email_size, char *imap_host_buf, size_t imap_host_size,
                        char *smtp_host_buf, size_t smtp_host_size,
                        char *tls_ca_file_buf, size_t tls_ca_file_size,
                        char *oauth_client_id_buf, size_t oauth_client_id_size)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || account == NULL) return -1;
    result = sqlite3_prepare_v2(db,
        "SELECT email,imap_host,imap_port,smtp_host,smtp_port,provider,imap_security,smtp_security,tls_ca_file,oauth_client_id "
        "FROM accounts WHERE email=? COLLATE NOCASE", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_ROW && copy_column(statement, 0, email_buf, email_size) == 0 &&
        copy_column(statement, 1, imap_host_buf, imap_host_size) == 0 &&
        copy_column(statement, 3, smtp_host_buf, smtp_host_size) == 0 &&
        copy_column(statement, 8, tls_ca_file_buf, tls_ca_file_size) == 0 &&
        copy_column(statement, 9, oauth_client_id_buf, oauth_client_id_size) == 0) {
        account->email = email_buf;
        account->display_name = email_buf;
        account->imap_host = imap_host_buf;
        account->imap_port = sqlite3_column_int(statement, 2);
        account->smtp_host = smtp_host_buf;
        account->smtp_port = sqlite3_column_int(statement, 4);
        account->provider = (MailProvider)sqlite3_column_int(statement, 5);
        account->imap_security = (MailSecurity)sqlite3_column_int(statement, 6);
        account->smtp_security = (MailSecurity)sqlite3_column_int(statement, 7);
        account->tls_ca_file = tls_ca_file_buf;
        account->oauth_client_id = oauth_client_id_buf;
        result = SQLITE_OK;
    } else if (result == SQLITE_ROW) result = SQLITE_TOOBIG;
    sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : -1;
}

int storage_draft_save(sqlite3 *db, const char *email, const char *recipient,
                       const char *subject, const char *body, const char *in_reply_to,
                       const char *attachment_path)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || recipient == NULL || subject == NULL || body == NULL ||
        in_reply_to == NULL || attachment_path == NULL)
        return -1;
    result = sqlite3_prepare_v2(db,
        "INSERT INTO local_drafts(account_id,recipient,subject,body,in_reply_to,attachment_path,updated_at) "
        "SELECT id,?,?,?,?,?,CURRENT_TIMESTAMP FROM accounts WHERE email=? COLLATE NOCASE "
        "ON CONFLICT(account_id) DO UPDATE SET recipient=excluded.recipient,subject=excluded.subject,"
        "body=excluded.body,in_reply_to=excluded.in_reply_to,attachment_path=excluded.attachment_path,"
        "updated_at=CURRENT_TIMESTAMP", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, recipient, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, subject, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 3, body, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 4, in_reply_to, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 5, attachment_path, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 6, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_draft_load(sqlite3 *db, const char *email, char *recipient, size_t recipient_size,
                       char *subject, size_t subject_size, char *body, size_t body_size,
                       char *in_reply_to, size_t in_reply_to_size,
                       char *attachment_path, size_t attachment_path_size)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || recipient == NULL || recipient_size == 0 ||
        subject == NULL || subject_size == 0 || body == NULL || body_size == 0 ||
        in_reply_to == NULL || in_reply_to_size == 0 ||
        attachment_path == NULL || attachment_path_size == 0) return -1;
    result = sqlite3_prepare_v2(db,
        "SELECT recipient,subject,body,in_reply_to,attachment_path FROM local_drafts "
        "WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE)",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    if (result == SQLITE_DONE) { sqlite3_finalize(statement); return 1; }
    if (result == SQLITE_ROW && copy_column(statement, 0, recipient, recipient_size) == 0 &&
        copy_column(statement, 1, subject, subject_size) == 0 &&
        copy_column(statement, 2, body, body_size) == 0 &&
        copy_column(statement, 3, in_reply_to, in_reply_to_size) == 0 &&
        copy_column(statement, 4, attachment_path, attachment_path_size) == 0) result = SQLITE_OK;
    else if (result == SQLITE_ROW) result = SQLITE_TOOBIG;
    sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : -1;
}

int storage_draft_delete(sqlite3 *db, const char *email)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL) return -1;
    result = sqlite3_prepare_v2(db,
        "DELETE FROM local_drafts WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE)",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_contact_save(sqlite3 *db, const char *account_email, const char *contact_email)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || account_email == NULL || contact_email == NULL || contact_email[0] == '\0') return -1;
    result = sqlite3_prepare_v2(db,
        "INSERT INTO contacts(account_id,email,last_used) "
        "SELECT id,?,CURRENT_TIMESTAMP FROM accounts WHERE email=? COLLATE NOCASE "
        "ON CONFLICT(account_id,email) DO UPDATE SET last_used=CURRENT_TIMESTAMP",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, contact_email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, account_email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int storage_contacts_recent(sqlite3 *db, const char *account_email,
                            char contacts[][256], size_t capacity, size_t *count)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || account_email == NULL || contacts == NULL || capacity == 0 || count == NULL) return -1;
    *count = 0;
    result = sqlite3_prepare_v2(db,
        "SELECT email FROM contacts WHERE account_id=(SELECT id FROM accounts WHERE email=? COLLATE NOCASE) "
        "ORDER BY last_used DESC LIMIT ?", -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, account_email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 2, (sqlite3_int64)capacity);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (copy_column(statement, 0, contacts[*count], sizeof(contacts[*count])) != 0) {
            result = SQLITE_TOOBIG;
            break;
        }
        (*count)++;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) { *count = 0; return -1; }
    return 0;
}

static int ensure_dir(const char *path)
{
    if (mkdir(path, S_IRWXU) == 0 || errno == EEXIST) {
        struct stat info;
        return stat(path, &info) == 0 && S_ISDIR(info.st_mode) ? 0 : -1;
    }
    return -1;
}

const char *storage_default_path(void)
{
    static char path[PATH_MAX];
    char directory[PATH_MAX];
    const char *base = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    int count;
    if (base != NULL && base[0] == '/') {
        count = snprintf(directory, sizeof(directory), "%s/mailcli", base);
    } else {
        if (home == NULL || home[0] != '/') return NULL;
        count = snprintf(directory, sizeof(directory), "%s/.local/share", home);
        if (count < 0 || (size_t)count >= sizeof(directory) || ensure_dir(directory) != 0) return NULL;
        count = snprintf(directory, sizeof(directory), "%s/.local/share/mailcli", home);
    }
    if (count < 0 || (size_t)count >= sizeof(directory) || ensure_dir(directory) != 0) return NULL;
    if (chmod(directory, S_IRWXU) != 0) return NULL;
    count = snprintf(path, sizeof(path), "%s/mailcli.sqlite3", directory);
    return count < 0 || (size_t)count >= sizeof(path) ? NULL : path;
}
