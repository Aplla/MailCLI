#define _POSIX_C_SOURCE 200809L
#include "storage.h"
#include "mailbox_service.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void test_provider_detection(void);
void test_application_use_case_validation(void);
void test_network_input_validation(void);
void test_network_fetch_cache_validation(void);
void test_network_remote_search_validation(void);
void test_network_message_categories(void);
void test_network_html_to_text(void);
void test_network_mime_text_decode(void);
void test_network_mime_rejects_invalid_transfer_encoding(void);
void test_network_mime_boundary_must_start_a_line(void);
void test_network_mime_large_body(void);
void test_network_mime_imap_wrapper(void);
void test_network_imap_fetch_flags_parser(void);
void test_network_imap_mailbox_utf7(void);
void test_network_apply_remote_flags(void);
void test_network_sync_cancel_before_connect(void);
void test_network_smtp_cancel_before_connect(void);
void test_network_mailbox_list_cancel_before_connect(void);
void test_network_mail_buffer_limits(void);
void test_network_mime_fixtures(void);
void test_network_mime_filename_parameters(void);

static void test_v2_schema_migration(void)
{
    char path[] = "/tmp/mailcli-v2-migration-XXXXXX";
    int fd = mkstemp(path);
    sqlite3 *legacy = NULL;
    sqlite3 *db = NULL;
    int count = -1;
    assert(fd >= 0);
    close(fd);
    assert(sqlite3_open(path, &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy,
        "CREATE TABLE accounts (id INTEGER PRIMARY KEY,email TEXT NOT NULL UNIQUE,display_name TEXT NOT NULL,"
        "imap_host TEXT NOT NULL,imap_port INTEGER NOT NULL,smtp_host TEXT NOT NULL,smtp_port INTEGER NOT NULL,"
        "provider INTEGER NOT NULL DEFAULT 0,imap_security INTEGER NOT NULL DEFAULT 1,smtp_security INTEGER NOT NULL DEFAULT 1);"
        "PRAGMA user_version=2;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);
    assert(storage_open(&db, path) == 0);
    assert(storage_account_count(db, &count) == 0 && count == 0);
    sqlite3_stmt *column = NULL;
    assert(sqlite3_prepare_v2(db,
        "SELECT 1 FROM pragma_table_info('accounts') WHERE name='tls_ca_file'", -1,
        &column, NULL) == SQLITE_OK);
    assert(sqlite3_step(column) == SQLITE_ROW);
    sqlite3_finalize(column);
    sqlite3_close(db);
    unlink(path);
    { char lock_path[sizeof(path) + 8]; (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path); unlink(lock_path); }
    {
        char sidecar[sizeof(path) + 8];
        (void)snprintf(sidecar, sizeof(sidecar), "%s-wal", path);
        unlink(sidecar);
        (void)snprintf(sidecar, sizeof(sidecar), "%s-shm", path);
        unlink(sidecar);
    }
}

static void test_v3_oauth_migration(void)
{
    char path[] = "/tmp/mailcli-v3-migration-XXXXXX";
    int fd = mkstemp(path); sqlite3 *legacy = NULL, *db = NULL; int count = -1;
    assert(fd >= 0); close(fd);
    assert(sqlite3_open(path, &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy,
        "CREATE TABLE accounts (id INTEGER PRIMARY KEY,email TEXT NOT NULL UNIQUE,display_name TEXT NOT NULL,"
        "imap_host TEXT NOT NULL,imap_port INTEGER NOT NULL,smtp_host TEXT NOT NULL,smtp_port INTEGER NOT NULL,"
        "provider INTEGER NOT NULL DEFAULT 0,imap_security INTEGER NOT NULL DEFAULT 1,smtp_security INTEGER NOT NULL DEFAULT 1,"
        "tls_ca_file TEXT NOT NULL DEFAULT ''); PRAGMA user_version=3;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);
    assert(storage_open(&db, path) == 0);
    assert(storage_account_count(db, &count) == 0 && count == 0);
    sqlite3_close(db); unlink(path);
    { char lock_path[sizeof(path) + 8]; (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path); unlink(lock_path); }
    { char sidecar[sizeof(path) + 8];
      (void)snprintf(sidecar, sizeof(sidecar), "%s-wal", path); unlink(sidecar);
      (void)snprintf(sidecar, sizeof(sidecar), "%s-shm", path); unlink(sidecar); }
}

static void test_exported_v2_without_version(void)
{
    char path[] = "/tmp/mailcli-v2-exported-XXXXXX";
    int fd = mkstemp(path);
    sqlite3 *db = NULL;
    sqlite3_stmt *column = NULL;
    assert(fd >= 0);
    close(fd);
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    storage_test_apply_key(db);
    assert(sqlite3_exec(db,
        "CREATE TABLE accounts (id INTEGER PRIMARY KEY,email TEXT NOT NULL UNIQUE,display_name TEXT NOT NULL,"
        "imap_host TEXT NOT NULL,imap_port INTEGER NOT NULL,smtp_host TEXT NOT NULL,smtp_port INTEGER NOT NULL,"
        "provider INTEGER NOT NULL DEFAULT 0,imap_security INTEGER NOT NULL DEFAULT 1,"
        "smtp_security INTEGER NOT NULL DEFAULT 1);", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    assert(storage_open(&db, path) == 0);
    assert(sqlite3_prepare_v2(db,
        "SELECT 1 FROM pragma_table_info('accounts') WHERE name='tls_ca_file'", -1,
        &column, NULL) == SQLITE_OK);
    assert(sqlite3_step(column) == SQLITE_ROW);
    sqlite3_finalize(column);
    sqlite3_close(db);
    unlink(path);
    char lock_path[sizeof(path) + 8];
    (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    unlink(lock_path);
}

void test_storage_failures(void);

int main(void)
{
    char path[] = "/tmp/mailcli-storage-test-XXXXXX";
    int fd = mkstemp(path);
    sqlite3 *db = NULL;
    int count = -1;
    Account loaded = {0};
    char email_buffer[256], imap_buffer[256], smtp_buffer[256], ca_buffer[512];
    MailMessage input_messages[2] = {{0}}, output_messages[4] = {{0}};
    MailMessage search_messages[4] = {{0}};
    char cached_mailboxes[8][256] = {{0}};
    size_t cached_mailbox_count = 0;
    size_t output_count = 0, contact_count = 0;
    unsigned long uidvalidity = 0;
    char draft_recipient[256], draft_subject[513], draft_body[8193];
    char draft_reply_to[256], draft_attachment[512];
    char contacts[5][256] = {{0}};
    Account account = {"dev@example.org", "Developer", "imap.example.org", 993, "smtp.example.org", 465,
                       MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    test_provider_detection();
    test_application_use_case_validation();
    test_network_input_validation();
    test_network_fetch_cache_validation();
    test_network_remote_search_validation();
    test_network_message_categories();
    test_network_html_to_text();
    test_network_mime_text_decode();
    test_network_mime_rejects_invalid_transfer_encoding();
    test_network_mime_boundary_must_start_a_line();
    test_network_mime_large_body();
    test_network_mime_imap_wrapper();
    test_network_imap_fetch_flags_parser();
    test_network_imap_mailbox_utf7();
    test_network_apply_remote_flags();
    test_network_sync_cancel_before_connect();
    test_network_smtp_cancel_before_connect();
    test_network_mailbox_list_cancel_before_connect();
    test_network_mail_buffer_limits();
    test_network_mime_fixtures();
    test_network_mime_filename_parameters();
    test_storage_failures();
    test_v2_schema_migration();
    test_v3_oauth_migration();
    test_exported_v2_without_version();
    assert(fd >= 0);
    close(fd);
    assert(storage_open(&db, path) == 0);
    {
        FILE *database_file = fopen(path, "rb");
        char header[16] = {0};
        assert(database_file != NULL && fread(header, 1, sizeof(header), database_file) == sizeof(header));
        fclose(database_file);
        assert(memcmp(header, "SQLite format 3", 15) != 0);
    }
    assert(storage_account_count(db, &count) == 0 && count == 0);
    assert(storage_account_add(db, &account) == 0);
    assert(storage_account_set_ca_file(db, account.email, path) == 0);
    input_messages[0].uid = 23;
    (void)snprintf(input_messages[0].from, sizeof(input_messages[0].from), "sender@example.net");
    (void)snprintf(input_messages[0].subject, sizeof(input_messages[0].subject), "Mensagem de teste");
    (void)snprintf(input_messages[0].date, sizeof(input_messages[0].date), "Mon, 01 Jan 2024 10:00:00 +0000");
    (void)snprintf(input_messages[0].body, sizeof(input_messages[0].body), "Conteúdo local");
    input_messages[0].is_read = 1;
    input_messages[0].is_starred = 1;
    input_messages[0].category = MAIL_CATEGORY_UPDATES;
    (void)snprintf(input_messages[0].message_id, sizeof(input_messages[0].message_id), "<m23@example.net>");
    input_messages[1] = input_messages[0];
    input_messages[1].uid = 7;
    input_messages[1].category = MAIL_CATEGORY_SOCIAL;
    (void)snprintf(input_messages[1].subject, sizeof(input_messages[1].subject), "Outra mensagem");
    assert(storage_messages_save_recent_mailbox(db, account.email, "INBOX", 111,
        input_messages, 2) == 0);
    assert(storage_messages_search_local(db, account.email, "INBOX", "Mensagem de teste",
        search_messages, 4, &output_count) == 0);
    assert(output_count == 1 && search_messages[0].uid == 23);
    assert(storage_messages_search_local(db, account.email, "INBOX", "local",
        search_messages, 4, &output_count) == 0);
    assert(output_count == 2 &&
        (search_messages[0].uid == 23 || search_messages[1].uid == 23));
    assert(storage_messages_search_local(db, account.email, "Arquivo", "Mensagem de teste",
        search_messages, 4, &output_count) == 0 && output_count == 0);
    assert(storage_messages_search_local(db, "outra@example.org", "INBOX", "Mensagem",
        search_messages, 4, &output_count) == 0 && output_count == 0);
    assert(storage_messages_search_local(db, account.email, "INBOX", "\" OR *",
        search_messages, 4, &output_count) == 0);
    assert(storage_messages_search_local(db, account.email, "INBOX", "",
        search_messages, 4, &output_count) != 0 && output_count == 0);
    MailMessage rollback_messages[2] = {input_messages[0], input_messages[1]};
    rollback_messages[0].uid = 31;
    rollback_messages[1].uid = 32;
    (void)snprintf(rollback_messages[1].subject, sizeof(rollback_messages[1].subject),
        "Rejeitar gravação");
    assert(sqlite3_exec(db,
        "CREATE TRIGGER reject_mail_cache BEFORE INSERT ON cached_messages "
        "WHEN NEW.subject='Rejeitar gravação' BEGIN SELECT RAISE(ABORT,'test'); END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(storage_messages_save_recent_mailbox(db, account.email, "INBOX", 444,
        rollback_messages, 2) != 0);
    assert(storage_messages_load_recent_mailbox(db, account.email, "INBOX",
        output_messages, 4, &output_count, &uidvalidity) == 0);
    assert(uidvalidity == 111 && output_count == 2);
    assert(output_messages[0].uid == 23 && output_messages[1].uid == 7);
    assert(sqlite3_exec(db, "DROP TRIGGER reject_mail_cache", NULL, NULL, NULL) == SQLITE_OK);
    input_messages[0].uid = 52;
    input_messages[0].category = MAIL_CATEGORY_PROMOTIONS;
    (void)snprintf(input_messages[0].subject, sizeof(input_messages[0].subject), "Mensagem arquivada");
    assert(storage_messages_save_recent_mailbox(db, account.email, "Arquivo", 222,
        input_messages, 1) == 0);
    assert(storage_messages_load_recent_mailbox(db, account.email, "INBOX",
        output_messages, 4, &output_count, &uidvalidity) == 0);
    assert(uidvalidity == 111 && output_count == 2);
    assert(output_messages[0].uid == 23 && output_messages[0].is_read && output_messages[0].is_starred);
    assert(output_messages[0].category == MAIL_CATEGORY_UPDATES);
    assert(strcmp(output_messages[0].message_id, "<m23@example.net>") == 0);
    rollback_messages[0].uid = 31;
    (void)snprintf(rollback_messages[0].subject, sizeof(rollback_messages[0].subject),
        "Updated cache entry");
    (void)snprintf(rollback_messages[0].body, sizeof(rollback_messages[0].body),
        "replacement indexed body");
    assert(storage_messages_save_recent_mailbox(db, account.email, "INBOX", 111,
        rollback_messages, 1) == 0);
    assert(storage_messages_search_local(db, account.email, "INBOX", "Mensagem de teste",
        search_messages, 4, &output_count) == 0 && output_count == 0);
    assert(storage_messages_load_recent_mailbox(db, account.email, "Arquivo",
        output_messages, 4, &output_count, &uidvalidity) == 0);
    assert(uidvalidity == 222 && output_count == 1 && output_messages[0].uid == 52);
    assert(output_messages[0].category == MAIL_CATEGORY_PROMOTIONS);
    input_messages[0].uid = 53;
    input_messages[0].category = MAIL_CATEGORY_PURCHASES;
    (void)snprintf(input_messages[0].body, sizeof(input_messages[0].body),
        "Antes\n<!--[if false]><!-->\nDepois");
    assert(storage_messages_save_recent_mailbox(db, account.email, "Compras", 333,
        input_messages, 1) == 0);
    assert(storage_messages_load_recent_mailbox(db, account.email, "Compras",
        output_messages, 4, &output_count, &uidvalidity) == 0);
    assert(uidvalidity == 333 && output_count == 1 && output_messages[0].category == MAIL_CATEGORY_PURCHASES);
    assert(mail_mailbox_load_recent(db, account.email, "Compras", output_messages, 4,
        &output_count, &uidvalidity) == 0);
    assert(output_count == 1 && strcmp(output_messages[0].body, "Antes\nDepois") == 0);
    assert(storage_mailboxes_load_cached(db, account.email, cached_mailboxes, 8,
        &cached_mailbox_count) == 0 && cached_mailbox_count == 3);
    int saw_inbox = 0, saw_archive = 0, saw_purchases = 0;
    for (size_t i = 0; i < cached_mailbox_count; ++i) {
        if (strcmp(cached_mailboxes[i], "INBOX") == 0) saw_inbox = 1;
        if (strcmp(cached_mailboxes[i], "Arquivo") == 0) saw_archive = 1;
        if (strcmp(cached_mailboxes[i], "Compras") == 0) saw_purchases = 1;
    }
    assert(saw_inbox && saw_archive && saw_purchases);
    assert(storage_draft_save(db, account.email, "destino@example.net", "Rascunho",
        "Texto", "<origem@example.net>", "/tmp/anexo.txt") == 0);
    assert(storage_draft_load(db, account.email, draft_recipient, sizeof(draft_recipient),
        draft_subject, sizeof(draft_subject), draft_body, sizeof(draft_body),
        draft_reply_to, sizeof(draft_reply_to), draft_attachment, sizeof(draft_attachment)) == 0);
    assert(strcmp(draft_recipient, "destino@example.net") == 0);
    assert(strcmp(draft_subject, "Rascunho") == 0 && strcmp(draft_body, "Texto") == 0);
    assert(strcmp(draft_reply_to, "<origem@example.net>") == 0);
    assert(strcmp(draft_attachment, "/tmp/anexo.txt") == 0);
    assert(storage_contact_save(db, account.email, "destino@example.net") == 0);
    assert(storage_contact_save(db, account.email, "outro@example.net") == 0);
    assert(storage_contacts_recent(db, account.email, contacts, 5, &contact_count) == 0);
    assert(contact_count == 2);
    assert((strcmp(contacts[0], "outro@example.net") == 0 || strcmp(contacts[1], "outro@example.net") == 0));
    assert(storage_draft_delete(db, account.email) == 0);
    assert(storage_account_count(db, &count) == 0 && count == 1);
    assert(storage_account_add(db, &account) != 0);
    sqlite3_close(db);
    assert(storage_open(&db, path) == 0);
    assert(storage_account_count(db, &count) == 0 && count == 1);
    assert(storage_account_get(db, account.email, &loaded, email_buffer, sizeof(email_buffer),
                               imap_buffer, sizeof(imap_buffer), smtp_buffer, sizeof(smtp_buffer),
                               ca_buffer, sizeof(ca_buffer), (char[513]){0}, 513) == 0);
    assert(strcmp(ca_buffer, path) == 0);
    assert(storage_account_set_ca_file(db, account.email, "") == 0);
    assert(storage_account_remove(db, "DEV@example.org") == 0);
    assert(storage_account_remove(db, account.email) != 0);
    assert(storage_account_count(db, &count) == 0 && count == 0);
    sqlite3_close(db);
    unlink(path);
    { char lock_path[sizeof(path) + 8]; (void)snprintf(lock_path, sizeof(lock_path), "%s.lock", path); unlink(lock_path); }
    {
        char sidecar[sizeof(path) + 8];
        (void)snprintf(sidecar, sizeof(sidecar), "%s-wal", path);
        unlink(sidecar);
        (void)snprintf(sidecar, sizeof(sidecar), "%s-shm", path);
        unlink(sidecar);
    }
    puts("storage tests passed");
    return 0;
}
