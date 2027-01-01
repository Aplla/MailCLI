#define _POSIX_C_SOURCE 200809L
#include "cli.h"
#include "i18n.h"
#include "network.h"
#include "oauth.h"
#include "storage.h"
#include "version.h"

#include <assert.h>
#include <errno.h>
#include <locale.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pty.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TEST_EMAIL "offline-test@example.invalid"

static int login_mode_load_calls;
static int password_load_calls;
static int refresh_token_check_calls;
static int oauth_authorize_calls;
static int imap_authenticate_calls;
static int imap_fetch_calls;
static int imap_fetch_result;

int __wrap_network_imap_find_sent_mailbox(const Account *account, const char *username,
        const char *secret, int oauth2, char mailbox[256], char *error, size_t error_size)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)error; (void)error_size;
    (void)snprintf(mailbox, 256, "%s", "Enviados/台北");
    return 0;
}

int __wrap_oauth_login_mode_load(const char *email, char *mode, size_t capacity)
{
    (void)email;
    login_mode_load_calls++;
    if (capacity < sizeof("password")) return -1;
    (void)snprintf(mode, capacity, "%s", "password");
    return 0;
}

int __wrap_oauth_password_load(const char *email, char *password, size_t capacity)
{
    (void)email;
    password_load_calls++;
    if (capacity < sizeof("test-only-secret")) return -1;
    (void)snprintf(password, capacity, "%s", "test-only-secret");
    return 0;
}

int __wrap_oauth_has_refresh_token(const char *email)
{
    (void)email;
    refresh_token_check_calls++;
    return 0;
}

int __wrap_oauth_authorize_with_client_secret(sqlite3 *db, const Account *account,
        const char *client_secret_override, char *access_token,
        size_t token_capacity, char *error, size_t error_capacity)
{
    (void)db;
    (void)account;
    (void)client_secret_override;
    (void)access_token;
    (void)token_capacity;
    oauth_authorize_calls++;
    if (error_capacity > 0) (void)snprintf(error, error_capacity, "%s", "unexpected OAuth call");
    return -1;
}

int __wrap_oauth_login_mode_store(const char *email, const char *mode)
{
    (void)email;
    (void)mode;
    return 0;
}

int __wrap_oauth_credential_export(const char *email, const char *kind,
        char *value, size_t capacity)
{
    (void)email;
    (void)kind;
    if (capacity > 0) value[0] = '\0';
    return 1;
}

int __wrap_oauth_credential_import(const char *email, const char *kind, const char *value)
{
    (void)email;
    (void)kind;
    (void)value;
    return 0;
}

int __wrap_oauth_forget(const char *email)
{
    (void)email;
    return 0;
}

int __wrap_network_imap_authenticate(const Account *account, const char *username,
        const char *secret, int oauth2, char *error, size_t error_size)
{
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)error;
    (void)error_size;
    imap_authenticate_calls++;
    return 0;
}

int __wrap_network_imap_list_mailboxes_cancelable(const Account *account,
    const char *username, const char *secret, int oauth2, char mailboxes[][256],
    size_t capacity, size_t *count, char *error, size_t error_size,
    atomic_bool *cancel_requested)
{
    (void)account; (void)username; (void)secret; (void)oauth2; (void)cancel_requested;
    if (error && error_size) error[0] = '\0';
    if (!mailboxes || !count || capacity < 2) return -1;
    (void)snprintf(mailboxes[0], 256, "INBOX");
    (void)snprintf(mailboxes[1], 256, "Sent Items");
    *count = 2;
    return 0;
}

int __wrap_network_imap_sync_checkpoint_modseq(const Account *account, const char *username,
        const char *secret, int oauth2, const char *mailbox,
        const MailMessage *cached_messages, size_t cached_count,
        unsigned long cached_uidvalidity, MailMessage *messages, size_t capacity,
        size_t *message_count, unsigned long *uidvalidity, char *error, size_t error_size, atomic_bool *cancel_requested, unsigned long cached_uidnext, unsigned long *uidnext, unsigned long cached_highestmodseq, unsigned long *highestmodseq)
{
    (void)cancel_requested; (void)cached_uidnext; (void)cached_highestmodseq;
    if (uidnext) *uidnext = 0;
    if (highestmodseq) *highestmodseq = 0;
    (void)account;
    (void)username;
    (void)secret;
    (void)oauth2;
    (void)mailbox;
    (void)cached_messages;
    (void)cached_count;
    (void)cached_uidvalidity;
    (void)error;
    (void)error_size;
    imap_fetch_calls++;
    if (capacity == 0) return -1;
    memset(&messages[0], 0, sizeof(messages[0]));
    messages[0].uid = 42;
    messages[0].category = MAIL_CATEGORY_PRIMARY;
    (void)snprintf(messages[0].from, sizeof(messages[0].from), "%s", "sender@example.net");
    (void)snprintf(messages[0].subject, sizeof(messages[0].subject), "%s", "Online test subject");
    (void)snprintf(messages[0].date, sizeof(messages[0].date), "%s", "2026-12-03");
    *message_count = 1;
    *uidvalidity = 123;
    if (imap_fetch_result != 0) {
        *message_count = 0;
        *uidvalidity = 0;
        (void)snprintf(error, error_size, "Sincronização incompleta; cache anterior preservado.");
        return imap_fetch_result;
    }
    return 0;
}

static int test_send_result;
static int test_send_calls;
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
    test_send_calls++;
    (void)snprintf(error, error_size, "%s", test_send_result == 1
        ? "SMTP accepted the message, but the Sent copy was not confirmed. Do not resend."
        : "SMTP rejected the message.");
    return test_send_result;
}

static void reset_call_counts(void)
{
    login_mode_load_calls = 0;
    password_load_calls = 0;
    refresh_token_check_calls = 0;
    oauth_authorize_calls = 0;
    imap_authenticate_calls = 0;
    imap_fetch_calls = 0;
}

static void assert_no_auth_or_network_calls(void)
{
    assert(login_mode_load_calls == 0);
    assert(password_load_calls == 0);
    assert(refresh_token_check_calls == 0);
    assert(oauth_authorize_calls == 0);
    assert(imap_authenticate_calls == 0);
    assert(imap_fetch_calls == 0);
}

static int run_cli_captured(int argc, char **argv, char *output, size_t output_capacity)
{
    FILE *capture = tmpfile();
    int saved_stdout, saved_stderr, result;
    size_t bytes_read;
    assert(capture != NULL);
    saved_stdout = dup(STDOUT_FILENO);
    saved_stderr = dup(STDERR_FILENO);
    assert(saved_stdout >= 0 && saved_stderr >= 0);
    assert(dup2(fileno(capture), STDOUT_FILENO) >= 0);
    assert(dup2(fileno(capture), STDERR_FILENO) >= 0);

    result = cli_run(argc, argv);
    (void)fflush(stdout);
    (void)fflush(stderr);

    assert(dup2(saved_stdout, STDOUT_FILENO) >= 0);
    assert(dup2(saved_stderr, STDERR_FILENO) >= 0);
    (void)close(saved_stdout);
    (void)close(saved_stderr);
    rewind(capture);
    bytes_read = fread(output, 1, output_capacity - 1, capture);
    output[bytes_read] = '\0';
    (void)fclose(capture);
    return result;
}

static void create_cached_test_account(void)
{
    sqlite3 *db = NULL;
    Account account = {
        .email = TEST_EMAIL,
        .display_name = "Offline test account",
        .imap_host = "imap.example.invalid",
        .imap_port = 993,
        .smtp_host = "smtp.example.invalid",
        .smtp_port = 465,
        .provider = MAIL_PROVIDER_CUSTOM,
        .imap_security = MAIL_SECURITY_IMPLICIT_TLS,
        .smtp_security = MAIL_SECURITY_IMPLICIT_TLS,
        .tls_ca_file = "",
        .oauth_client_id = "test-client-id"
    };
    MailMessage message = {.uid = 41, .category = MAIL_CATEGORY_PRIMARY};
    assert(storage_open(&db, storage_default_path()) == 0);
    assert(storage_account_add(db, &account) == 0);
    (void)snprintf(message.from, sizeof(message.from), "%s", "cached-sender@example.net");
    (void)snprintf(message.subject, sizeof(message.subject), "%s", "Offline cached subject");
    (void)snprintf(message.date, sizeof(message.date), "%s", "2026-12-03");
    (void)snprintf(message.body, sizeof(message.body), "%s", "Cached body for the offline test.");
    assert(storage_messages_save_recent_mailbox(db, TEST_EMAIL, "INBOX", 77,
        &message, 1) == 0);
    assert(storage_contact_save(db, TEST_EMAIL, "person@example.net") == 0);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void remove_test_data(const char *root)
{
    char path[4096];
    (void)snprintf(path, sizeof(path), "%s/mailcli/mailcli.sqlite3-wal", root);
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "%s/mailcli/mailcli.sqlite3-shm", root);
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "%s/mailcli/mailcli.sqlite3", root);
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "%s/mailcli/mailcli.sqlite3.lock", root);
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "%s/mailcli", root);
    assert(rmdir(path) == 0);
    assert(rmdir(root) == 0);
}

static int run_backup_with_passphrase(const char *operation, const char *path,
                                      const char *passphrase)
{
    int terminal = -1;
    pid_t child = forkpty(&terminal, NULL, NULL, NULL);
    assert(child >= 0);
    if (child == 0) {
        char *args[] = {"mailcli", "config", (char *)operation, (char *)path, NULL};
        _exit(cli_run(4, args));
    }

    char output[4096] = {0};
    size_t used = 0;
    int supplied = 0;
    int status = 0;
    for (;;) {
        struct pollfd descriptor = {.fd = terminal, .events = POLLIN};
        int ready = poll(&descriptor, 1, 10000);
        if (ready < 0 && errno == EINTR) continue;
        assert(ready > 0);
        if (descriptor.revents & (POLLIN | POLLHUP)) {
            ssize_t amount = read(terminal, output + used, sizeof(output) - used - 1);
            if (amount <= 0) break;
            used += (size_t)amount;
            output[used] = '\0';
            if (!supplied && (strstr(output, "passphrase") || strstr(output, "senha de backup"))) {
                struct termios attributes;
                int echo_disabled = 0;
                for (int attempt = 0; attempt < 100; ++attempt) {
                    if (tcgetattr(terminal, &attributes) == 0 && !(attributes.c_lflag & ECHO)) {
                        echo_disabled = 1;
                        break;
                    }
                    struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000L};
                    (void)nanosleep(&delay, NULL);
                }
                assert(echo_disabled);
                char line[256];
                int line_length = snprintf(line, sizeof(line), "%s\n", passphrase);
                assert(line_length > 0 && (size_t)line_length < sizeof(line));
                assert(write(terminal, line, (size_t)line_length) == line_length);
                supplied = 1;
            }
            if (used >= sizeof(output) - 256) break;
        }
    }
    (void)close(terminal);
    assert(waitpid(child, &status, 0) == child);
    assert(supplied);
    assert(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void delete_test_account(const char *email)
{
    sqlite3 *db = NULL;
    assert(storage_open(&db, storage_default_path()) == 0);
    sqlite3_stmt *statement = NULL;
    assert(sqlite3_prepare_v2(db, "DELETE FROM accounts WHERE email=? COLLATE NOCASE",
        -1, &statement, NULL) == SQLITE_OK);
    assert(sqlite3_bind_text(statement, 1, email, -1, SQLITE_TRANSIENT) == SQLITE_OK);
    assert(sqlite3_step(statement) == SQLITE_DONE);
    sqlite3_finalize(statement);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void create_v1_backup(const char *path)
{
    static const char json[] =
        "{\"format\":\"mailcli-config-v1\",\"accounts\":[{"
        "\"email\":\"legacy-backup@example.invalid\","
        "\"imap_host\":\"imap.example.invalid\","
        "\"smtp_host\":\"smtp.example.invalid\","
        "\"tls_ca_file\":\"\",\"oauth_client_id\":\"\","
        "\"imap_port\":993,\"smtp_port\":465,\"provider\":0,"
        "\"imap_security\":1,\"smtp_security\":1,\"credentials\":{}}]}";
    const unsigned char magic[8] = {'M','C','L','I','B','K','0','1'};
    unsigned char salt[16] = {0}, nonce[12] = {0}, key[32], tag[16];
    unsigned char length_bytes[4];
    unsigned char *cipher = malloc(sizeof(json));
    assert(cipher != NULL);
    memset(salt, 0x31, sizeof(salt));
    memset(nonce, 0x72, sizeof(nonce));
    assert(PKCS5_PBKDF2_HMAC("test-backup-passphrase", 22, salt, sizeof(salt),
        310000, EVP_sha256(), sizeof(key), key) == 1);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    assert(ctx != NULL);
    int written = 0, final_length = 0;
    assert(EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1);
    assert(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), NULL) == 1);
    assert(EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce) == 1);
    assert(EVP_EncryptUpdate(ctx, NULL, &written, magic, sizeof(magic)) == 1);
    assert(EVP_EncryptUpdate(ctx, cipher, &written, (const unsigned char *)json,
        (int)(sizeof(json) - 1)) == 1);
    assert(EVP_EncryptFinal_ex(ctx, cipher + written, &final_length) == 1);
    assert(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) == 1);
    EVP_CIPHER_CTX_free(ctx);
    size_t cipher_length = (size_t)(written + final_length);
    length_bytes[0] = (unsigned char)(cipher_length >> 24);
    length_bytes[1] = (unsigned char)(cipher_length >> 16);
    length_bytes[2] = (unsigned char)(cipher_length >> 8);
    length_bytes[3] = (unsigned char)cipher_length;
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(magic, 1, sizeof(magic), file) == sizeof(magic));
    assert(fwrite(salt, 1, sizeof(salt), file) == sizeof(salt));
    assert(fwrite(nonce, 1, sizeof(nonce), file) == sizeof(nonce));
    assert(fwrite(tag, 1, sizeof(tag), file) == sizeof(tag));
    assert(fwrite(length_bytes, 1, sizeof(length_bytes), file) == sizeof(length_bytes));
    assert(fwrite(cipher, 1, cipher_length, file) == cipher_length);
    assert(fclose(file) == 0);
    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(cipher, sizeof(json));
    free(cipher);
}

static void create_backup_variant(const char *source, const char *destination,
                                  long mutation_offset, int truncate_last,
                                  int append_extra)
{
    FILE *input = fopen(source, "rb");
    assert(input != NULL && fseek(input, 0, SEEK_END) == 0);
    long length = ftell(input);
    assert(length > 0);
    rewind(input);
    FILE *output = fopen(destination, "wb");
    assert(output != NULL);
    long limit = truncate_last ? length - 1 : length;
    for (long offset = 0; offset < limit; ++offset) {
        int byte = fgetc(input);
        assert(byte != EOF);
        if (offset == mutation_offset) byte ^= 1;
        assert(fputc(byte, output) != EOF);
    }
    if (append_extra) assert(fputc(0xa5, output) != EOF);
    assert(fclose(input) == 0 && fclose(output) == 0);
}

static int run_backup_rejected_without_password(const char *path)
{
    int terminal = -1;
    pid_t child = forkpty(&terminal, NULL, NULL, NULL);
    assert(child >= 0);
    if (child == 0) {
        char *args[] = {"mailcli", "config", "import", (char *)path, NULL};
        _exit(cli_run(4, args));
    }
    char output[1024] = {0};
    size_t used = 0;
    int status = 0;
    for (;;) {
        struct pollfd descriptor = {.fd = terminal, .events = POLLIN};
        int ready = poll(&descriptor, 1, 10000);
        if (ready < 0 && errno == EINTR) continue;
        assert(ready > 0);
        if (descriptor.revents & (POLLIN | POLLHUP)) {
            ssize_t amount = read(terminal, output + used, sizeof(output) - used - 1);
            if (amount <= 0) break;
            used += (size_t)amount;
            output[used] = '\0';
            assert(strstr(output, "Backup passphrase:") == NULL);
        }
    }
    (void)close(terminal);
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) != 0);
    return WEXITSTATUS(status);
}

static void test_backup_v1_and_v2(const char *root)
{
    char v2_path[4096], v1_path[4096], variant_path[4096];
    (void)snprintf(v2_path, sizeof(v2_path), "%s/config-v2.backup", root);
    (void)snprintf(v1_path, sizeof(v1_path), "%s/config-v1.backup", root);
    (void)snprintf(variant_path, sizeof(variant_path), "%s/config-v2-variant.backup", root);
    assert(run_backup_with_passphrase("export", v2_path,
        "test-backup-passphrase") == 0);
    FILE *file = fopen(v2_path, "rb");
    assert(file != NULL);
    unsigned char magic[8], kdf_id, iterations_bytes[4];
    assert(fread(magic, 1, sizeof(magic), file) == sizeof(magic));
    assert(memcmp(magic, "MCLIBK02", 8) == 0);
    assert(fread(&kdf_id, 1, 1, file) == 1 && kdf_id == 1);
    assert(fread(iterations_bytes, 1, sizeof(iterations_bytes), file) == sizeof(iterations_bytes));
    assert((((unsigned)iterations_bytes[0] << 24) | ((unsigned)iterations_bytes[1] << 16) |
        ((unsigned)iterations_bytes[2] << 8) | (unsigned)iterations_bytes[3]) == 600000U);
    assert(fclose(file) == 0);
    assert(run_backup_with_passphrase("import", v2_path,
        "wrong-backup-passphrase") != 0);
    create_backup_variant(v2_path, variant_path, 12, 0, 0);
    assert(run_backup_with_passphrase("import", variant_path,
        "test-backup-passphrase") != 0);
    create_backup_variant(v2_path, variant_path, 45, 0, 0);
    assert(run_backup_with_passphrase("import", variant_path,
        "test-backup-passphrase") != 0);
    create_backup_variant(v2_path, variant_path, -1, 1, 0);
    assert(run_backup_rejected_without_password(variant_path) != 0);
    create_backup_variant(v2_path, variant_path, -1, 0, 1);
    assert(run_backup_rejected_without_password(variant_path) != 0);
    create_backup_variant(v2_path, variant_path, 9, 0, 0);
    assert(run_backup_rejected_without_password(variant_path) != 0);
    delete_test_account(TEST_EMAIL);
    assert(run_backup_with_passphrase("import", v2_path,
        "test-backup-passphrase") == 0);

    create_v1_backup(v1_path);
    int legacy_result = run_backup_with_passphrase("import", v1_path,
        "test-backup-passphrase");
    assert(legacy_result == 0);
    delete_test_account(TEST_EMAIL);
    delete_test_account("legacy-backup@example.invalid");
    assert(unlink(v2_path) == 0);
    assert(unlink(v1_path) == 0);
    assert(unlink(variant_path) == 0);
}

static void test_sent_copy_failure_no_retry(void)
{
    sqlite3 *db = NULL;
    assert(storage_open(&db, storage_default_path()) == 0);
    assert(storage_feature_save(db, TEST_EMAIL, "preferences", "sent-mailbox", "Sent", "", "", "") == 0);
    assert(storage_feature_save(db, TEST_EMAIL, "schedule", "1-test", "dest@example.invalid", "Test", "body", "") == 0);
    sqlite3_close(db);
    char output[4096];
    char *args[] = {"mailcli", "schedule", TEST_EMAIL, "run", NULL};
    test_send_calls = 0; test_send_result = 1;
    assert(run_cli_captured(4, args, output, sizeof(output)) == 3);
    assert(test_send_calls == 1 && strstr(output, "SMTP accepted the message"));
    assert(run_cli_captured(4, args, output, sizeof(output)) == 0);
    assert(test_send_calls == 1); /* The accepted message is no longer scheduled. */
    assert(storage_open(&db, storage_default_path()) == 0);
    assert(storage_feature_save(db, TEST_EMAIL, "schedule", "1-test", "dest@example.invalid", "Test", "body", "") == 0);
    sqlite3_close(db);
    test_send_result = -1;
    assert(run_cli_captured(4, args, output, sizeof(output)) == 1);
    assert(storage_open(&db, storage_default_path()) == 0);
    char names[2][256]; size_t count = 0;
    assert(storage_feature_list(db, TEST_EMAIL, "schedule", names, 2, &count) == 0 && count == 1);
    assert(storage_feature_delete(db, TEST_EMAIL, "schedule", "1-test") == 0);
    assert(storage_feature_delete(db, TEST_EMAIL, "preferences", "sent-mailbox") == 0);
    sqlite3_close(db);
}

static void test_json_contract(void)
{
    char output[32768];
    const char *commands[] = {"accounts", "account-add", "account-remove", "oauth-client",
        "login", "folders", "contacts", "inbox", "search", "read", "act", "attachments",
        "export", "send", "reply", "forward", "draft", "filter", "snooze", "batch",
        "signature", "template", "schedule", "watch", "threads", "keys", "config", "sent-folder"};
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        char *help[] = {"mailcli", "--json", (char *)commands[i], "--help", NULL};
        assert(run_cli_captured(4, help, output, sizeof(output)) == 0);
        struct json_object *help_json = json_tokener_parse(output);
        assert(help_json != NULL); json_object_put(help_json);
    }
    char *args[] = {"mailcli", "--json", "inbox", TEST_EMAIL, "--offline", NULL};
    assert(run_cli_captured(5, args, output, sizeof(output)) == 0);
    struct json_object *root = json_tokener_parse(output), *field, *data;
    assert(root != NULL);
    assert(json_object_object_get_ex(root, "schema_version", &field) && json_object_get_int(field) == 1);
    assert(json_object_object_get_ex(root, "exit_code", &field) && json_object_get_int(field) == 0);
    assert(json_object_object_get_ex(root, "data", &data) && json_object_is_type(data, json_type_array));
    assert(json_object_array_length(data) == 1);
    assert(json_object_object_get_ex(json_object_array_get_idx(data, 0), "body_availability", &field));
    assert(strcmp(json_object_get_string(field), "preview") == 0);
    json_object_put(root);
    char *accounts[] = {"mailcli", "--json", "accounts", NULL};
    assert(run_cli_captured(3, accounts, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 1);
    struct json_object *account = json_object_array_get_idx(data, 0);
    assert(json_object_object_get_ex(account, "imap_port", &field) &&
        json_object_get_int(field) == 993);
    json_object_put(root);
    char *contacts[] = {"mailcli", "--json", "contacts", TEST_EMAIL, NULL};
    assert(run_cli_captured(4, contacts, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 1);
    assert(json_object_object_get_ex(json_object_array_get_idx(data, 0), "email", &field));
    assert(strcmp(json_object_get_string(field), "person@example.net") == 0);
    json_object_put(root);
    char *folders[] = {"mailcli", "--json", "folders", TEST_EMAIL, NULL};
    assert(run_cli_captured(4, folders, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 2);
    assert(strcmp(json_object_get_string(json_object_array_get_idx(data, 1)), "Sent Items") == 0);
    json_object_put(root);
    sqlite3 *feature_db = NULL;
    assert(storage_open(&feature_db, storage_default_path()) == 0);
    assert(storage_feature_save(feature_db, TEST_EMAIL, "filter", "Avisos \"A\"",
        "sender@example.invalid", "", "", "") == 0);
    assert(storage_feature_save(feature_db, TEST_EMAIL, "template", "Modelo é",
        "Assunto", "Corpo", "", "") == 0);
    assert(sqlite3_close(feature_db) == SQLITE_OK);
    char *filters[] = {"mailcli", "--json", "filter", "list", TEST_EMAIL, NULL};
    assert(run_cli_captured(5, filters, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 1);
    assert(strcmp(json_object_get_string(json_object_array_get_idx(data, 0)), "Avisos \"A\"") == 0);
    json_object_put(root);
    char *templates[] = {"mailcli", "--json", "template", TEST_EMAIL, "list", NULL};
    assert(run_cli_captured(5, templates, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 1);
    assert(strcmp(json_object_get_string(json_object_array_get_idx(data, 0)), "Modelo é") == 0);
    json_object_put(root);
    char *version[] = {"mailcli", "--json", "--version", NULL};
    assert(run_cli_captured(3, version, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_object_get_ex(data, "version", &field));
    assert(strcmp(json_object_get_string(field), MAILCLI_VERSION) == 0);
    json_object_put(root);
    assert(storage_open(&feature_db, storage_default_path()) == 0);
    assert(storage_feature_delete(feature_db, TEST_EMAIL, "filter", "Avisos \"A\"") == 0);
    assert(storage_feature_delete(feature_db, TEST_EMAIL, "template", "Modelo é") == 0);
    assert(sqlite3_close(feature_db) == SQLITE_OK);
    assert(run_cli_captured(5, filters, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "data", &data) &&
        json_object_is_type(data, json_type_array) && json_object_array_length(data) == 0);
    json_object_put(root);
    char *bad[] = {"mailcli", "--json", "unknown", NULL};
    assert(run_cli_captured(3, bad, output, sizeof(output)) == 2);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "error_code", &field));
    assert(strcmp(json_object_get_string(field), "invalid_arguments") == 0);
    json_object_put(root);
    char *missing[] = {"mailcli", "--json", "inbox", "missing@example.invalid", "--offline", NULL};
    assert(run_cli_captured(5, missing, output, sizeof(output)) == 1);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "exit_code", &field) && json_object_get_int(field) == 1);
    json_object_put(root);
    char *set[] = {"mailcli", "--json", "sent-folder", TEST_EMAIL, "set", "Sent Items", NULL};
    assert(run_cli_captured(6, set, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root); json_object_put(root);
    char *show[] = {"mailcli", "--json", "sent-folder", TEST_EMAIL, "show", NULL};
    assert(run_cli_captured(5, show, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root);
    assert(json_object_object_get_ex(root, "output", &field));
    assert(strcmp(json_object_get_string(field), "Sent Items\n") == 0);
    json_object_put(root);
    char *clear[] = {"mailcli", "sent-folder", TEST_EMAIL, "clear", NULL};
    assert(run_cli_captured(4, clear, output, sizeof(output)) == 0);
    char *discover[] = {"mailcli", "sent-folder", TEST_EMAIL, "discover", NULL};
    assert(run_cli_captured(4, discover, output, sizeof(output)) == 0);
    char *discovered_show[] = {"mailcli", "sent-folder", TEST_EMAIL, "show", NULL};
    assert(run_cli_captured(4, discovered_show, output, sizeof(output)) == 0);
    assert(strstr(output, "Enviados/台北") != NULL);
    char *inject[] = {"mailcli", "sent-folder", TEST_EMAIL, "set", "Sent\r\nLOGOUT", NULL};
    assert(run_cli_captured(5, inject, output, sizeof(output)) == 2);
    char *watch[] = {"mailcli", "--json", "watch", TEST_EMAIL, NULL};
    assert(run_cli_captured(4, watch, output, sizeof(output)) == 2);
    root = json_tokener_parse(output); assert(root); json_object_put(root);
    char *json_export[] = {"mailcli", "inbox", TEST_EMAIL, "--offline", "--format", "json", NULL};
    assert(run_cli_captured(6, json_export, output, sizeof(output)) == 0);
    root = json_tokener_parse(output); assert(root && json_object_is_type(root, json_type_array));
    json_object_put(root);
}

int main(void)
{
    char root_template[] = "/tmp/mailcli-offline-test-XXXXXX";
    char *root = mkdtemp(root_template);
    char output[4096];
    assert(root != NULL);
    assert(setenv("XDG_DATA_HOME", root, 1) == 0);
    assert(setenv("XDG_CONFIG_HOME", root, 1) == 0);
    assert(setenv("MAILCLI_UI", "plain", 1) == 0);
    (void)setlocale(LC_ALL, "C.UTF-8");
    i18n_init();
    create_cached_test_account();
    test_json_contract();
    test_sent_copy_failure_no_retry();

    char *offline_args[] = {"mailcli", "inbox", TEST_EMAIL, "--offline", NULL};
    reset_call_counts();
    assert(run_cli_captured(4, offline_args, output, sizeof(output)) == 0);
    assert(strstr(output, "Offline cached subject") != NULL);
    assert_no_auth_or_network_calls();

    assert(setenv("LC_ALL", "C", 1) == 0);
    assert(setlocale(LC_ALL, "C") != NULL);
    assert(run_cli_captured(4, offline_args, output, sizeof(output)) == 0);
    assert(strstr(output, "Offline cached subject") != NULL);
    assert(strstr(output, "╭") == NULL && strstr(output, "╰") == NULL &&
        strstr(output, "│") == NULL);
    assert(setenv("LC_ALL", "C.UTF-8", 1) == 0);
    assert(setlocale(LC_ALL, "C.UTF-8") != NULL);

    char *local_search_args[] = {
        "mailcli", "inbox", TEST_EMAIL, "--offline", "--local-search", "cached", NULL
    };
    assert(run_cli_captured(6, local_search_args, output, sizeof(output)) == 0);
    assert(strstr(output, "Offline cached subject") != NULL);
    assert_no_auth_or_network_calls();

    char *empty_cache_args[] = {
        "mailcli", "inbox", TEST_EMAIL, "--offline", "--folder", "Archive", NULL
    };
    reset_call_counts();
    assert(run_cli_captured(6, empty_cache_args, output, sizeof(output)) == 1);
    assert(strstr(output, "There is no local copy of this folder.") != NULL);
    assert_no_auth_or_network_calls();

    char *offline_search_args[] = {"mailcli", "search", TEST_EMAIL, "term", "--offline", NULL};
    reset_call_counts();
    assert(run_cli_captured(5, offline_search_args, output, sizeof(output)) == 2);
    assert(strstr(output, "The --offline option can only be used with inbox") != NULL);
    assert_no_auth_or_network_calls();

    char *online_args[] = {"mailcli", "inbox", TEST_EMAIL, "--limit", "1", NULL};
    imap_fetch_result = MAIL_SYNC_INCOMPLETE;
    assert(run_cli_captured(5, online_args, output, sizeof(output)) == 0);
    assert(strstr(output, "incomplet") != NULL);
    assert(strstr(output, "Offline cached subject") != NULL);
    assert(strstr(output, "Online test subject") == NULL);
    /* A failed fetch in a different UIDVALIDITY generation must not replace DB state. */
    sqlite3 *db = NULL;
    MailMessage preserved = {0};
    size_t preserved_count = 0;
    unsigned long preserved_validity = 0;
    assert(storage_open(&db, storage_default_path()) == 0);
    assert(storage_messages_load_recent_mailbox(db, TEST_EMAIL, "INBOX", &preserved,
        1, &preserved_count, &preserved_validity) == 0);
    assert(preserved_count == 1 && preserved_validity == 77 && preserved.uid == 41);
    assert(strstr(preserved.body, "Cached body") != NULL);
    assert(sqlite3_close(db) == SQLITE_OK);
    char *uncached_online_args[] = {"mailcli", "inbox", TEST_EMAIL, "--folder", "Archive", NULL};
    assert(run_cli_captured(5, uncached_online_args, output, sizeof(output)) == 1);
    assert(strstr(output, "Online test subject") == NULL);
    imap_fetch_result = 0;
    reset_call_counts();
    assert(run_cli_captured(5, online_args, output, sizeof(output)) == 0);
    assert(strstr(output, "Online test subject") != NULL);
    assert(login_mode_load_calls == 1);
    assert(password_load_calls == 1);
    assert(imap_authenticate_calls == 1);
    assert(imap_fetch_calls == 1);
    assert(oauth_authorize_calls == 0);

    test_backup_v1_and_v2(root);

    remove_test_data(root);
    puts("CLI offline tests passed");
    return 0;
}
