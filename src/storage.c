#define _POSIX_C_SOURCE 200809L
#define SQLITE_HAS_CODEC
#include "storage.h"
#include "i18n.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <openssl/evp.h>
#include <openssl/err.h>
#include <libsecret/secret.h>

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

static _Thread_local char storage_error_text[512];

const char *storage_last_error(void)
{
    return storage_error_text[0] != '\0' ? storage_error_text : _("Falha ao acessar o cache local.");
}

static void record_storage_error(const char *message)
{
    (void)snprintf(storage_error_text, sizeof(storage_error_text), "%s",
        _(message != NULL ? message : "Falha ao acessar o cache local."));
}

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
        record_storage_error(message != NULL ? message : sqlite3_errmsg(db));
        fprintf(stderr, _("Erro SQLite: %s\n"), message != NULL ? message : sqlite3_errmsg(db));
        sqlite3_free(message);
    }
    return result == SQLITE_OK ? 0 : -1;
}

static void set_storage_failure(char *output, size_t capacity, const char *message)
{
    if (output == NULL || capacity == 0) return;
    (void)snprintf(output, capacity, "%s", _(message != NULL ? message : "falha desconhecida"));
}

static int copy_column(sqlite3_stmt *statement, int column, char *output, size_t capacity);

#ifndef MAILCLI_TESTING
static const SecretSchema cache_key_schema = {
    .name = "org.termail.mailcli.cache",
    .flags = SECRET_SCHEMA_NONE,
    .attributes = {
        { "database", SECRET_SCHEMA_ATTRIBUTE_STRING },
        { NULL, 0 }
    },
    .reserved = 0, .reserved1 = NULL, .reserved2 = NULL, .reserved3 = NULL,
    .reserved4 = NULL, .reserved5 = NULL, .reserved6 = NULL, .reserved7 = NULL
};
#endif

static int read_database_header(const char *path, struct stat *info,
                                int *exists, int *plaintext)
{
    static const unsigned char sqlite_header[] = "SQLite format 3\0";
    unsigned char header[sizeof(sqlite_header) - 1];
    struct stat local_info;
    int fd;
    ssize_t count;
    if (lstat(path, &local_info) == 0) {
        if (!S_ISREG(local_info.st_mode)) return -1;
        *exists = 1;
        if (info != NULL) *info = local_info;
    } else if (errno == ENOENT) {
        *exists = 0;
        *plaintext = 0;
        return 0;
    } else return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    count = read(fd, header, sizeof(header));
    close(fd);
    if (count < 0) return -1;
    *plaintext = count == 0 ||
        ((size_t)count == sizeof(header) && memcmp(header, sqlite_header, sizeof(header)) == 0);
    return 0;
}

#ifndef MAILCLI_TESTING
static int cache_key_attribute(const char *path, char output[65])
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_length = 0;
    static const char hex[] = "0123456789abcdef";
    if (EVP_Digest(path, strlen(path), digest, &digest_length, EVP_sha256(), NULL) != 1 ||
        digest_length != 32) return -1;
    for (size_t i = 0; i < digest_length; ++i) {
        output[i * 2] = hex[digest[i] >> 4];
        output[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    output[64] = '\0';
    OPENSSL_cleanse(digest, sizeof(digest));
    return 0;
}
#endif

/* Returns 0 when found, 1 when absent, and -1 when the secret service fails. */
#ifdef MAILCLI_TESTING
static const char test_cache_key[] =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
#endif
static int cache_key_load(const char *path, char key[65], char *failure, size_t failure_capacity)
{
#ifdef MAILCLI_TESTING
    (void)path;
    (void)failure;
    (void)failure_capacity;
    memcpy(key, test_cache_key, sizeof(test_cache_key));
    return 0;
#else
    char attribute[65];
    GError *error = NULL;
    char *stored;
    if (cache_key_attribute(path, attribute) != 0) {
        set_storage_failure(failure, failure_capacity, "não foi possível identificar o banco no cofre");
        return -1;
    }
    stored = secret_password_lookup_sync(&cache_key_schema, NULL, &error,
        "database", attribute, NULL);
    if (error != NULL) {
        if (error->domain == G_DBUS_ERROR &&
            (error->code == G_DBUS_ERROR_SERVICE_UNKNOWN ||
             error->code == G_DBUS_ERROR_NAME_HAS_NO_OWNER)) {
            set_storage_failure(failure, failure_capacity,
                "o Secret Service (org.freedesktop.secrets) não está ativo; instale e inicie um provedor como gnome-keyring");
        } else if (failure != NULL && failure_capacity > 0) {
            (void)snprintf(failure, failure_capacity, _("Secret Service: %s"), error->message);
        }
        if (stored != NULL) secret_password_free(stored);
        g_error_free(error);
        return -1;
    }
    if (stored == NULL) return 1;
    if (strlen(stored) != 64) {
        set_storage_failure(failure, failure_capacity,
            "o cofre contém uma chave de cache inválida; o banco foi preservado");
        secret_password_free(stored);
        return -1;
    }
    memcpy(key, stored, 65);
    secret_password_free(stored);
    return 0;
#endif
}

#define CACHE_KEY_FILE_SIZE 116
static char process_cache_path[PATH_MAX];
static char process_cache_key[65];
#ifdef MAILCLI_TESTING
static int test_real_cache_flow;
static int test_stop_cache_migration;
static char test_cache_passphrase[512];

void storage_test_cache_flow(const char *passphrase, int stop_migration)
{
    test_real_cache_flow = passphrase != NULL;
    test_stop_cache_migration = stop_migration;
    OPENSSL_cleanse(test_cache_passphrase, sizeof(test_cache_passphrase));
    if (passphrase != NULL)
        (void)snprintf(test_cache_passphrase, sizeof(test_cache_passphrase), "%s", passphrase);
    OPENSSL_cleanse(process_cache_key, sizeof(process_cache_key));
    process_cache_path[0] = '\0';
}
#endif

static int read_cache_passphrase(const char *prompt, char passphrase[512])
{
#ifdef MAILCLI_TESTING
    (void)prompt;
    if (!test_real_cache_flow || test_cache_passphrase[0] == '\0') return -1;
    (void)snprintf(passphrase, 512, "%s", test_cache_passphrase);
    return strlen(passphrase) >= 12 ? 0 : -2;
#else
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    struct termios original, hidden;
    if (fd < 0 || tcgetattr(fd, &original) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    hidden = original;
    hidden.c_lflag &= (tcflag_t)~ECHO;
    if (tcsetattr(fd, TCSAFLUSH, &hidden) != 0) { close(fd); return -1; }
    (void)write(fd, prompt, strlen(prompt));
    size_t used = 0;
    int valid = 1;
    for (;;) {
        char byte;
        ssize_t got = read(fd, &byte, 1);
        if (got <= 0) { valid = 0; break; }
        if (byte == '\n' || byte == '\r') break;
        if (used + 1 >= 512) { valid = 0; break; }
        passphrase[used++] = byte;
    }
    passphrase[used] = '\0';
    (void)tcsetattr(fd, TCSAFLUSH, &original);
    (void)write(fd, "\n", 1);
    close(fd);
    if (!valid) return -1;
    return used >= 12 ? 0 : -2;
#endif
}

static int cache_key_path(const char *path, char output[PATH_MAX])
{
    int written = snprintf(output, PATH_MAX, "%s.key", path);
    return written >= 0 && written < PATH_MAX ? 0 : -1;
}

static int derive_cache_wrap_key(const char *passphrase, const unsigned char *salt,
                                 unsigned char key[32])
{
    return PKCS5_PBKDF2_HMAC(passphrase, (int)strlen(passphrase), salt, 16,
        600000, EVP_sha256(), 32, key) == 1 ? 0 : -1;
}

/* 8-byte magic, 16-byte salt, 12-byte nonce, 16-byte tag, 64-byte ciphertext. */
static int cache_key_file_load(const char *path, char key[65])
{
    char filename[PATH_MAX], passphrase[512] = {0};
    unsigned char record[CACHE_KEY_FILE_SIZE], wrap_key[32] = {0};
    int result = -1;
    if (cache_key_path(path, filename) != 0) return -1;
    int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT ? 1 : -1;
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size != CACHE_KEY_FILE_SIZE || (info.st_mode & 077) != 0 ||
        read(fd, record, sizeof(record)) != (ssize_t)sizeof(record) ||
        memcmp(record, "MCLIKEY1", 8) != 0) goto done;
    if (read_cache_passphrase(_("Senha mestra do MailCLI: "), passphrase) != 0 ||
        derive_cache_wrap_key(passphrase, record + 8, wrap_key) != 0) goto done;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int used = 0, final = 0;
    if (ctx != NULL && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_DecryptInit_ex(ctx, NULL, NULL, wrap_key, record + 24) == 1 &&
        EVP_DecryptUpdate(ctx, (unsigned char *)key, &used, record + 52, 64) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, record + 36) == 1 &&
        EVP_DecryptFinal_ex(ctx, (unsigned char *)key + used, &final) == 1 && used + final == 64) {
        key[64] = '\0';
        result = 0;
    }
    EVP_CIPHER_CTX_free(ctx);
done:
    close(fd);
    OPENSSL_cleanse(passphrase, sizeof(passphrase));
    OPENSSL_cleanse(wrap_key, sizeof(wrap_key));
    OPENSSL_cleanse(record, sizeof(record));
    if (result != 0) OPENSSL_cleanse(key, 65);
    return result;
}

static int fsync_parent_directory(const char *path);

static int cache_key_file_store(const char *path, const char key[65],
                                char *failure, size_t failure_capacity)
{
    char filename[PATH_MAX], temporary[PATH_MAX], passphrase[512] = {0}, again[512] = {0};
    unsigned char record[CACHE_KEY_FILE_SIZE] = {0}, wrap_key[32] = {0};
    int result = -1, fd = -1;
    set_storage_failure(failure, failure_capacity,
        "não foi possível criar o arquivo .key da senha mestra; o cache foi preservado");
    if (cache_key_path(path, filename) != 0) goto done;
    int read_result = read_cache_passphrase(
        _("Crie a senha mestra do MailCLI (mínimo 12 caracteres): "), passphrase);
    if (read_result == -2) {
        set_storage_failure(failure, failure_capacity,
            "a senha mestra precisa ter pelo menos 12 caracteres; o cache foi preservado");
        goto done;
    }
    if (read_result != 0) goto done;
    read_result = read_cache_passphrase(_("Confirme a senha mestra: "), again);
    if (read_result != 0 || strcmp(passphrase, again) != 0) {
        set_storage_failure(failure, failure_capacity,
            "a confirmação da senha mestra não confere; o cache foi preservado");
        goto done;
    }
    memcpy(record, "MCLIKEY1", 8);
    if (RAND_bytes(record + 8, 16) != 1 || RAND_bytes(record + 24, 12) != 1 ||
        derive_cache_wrap_key(passphrase, record + 8, wrap_key) != 0) goto done;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int used = 0, final = 0;
    int encrypted = ctx != NULL &&
        EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, wrap_key, record + 24) == 1 &&
        EVP_EncryptUpdate(ctx, record + 52, &used, (const unsigned char *)key, 64) == 1 &&
        EVP_EncryptFinal_ex(ctx, record + 52 + used, &final) == 1 && used + final == 64 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, record + 36) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!encrypted) goto done;
    int written = snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX", filename);
    if (written < 0 || (size_t)written >= sizeof(temporary)) goto done;
    fd = mkstemp(temporary);
    if (fd < 0 || fchmod(fd, 0600) != 0 ||
        write(fd, record, sizeof(record)) != (ssize_t)sizeof(record) ||
        fsync(fd) != 0) {
        if (fd >= 0) (void)close(fd);
        unlink(temporary);
        goto done;
    }
    if (close(fd) != 0) {
        fd = -1;
        unlink(temporary);
        goto done;
    }
    fd = -1;
    if (rename(temporary, filename) != 0) { unlink(temporary); goto done; }
    if (fsync_parent_directory(filename) != 0) goto done;
    result = 0;
done:
    OPENSSL_cleanse(passphrase, sizeof(passphrase));
    OPENSSL_cleanse(again, sizeof(again));
    OPENSSL_cleanse(wrap_key, sizeof(wrap_key));
    OPENSSL_cleanse(record, sizeof(record));
    return result;
}

static int fsync_parent_directory(const char *path)
{
    char directory[PATH_MAX];
    char *slash;
    int fd;
    size_t length = strlen(path);
    if (length >= sizeof(directory)) return -1;
    memcpy(directory, path, length + 1);
    slash = strrchr(directory, '/');
    if (slash == NULL) memcpy(directory, ".", 2);
    else if (slash == directory) slash[1] = '\0';
    else *slash = '\0';
    fd = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    int result = fsync(fd);
    close(fd);
    return result;
}

static int unlock_cache_key(const char *path, int exists, int plaintext, char key[65],
                            char *failure, size_t failure_capacity)
{
#ifdef MAILCLI_TESTING
    if (!test_real_cache_flow) {
        (void)exists; (void)plaintext; (void)failure; (void)failure_capacity;
        return cache_key_load(path, key, NULL, 0);
    }
#endif
    if (strcmp(process_cache_path, path) == 0 && process_cache_key[0] != '\0') {
        memcpy(key, process_cache_key, 65);
        return 0;
    }
    int result = cache_key_file_load(path, key);
    if (result < 0) {
        set_storage_failure(failure, failure_capacity,
            "senha mestra incorreta, indisponível ou arquivo .key inválido; o cache foi preservado");
        return -1;
    }
    if (result == 1) {
        if (exists && !plaintext) {
            int old_key_status = cache_key_load(path, key, failure, failure_capacity);
            if (old_key_status == 1) {
                set_storage_failure(failure, failure_capacity,
                    "a chave original do cache não foi encontrada no Secret Service");
                return -1;
            }
            if (old_key_status < 0) {
                return -1;
            }
            sqlite3 *check = NULL;
            int verified = sqlite3_open_v2(path, &check, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOFOLLOW,
                NULL) == SQLITE_OK && sqlite3_key(check, key, 64) == SQLITE_OK;
            if (verified) {
                sqlite3_stmt *statement = NULL;
                verified = sqlite3_prepare_v2(check, "PRAGMA user_version", -1,
                    &statement, NULL) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW;
                sqlite3_finalize(statement);
            }
            if (check != NULL) sqlite3_close(check);
            if (!verified) {
                set_storage_failure(failure, failure_capacity,
                    "a chave antiga não abre o cache; o arquivo foi preservado");
                return -1;
            }
        } else {
            static const char hex[] = "0123456789abcdef";
            unsigned char random_key[32];
            if (RAND_bytes(random_key, sizeof(random_key)) != 1) return -1;
            for (size_t i = 0; i < sizeof(random_key); ++i) {
                key[i * 2] = hex[random_key[i] >> 4];
                key[i * 2 + 1] = hex[random_key[i] & 15];
            }
            key[64] = '\0';
            OPENSSL_cleanse(random_key, sizeof(random_key));
        }
        if (cache_key_file_store(path, key, failure, failure_capacity) != 0) return -1;
        if (fsync_parent_directory(path) != 0) {
            set_storage_failure(failure, failure_capacity,
                "não foi possível sincronizar o arquivo .key da senha mestra; o cache foi preservado");
            return -1;
        }
    }
    if (strlen(path) >= sizeof(process_cache_path)) return -1;
    memcpy(process_cache_path, path, strlen(path) + 1);
    memcpy(process_cache_key, key, 65);
    return 0;
}

static int database_user_version(sqlite3 *db, int *version)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &statement, NULL);
    if (result == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW) {
        *version = sqlite3_column_int(statement, 0);
        result = SQLITE_OK;
    } else result = SQLITE_ERROR;
    sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : -1;
}

static int schema_has(sqlite3 *db, const char *table, const char *column)
{
    sqlite3_stmt *statement = NULL;
    int found = 0;
    int result;
    if (column == NULL) {
        result = sqlite3_prepare_v2(db,
            "SELECT 1 FROM sqlite_master WHERE name=? LIMIT 1", -1, &statement, NULL);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, table, -1, SQLITE_STATIC);
    } else {
        result = sqlite3_prepare_v2(db,
            "SELECT 1 FROM pragma_table_info(?) WHERE name=? LIMIT 1", -1, &statement, NULL);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, table, -1, SQLITE_STATIC);
        if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, column, -1, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        found = result == SQLITE_ROW;
    }
    sqlite3_finalize(statement);
    return result == SQLITE_ROW || result == SQLITE_DONE ? found : -1;
}

/* sqlcipher_export copies schema and rows but not SQLite's user_version header. */
static int recover_exported_schema_version(sqlite3 *db)
{
    int has_cache = schema_has(db, "mailbox_cache", NULL);
    if (has_cache < 0) return -1;
    if (has_cache == 0) {
        int accounts = schema_has(db, "accounts", NULL);
        if (accounts <= 0) return accounts == 0 ? 0 : -1;
        static const struct { const char *column; int version; } account_stages[] = {
            {"oauth_client_id", 4}, {"tls_ca_file", 3}, {"provider", 2}
        };
        for (size_t i = 0; i < sizeof(account_stages) / sizeof(account_stages[0]); ++i) {
            int present = schema_has(db, "accounts", account_stages[i].column);
            if (present < 0) return -1;
            if (present) return account_stages[i].version;
        }
        return 1;
    }
    static const struct { const char *table, *column; int version; } stages[] = {
        {"mailbox_cache", "highestmodseq", 15},
        {"cached_messages_fts", NULL, 14},
        {"mailbox_cache", "uidnext", 13},
        {"feature_records", NULL, 12},
        {"cached_messages", "category", 11},
        {"local_drafts", "attachment_path", 10},
        {"local_drafts", "in_reply_to", 9},
        {"cached_messages", "message_id", 8},
        {"cached_messages", "is_read", 7},
        {"local_drafts", NULL, 6}
    };
    for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]); ++i) {
        int present = schema_has(db, stages[i].table, stages[i].column);
        if (present < 0) return -1;
        if (present) return stages[i].version;
    }
    return 5;
}

static int prepare_encrypted_database(const char *path, char key[65],
                                     char *failure, size_t failure_capacity)
{
    char lock_path[PATH_MAX], temporary[PATH_MAX] = {0};
    sqlite3 *source = NULL;
    int lock_fd = -1, temp_fd = -1, result = -1;
    int written = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    set_storage_failure(failure, failure_capacity,
        "falha ao bloquear o cache ou preparar sua migração");
    if (written < 0 || (size_t)written >= sizeof(lock_path)) return -1;
    lock_fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    if (lock_fd < 0 || fchmod(lock_fd, S_IRUSR | S_IWUSR) != 0 || flock(lock_fd, LOCK_EX) != 0) {
        (void)snprintf(failure, failure_capacity, _("não foi possível bloquear o cache: %s"), strerror(errno));
        goto done;
    }

    struct stat info;
    int exists = 0, plaintext = 0;
    if (read_database_header(path, &info, &exists, &plaintext) != 0) {
        (void)snprintf(failure, failure_capacity, _("não foi possível ler o arquivo do cache: %s"), strerror(errno));
        goto done;
    }
    if (unlock_cache_key(path, exists, plaintext, key, failure, failure_capacity) != 0) goto done;
    if (!exists || !plaintext) { result = 0; goto done; }
    if (sqlite3_open_v2(path, &source, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX |
            SQLITE_OPEN_NOFOLLOW, NULL) != SQLITE_OK) {
        set_storage_failure(failure, failure_capacity, source != NULL ? sqlite3_errmsg(source) : "falha ao abrir o banco legado");
        goto done;
    }
    (void)sqlite3_busy_timeout(source, 5000);
    int source_version;
    if (database_user_version(source, &source_version) != 0) {
        set_storage_failure(failure, failure_capacity, "não foi possível ler a versão do banco legado");
        goto done;
    }
    if (sqlite3_exec(source, "PRAGMA wal_checkpoint(TRUNCATE); PRAGMA journal_mode=DELETE;",
            NULL, NULL, NULL) != SQLITE_OK) {
        set_storage_failure(failure, failure_capacity, sqlite3_errmsg(source));
        goto done;
    }
    written = snprintf(temporary, sizeof(temporary), "%s.migrating.XXXXXX", path);
    if (written < 0 || (size_t)written >= sizeof(temporary)) goto done;
    temp_fd = mkstemp(temporary);
    if (temp_fd < 0 || fchmod(temp_fd, S_IRUSR | S_IWUSR) != 0) {
        set_storage_failure(failure, failure_capacity, strerror(errno));
        goto done;
    }
    close(temp_fd);
    temp_fd = -1;
    char *attach = sqlite3_mprintf("ATTACH DATABASE %Q AS encrypted KEY %Q", temporary, key);
    if (attach == NULL) {
        set_storage_failure(failure, failure_capacity, "memória insuficiente ao preparar o banco criptografado");
        goto done;
    }
    int sql_result = sqlite3_exec(source, attach, NULL, NULL, NULL);
    sqlite3_free(attach);
    if (sql_result != SQLITE_OK ||
        sqlite3_exec(source, "SELECT sqlcipher_export('encrypted');",
            NULL, NULL, NULL) != SQLITE_OK) {
        set_storage_failure(failure, failure_capacity, sqlite3_errmsg(source));
        goto done;
    }
    char *version_sql = sqlite3_mprintf("PRAGMA encrypted.user_version=%d", source_version);
    if (version_sql == NULL || sqlite3_exec(source, version_sql, NULL, NULL, NULL) != SQLITE_OK) {
        set_storage_failure(failure, failure_capacity, sqlite3_errmsg(source));
        sqlite3_free(version_sql);
        goto done;
    }
    sqlite3_free(version_sql);
    if (sqlite3_exec(source, "DETACH DATABASE encrypted;", NULL, NULL, NULL) != SQLITE_OK) {
        set_storage_failure(failure, failure_capacity, sqlite3_errmsg(source));
        goto done;
    }
    if (sqlite3_close(source) != SQLITE_OK) {
        source = NULL;
        set_storage_failure(failure, failure_capacity, "não foi possível fechar o banco legado após a exportação");
        goto done;
    }
    source = NULL;
    temp_fd = open(temporary, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (temp_fd < 0 || fsync(temp_fd) != 0) {
        set_storage_failure(failure, failure_capacity, strerror(errno));
        goto done;
    }
    close(temp_fd);
    temp_fd = -1;
#ifdef MAILCLI_TESTING
    if (test_stop_cache_migration) _exit(79);
#endif
    if (rename(temporary, path) != 0 || fsync_parent_directory(path) != 0) {
        set_storage_failure(failure, failure_capacity, strerror(errno));
        goto done;
    }
    result = 0;
done:
    if (source != NULL) sqlite3_close(source);
    if (temp_fd >= 0) close(temp_fd);
    if (result != 0 && temporary[0] != '\0') unlink(temporary);
    if (lock_fd >= 0) { (void)flock(lock_fd, LOCK_UN); close(lock_fd); }
    return result;
}

#ifdef MAILCLI_TESTING
void storage_test_apply_key(sqlite3 *db)
{
    static const char key[] =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    (void)sqlite3_key(db, key, (int)(sizeof(key) - 1));
}
#endif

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
    char key[65] = {0};
    char preparation_failure[512] = {0};
    sqlite3_stmt *version_statement = NULL;
    int schema_version = 0;
    int recovered_version = 0;
    int path_status;
    struct stat path_info;
    if (db == NULL || path == NULL) return -1;
    set_storage_failure(preparation_failure, sizeof(preparation_failure), "falha desconhecida");
    storage_error_text[0] = '\0';
    *db = NULL;
    if (prepare_encrypted_database(path, key, preparation_failure, sizeof(preparation_failure)) != 0) {
        OPENSSL_cleanse(key, sizeof(key));
        char message[sizeof(storage_error_text)];
        (void)snprintf(message, sizeof(message),
            _("Não foi possível desbloquear ou preparar o cache criptografado: %s."), preparation_failure);
        record_storage_error(message);
        return -1;
    }
    path_status = lstat(path, &path_info);
    if ((path_status == 0 && !S_ISREG(path_info.st_mode)) ||
        (path_status != 0 && errno != ENOENT)) {
        record_storage_error("O caminho do banco é inválido ou não é um arquivo regular.");
        return -1;
    }
    result = sqlite3_open_v2(path, db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
        SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_NOFOLLOW, NULL);
    if (result == SQLITE_OK) result = sqlite3_key(*db, key, 64);
    OPENSSL_cleanse(key, sizeof(key));
    if (result != SQLITE_OK) {
        record_storage_error(*db != NULL ? sqlite3_errmsg(*db) : "Não foi possível alocar o banco.");
        if (*db != NULL) sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (exec_sql(*db, "PRAGMA cipher_memory_security=ON;") != 0) {
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (chmod(path, S_IRUSR | S_IWUSR) != 0) {
        char message[sizeof(storage_error_text)];
        (void)snprintf(message, sizeof(message), _("Não foi possível restringir as permissões do banco: %s"), strerror(errno));
        record_storage_error(message);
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
    if (result != SQLITE_OK || schema_version > 15) {
        record_storage_error("Versão do banco mailcli não suportada ou não pôde ser lida.");
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (schema_version == 0) {
        schema_version = recover_exported_schema_version(*db);
        if (schema_version < 0) {
            record_storage_error("Não foi possível identificar a versão do esquema do cache.");
            sqlite3_close(*db);
            *db = NULL;
            return -1;
        }
        recovered_version = schema_version != 0;
    }
    if (exec_sql(*db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;") != 0) {
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    if (schema_version == 15) {
        if (recovered_version && exec_sql(*db, "PRAGMA user_version=15;") != 0) {
            sqlite3_close(*db);
            *db = NULL;
            return -1;
        }
        return 0;
    }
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
        (schema_version < 14 && exec_sql(*db,
            "CREATE VIRTUAL TABLE IF NOT EXISTS cached_messages_fts USING fts5("
            "account_id UNINDEXED,mailbox UNINDEXED,uidvalidity UNINDEXED,"
            "sender,subject,sent_at,body,content='cached_messages',content_rowid='rowid');"
            "CREATE TRIGGER IF NOT EXISTS cached_messages_fts_ai AFTER INSERT ON cached_messages BEGIN "
            "INSERT INTO cached_messages_fts(rowid,account_id,mailbox,uidvalidity,sender,subject,sent_at,body) "
            "VALUES(new.rowid,new.account_id,new.mailbox,new.uidvalidity,new.sender,new.subject,new.sent_at,new.body); END;"
            "CREATE TRIGGER IF NOT EXISTS cached_messages_fts_ad AFTER DELETE ON cached_messages BEGIN "
            "INSERT INTO cached_messages_fts(cached_messages_fts,rowid,account_id,mailbox,uidvalidity,sender,subject,sent_at,body) "
            "VALUES('delete',old.rowid,old.account_id,old.mailbox,old.uidvalidity,old.sender,old.subject,old.sent_at,old.body); END;"
            "CREATE TRIGGER IF NOT EXISTS cached_messages_fts_au AFTER UPDATE ON cached_messages BEGIN "
            "INSERT INTO cached_messages_fts(cached_messages_fts,rowid,account_id,mailbox,uidvalidity,sender,subject,sent_at,body) "
            "VALUES('delete',old.rowid,old.account_id,old.mailbox,old.uidvalidity,old.sender,old.subject,old.sent_at,old.body);"
            "INSERT INTO cached_messages_fts(rowid,account_id,mailbox,uidvalidity,sender,subject,sent_at,body) "
            "VALUES(new.rowid,new.account_id,new.mailbox,new.uidvalidity,new.sender,new.subject,new.sent_at,new.body); END;"
            "INSERT INTO cached_messages_fts(cached_messages_fts) VALUES('rebuild');") != 0) ||
        (schema_version < 15 && exec_sql(*db,
            "ALTER TABLE mailbox_cache ADD COLUMN highestmodseq INTEGER NOT NULL DEFAULT 0 CHECK(highestmodseq >= 0);") != 0) ||
        exec_sql(*db, "PRAGMA user_version=15;") != 0 || exec_sql(*db, "COMMIT;") != 0) {
        (void)sqlite3_exec(*db, "ROLLBACK", NULL, NULL, NULL);
        sqlite3_close(*db);
        *db = NULL;
        return -1;
    }
    return 0;
}

static char *fts_phrase(const char *query)
{
    size_t length = strlen(query), quotes = 0;
    if (length == 0 || length > 1024) return NULL;
    for (size_t i = 0; i < length; ++i) if (query[i] == '"') ++quotes;
    if (length > SIZE_MAX - quotes - 3) return NULL;
    char *phrase = malloc(length + quotes + 3);
    if (phrase == NULL) return NULL;
    size_t out = 0;
    phrase[out++] = '"';
    for (size_t i = 0; i < length; ++i) {
        if (query[i] == '"') phrase[out++] = '"';
        phrase[out++] = query[i];
    }
    phrase[out++] = '"';
    phrase[out] = '\0';
    return phrase;
}

int storage_messages_search_local(sqlite3 *db, const char *email, const char *mailbox,
                                  const char *query, MailMessage *messages,
                                  size_t capacity, size_t *message_count)
{
    static const char sql[] =
        "SELECT cm.uid,cm.sender,cm.subject,cm.sent_at,cm.body,cm.is_read,cm.is_starred,cm.message_id,cm.category "
        "FROM cached_messages_fts AS f JOIN cached_messages AS cm ON cm.rowid=f.rowid "
        "JOIN accounts AS a ON a.id=cm.account_id "
        "WHERE cached_messages_fts MATCH ? AND a.email=? COLLATE NOCASE AND cm.mailbox=? "
        "ORDER BY bm25(cached_messages_fts),cm.uid DESC LIMIT ?";
    sqlite3_stmt *statement = NULL;
    char *phrase;
    int result;
    if (message_count != NULL) *message_count = 0;
    if (db == NULL || email == NULL || mailbox == NULL || query == NULL ||
        messages == NULL || capacity == 0 || message_count == NULL ||
        (phrase = fts_phrase(query)) == NULL) return -1;
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    result = sqlite3_prepare_v2(db, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, phrase, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 2, email, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 3, mailbox, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 4, (sqlite3_int64)capacity);
    free(phrase);
    while (result == SQLITE_OK && (result = sqlite3_step(statement)) == SQLITE_ROW) {
        MailMessage *message = &messages[*message_count];
        message->uid = (unsigned long)sqlite3_column_int64(statement, 0);
        (void)snprintf(message->from, sizeof(message->from), "%s", sqlite3_column_text(statement, 1));
        (void)snprintf(message->subject, sizeof(message->subject), "%s", sqlite3_column_text(statement, 2));
        (void)snprintf(message->date, sizeof(message->date), "%s", sqlite3_column_text(statement, 3));
        (void)snprintf(message->body, sizeof(message->body), "%s", sqlite3_column_text(statement, 4));
        message->is_read = sqlite3_column_int(statement, 5);
        message->is_starred = sqlite3_column_int(statement, 6);
        (void)snprintf(message->message_id, sizeof(message->message_id), "%s", sqlite3_column_text(statement, 7));
        message->category = (MailCategory)sqlite3_column_int(statement, 8);
        ++*message_count;
        result = SQLITE_OK;
    }
    if (result == SQLITE_OK) result = SQLITE_DONE;
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) { *message_count = 0; return -1; }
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

int storage_messages_save_checkpoint_modseq(sqlite3 *db, const char *email, const char *mailbox,
                                 unsigned long uidvalidity, const MailMessage *messages,
                                 size_t message_count, unsigned long uidnext,
                                 unsigned long highestmodseq)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || mailbox == NULL || mailbox[0] == '\0' ||
        uidvalidity == 0 || uidvalidity > UINT32_MAX || uidnext > UINT32_MAX ||
        highestmodseq > INT64_MAX ||
        (messages == NULL && message_count != 0) || message_count > MAILCLI_INBOX_LIMIT) return -1;
    for (size_t i = 0; i < message_count; ++i)
        if (messages[i].uid == 0 || messages[i].uid > INT64_MAX ||
            messages[i].category < MAIL_CATEGORY_UNKNOWN ||
            messages[i].category > MAIL_CATEGORY_PURCHASES) return -1;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return -1;
    result = sqlite3_prepare_v2(db,
        "INSERT INTO mailbox_cache(account_id,mailbox,uidvalidity,synced_at,uidnext,highestmodseq) "
        "SELECT id,?,?,CURRENT_TIMESTAMP,?,? FROM accounts WHERE email=? COLLATE NOCASE "
        "ON CONFLICT(account_id,mailbox) DO UPDATE SET uidvalidity=excluded.uidvalidity,synced_at=excluded.synced_at,uidnext=excluded.uidnext,highestmodseq=excluded.highestmodseq",
        -1, &statement, NULL);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 1, mailbox, -1, SQLITE_TRANSIENT);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 2, (sqlite3_int64)uidvalidity);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 3, (sqlite3_int64)uidnext);
    if (result == SQLITE_OK) result = sqlite3_bind_int64(statement, 4, (sqlite3_int64)highestmodseq);
    if (result == SQLITE_OK) result = sqlite3_bind_text(statement, 5, email, -1, SQLITE_TRANSIENT);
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

int storage_messages_save_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
                                 unsigned long uidvalidity, const MailMessage *messages,
                                 size_t message_count, unsigned long uidnext)
{
    return storage_messages_save_checkpoint_modseq(db, email, mailbox, uidvalidity,
        messages, message_count, uidnext, 0);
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

int storage_messages_load_checkpoint_modseq(sqlite3 *db, const char *email, const char *mailbox,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity,
                                 unsigned long *uidnext, unsigned long *highestmodseq)
{
    sqlite3_stmt *statement = NULL;
    int result;
    if (db == NULL || email == NULL || mailbox == NULL || messages == NULL || capacity == 0 ||
        message_count == NULL || uidvalidity == NULL || uidnext == NULL || highestmodseq == NULL) return -1;
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    *message_count = 0;
    *uidvalidity = 0;
    *uidnext = 0;
    *highestmodseq = 0;
    result = sqlite3_prepare_v2(db,
        "SELECT mc.uidvalidity,cm.uid,cm.sender,cm.subject,cm.sent_at,cm.body,cm.is_read,cm.is_starred,cm.message_id,cm.category,mc.uidnext,mc.highestmodseq "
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
        *highestmodseq = (unsigned long)sqlite3_column_int64(statement, 11);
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
    if (result != SQLITE_DONE) { *message_count = 0; *uidvalidity = 0; *uidnext = 0; *highestmodseq = 0; return -1; }
    return 0;
}

int storage_messages_load_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity,
                                 unsigned long *uidnext)
{
    unsigned long highestmodseq = 0;
    return storage_messages_load_checkpoint_modseq(db, email, mailbox, messages,
        capacity, message_count, uidvalidity, uidnext, &highestmodseq);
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
    if (result != SQLITE_DONE) fprintf(stderr, _("Não foi possível remover a conta: %s\n"), sqlite3_errmsg(db));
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
    if (result != SQLITE_DONE) fprintf(stderr, _("Não foi possível atualizar o certificado CA: %s\n"), sqlite3_errmsg(db));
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
    puts(_("E-mail                         IMAP                    SMTP"));
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        (void)printf("%-30s %s:%d %s:%d\n",
            (const char *)sqlite3_column_text(statement, 0),
            (const char *)sqlite3_column_text(statement, 2), sqlite3_column_int(statement, 3),
            (const char *)sqlite3_column_text(statement, 4), sqlite3_column_int(statement, 5));
        found++;
    }
    if (result != SQLITE_DONE) fprintf(stderr, _("Erro ao listar contas: %s\n"), sqlite3_errmsg(db));
    else if (found == 0) puts(_("(nenhuma conta cadastrada)"));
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
