#define _POSIX_C_SOURCE 200809L
#include "backup.h"
#include "oauth.h"
#include "i18n.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <json-c/json.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

static void backup_error(MailBackupResult *report, const char *message)
{
    (void)snprintf(report->error, sizeof(report->error), "%s", _(message));
}

#define MAILCLI_BACKUP_V1_MAGIC "MCLIBK01"
#define MAILCLI_BACKUP_MAGIC "MCLIBK02"
#define MAILCLI_BACKUP_KDF_PBKDF2_SHA256 1U
#define MAILCLI_BACKUP_KDF_ITERATIONS 600000U
#define MAILCLI_BACKUP_LIMIT (4U * 1024U * 1024U)

static void backup_store_u32(unsigned char output[4], uint32_t value)
{
    output[0] = (unsigned char)(value >> 24);
    output[1] = (unsigned char)(value >> 16);
    output[2] = (unsigned char)(value >> 8);
    output[3] = (unsigned char)value;
}

static uint32_t backup_load_u32(const unsigned char input[4])
{
    return ((uint32_t)input[0] << 24) | ((uint32_t)input[1] << 16) |
        ((uint32_t)input[2] << 8) | (uint32_t)input[3];
}

static size_t backup_v2_aad(unsigned char output[45], uint8_t kdf_id,
                            uint32_t iterations, const unsigned char salt[16],
                            const unsigned char nonce[12], uint32_t cipher_length)
{
    memcpy(output, MAILCLI_BACKUP_MAGIC, 8);
    output[8] = kdf_id;
    backup_store_u32(output + 9, iterations);
    memcpy(output + 13, salt, 16);
    memcpy(output + 29, nonce, 12);
    backup_store_u32(output + 41, cipher_length);
    return 45;
}

static void wipe_json_credentials(struct json_object *root)
{
    struct json_object *accounts = NULL;
    if (!json_object_object_get_ex(root, "accounts", &accounts) ||
        !json_object_is_type(accounts, json_type_array)) return;
    size_t count = json_object_array_length(accounts);
    for (size_t i = 0; i < count; ++i) {
        struct json_object *account = json_object_array_get_idx(accounts, i), *credentials = NULL;
        if (account == NULL || !json_object_object_get_ex(account, "credentials", &credentials) ||
            !json_object_is_type(credentials, json_type_object)) continue;
        json_object_object_foreach(credentials, key, value) {
            (void)key;
            if (json_object_is_type(value, json_type_string)) {
                const char *text = json_object_get_string(value);
                if (text != NULL) OPENSSL_cleanse((char *)text, strlen(text));
            }
        }
    }
}

static void backup_put_string(struct json_object *object, const char *key, const char *value)
{
    json_object_object_add(object, key, json_object_new_string(value ? value : ""));
}

static int backup_write_file(const char *path, const unsigned char *salt,
                             const unsigned char *nonce, const unsigned char *tag,
                             const unsigned char *cipher, size_t length,
                             uint8_t kdf_id, uint32_t iterations)
{
    if (length > UINT32_MAX) return -1;
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
        S_IRUSR | S_IWUSR);
    if (descriptor < 0) return -1;
    FILE *file = fdopen(descriptor, "wb");
    if (file == NULL) { (void)close(descriptor); (void)unlink(path); return -1; }
    unsigned char length_bytes[4] = {
        (unsigned char)(length >> 24), (unsigned char)(length >> 16),
        (unsigned char)(length >> 8), (unsigned char)length
    };
    unsigned char kdf_bytes[4];
    backup_store_u32(kdf_bytes, iterations);
    int ok = fwrite(MAILCLI_BACKUP_MAGIC, 1, 8, file) == 8 &&
        fwrite(&kdf_id, 1, 1, file) == 1 &&
        fwrite(kdf_bytes, 1, sizeof(kdf_bytes), file) == sizeof(kdf_bytes) &&
        fwrite(salt, 1, 16, file) == 16 && fwrite(nonce, 1, 12, file) == 12 &&
        fwrite(length_bytes, 1, 4, file) == 4 && fwrite(tag, 1, 16, file) == 16 &&
        fwrite(cipher, 1, length, file) == length;
    if (fclose(file) != 0) ok = 0;
    if (!ok) (void)unlink(path);
    return ok ? 0 : -1;
}

int mail_backup_export(sqlite3 *db, const char *path, const char *passphrase, MailBackupResult *report)
{
    if (report == NULL) return 1;
    memset(report, 0, sizeof(*report));
    if (db == NULL || path == NULL || passphrase == NULL || strlen(passphrase) > 1023) {
        backup_error(report, "Invalid backup request.");
        return 1;
    }
    const char *credential_kinds[] = {"password", "refresh", "client-secret", "login-mode", "client-secret-configured"};
    char emails[MAILCLI_ACCOUNT_LIMIT][256] = {{0}};
    size_t account_count = 0;
    struct json_object *root = json_object_new_object();
    struct json_object *accounts = json_object_new_array();
    unsigned char salt[16], nonce[12], key[32], aad[45];
    unsigned char *cipher = NULL, *plain = NULL;
    const char *serialized = NULL;
    size_t serialized_length = 0;
    size_t allocation_size = 0;
    int result = 1;
    if (root == NULL || accounts == NULL || db == NULL) goto export_done;
    if (storage_accounts_load(db, emails, MAILCLI_ACCOUNT_LIMIT, &account_count) != 0) goto export_done;
    for (size_t i = 0; i < account_count; ++i) {
        Account account;
        char email[256], imap[256], smtp[256], ca_file[512], client_id[513];
        if (storage_account_get(db, emails[i], &account, email, sizeof(email), imap, sizeof(imap),
                smtp, sizeof(smtp), ca_file, sizeof(ca_file), client_id, sizeof(client_id)) != 0) goto export_done;
        struct json_object *item = json_object_new_object();
        struct json_object *credentials = json_object_new_object();
        if (item == NULL || credentials == NULL) { if (item) json_object_put(item); if (credentials) json_object_put(credentials); goto export_done; }
        backup_put_string(item, "email", email);
        backup_put_string(item, "imap_host", imap);
        backup_put_string(item, "smtp_host", smtp);
        backup_put_string(item, "tls_ca_file", ca_file);
        backup_put_string(item, "oauth_client_id", client_id);
        json_object_object_add(item, "imap_port", json_object_new_int(account.imap_port));
        json_object_object_add(item, "smtp_port", json_object_new_int(account.smtp_port));
        json_object_object_add(item, "provider", json_object_new_int(account.provider));
        json_object_object_add(item, "imap_security", json_object_new_int(account.imap_security));
        json_object_object_add(item, "smtp_security", json_object_new_int(account.smtp_security));
        for (size_t j = 0; j < sizeof(credential_kinds) / sizeof(credential_kinds[0]); ++j) {
            char value[8192] = {0};
            int credential_result = oauth_credential_export(email, credential_kinds[j], value, sizeof(value));
            if (credential_result == 0) {
                backup_put_string(credentials, credential_kinds[j], value);
            } else if (credential_result != 1) {
                OPENSSL_cleanse(value, sizeof(value));
                backup_error(report, _("Não foi possível ler uma credencial do cofre; o backup foi cancelado."));
                json_object_put(credentials);
                json_object_put(item);
                goto export_done;
            }
            OPENSSL_cleanse(value, sizeof(value));
        }
        json_object_object_add(item, "credentials", credentials);
        json_object_array_add(accounts, item);
    }
    json_object_object_add(root, "format", json_object_new_string("mailcli-config-v1"));
    json_object_object_add(root, "accounts", accounts);
    accounts = NULL;
    if (strlen(passphrase) < 12) {
        backup_error(report, _("A senha do backup deve ter pelo menos 12 caracteres."));
        goto export_done;
    }
    serialized = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    if (serialized == NULL) goto export_done;
    serialized_length = strlen(serialized);
    size_t plain_length = serialized_length;
    if (plain_length > MAILCLI_BACKUP_LIMIT || RAND_bytes(salt, sizeof(salt)) != 1 ||
        RAND_bytes(nonce, sizeof(nonce)) != 1 ||
        PKCS5_PBKDF2_HMAC(passphrase, (int)strlen(passphrase), salt, sizeof(salt),
            (int)MAILCLI_BACKUP_KDF_ITERATIONS,
            EVP_sha256(), sizeof(key), key) != 1) goto export_done;
    cipher = malloc(plain_length + 16);
    plain = malloc(plain_length + 16);
    if (cipher == NULL || plain == NULL) goto export_done;
    allocation_size = plain_length + 16;
    memcpy(plain, serialized, plain_length);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_length = 0, final_length = 0;
    unsigned char tag[16];
    uint32_t cipher_length = (uint32_t)plain_length;
    size_t aad_length = backup_v2_aad(aad, MAILCLI_BACKUP_KDF_PBKDF2_SHA256,
        MAILCLI_BACKUP_KDF_ITERATIONS, salt, nonce, cipher_length);
    int encrypted = ctx != NULL && EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce) == 1 &&
        EVP_EncryptUpdate(ctx, NULL, &out_length, aad, (int)aad_length) == 1 &&
        EVP_EncryptUpdate(ctx, cipher, &out_length, plain, (int)plain_length) == 1;
    if (encrypted) encrypted = EVP_EncryptFinal_ex(ctx, cipher + out_length, &final_length) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) == 1;
    if (ctx != NULL) EVP_CIPHER_CTX_free(ctx);
    if (!encrypted || backup_write_file(path, salt, nonce, tag, cipher,
            (size_t)(out_length + final_length), MAILCLI_BACKUP_KDF_PBKDF2_SHA256,
            MAILCLI_BACKUP_KDF_ITERATIONS) != 0) {
        backup_error(report, _("Não foi possível gravar o backup criptografado."));
        goto export_done;
    }
    result = 0;
export_done:
    if (serialized != NULL) OPENSSL_cleanse((char *)serialized, serialized_length);
    if (root) { wipe_json_credentials(root); json_object_put(root); }
    if (accounts) json_object_put(accounts);
    if (cipher) { OPENSSL_cleanse(cipher, allocation_size); free(cipher); }
    if (plain) { OPENSSL_cleanse(plain, allocation_size); free(plain); }
    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(aad, sizeof(aad));
    OPENSSL_cleanse(salt, sizeof(salt)); OPENSSL_cleanse(nonce, sizeof(nonce));
    if (result != 0 && report->error[0] == '\0') backup_error(report, "Backup operation failed.");
    return result;
}

static int backup_import(sqlite3 *db, const char *path, const char *passphrase, MailBackupResult *report, int check_only)
{
    if (report == NULL) return 1;
    memset(report, 0, sizeof(*report));
    if (path == NULL || (!check_only && (db == NULL || passphrase == NULL || strlen(passphrase) > 1023))) {
        backup_error(report, "Invalid backup request.");
        return 1;
    }
    unsigned char salt[16], nonce[12], tag[16], key[32], aad[45];
    unsigned char magic[8], length_bytes[4], kdf_bytes[4], kdf_id = 0;
    uint32_t iterations = 310000U;
    int backup_v2 = 0;
    unsigned char *cipher = NULL, *plain = NULL;
    size_t allocation_size = 0;
    FILE *file = fopen(path, "rb");
    struct json_object *root = NULL, *accounts = NULL;
    int result = 1;
    if (file == NULL) { backup_error(report, _("Não foi possível abrir o arquivo de backup.")); goto import_done; }
    if (fread(magic, 1, 8, file) != 8) {
        backup_error(report, _("Arquivo de backup inválido.")); goto import_done;
    }
    if (memcmp(magic, MAILCLI_BACKUP_V1_MAGIC, 8) == 0) {
        if (fread(salt, 1, sizeof(salt), file) != sizeof(salt) ||
            fread(nonce, 1, sizeof(nonce), file) != sizeof(nonce) ||
            fread(tag, 1, sizeof(tag), file) != sizeof(tag) ||
            fread(length_bytes, 1, sizeof(length_bytes), file) != sizeof(length_bytes)) {
            backup_error(report, _("Arquivo de backup inválido.")); goto import_done;
        }
    } else if (memcmp(magic, MAILCLI_BACKUP_MAGIC, 8) == 0) {
        backup_v2 = 1;
        if (fread(&kdf_id, 1, 1, file) != 1 ||
            fread(kdf_bytes, 1, sizeof(kdf_bytes), file) != sizeof(kdf_bytes) ||
            fread(salt, 1, sizeof(salt), file) != sizeof(salt) ||
            fread(nonce, 1, sizeof(nonce), file) != sizeof(nonce) ||
            fread(length_bytes, 1, sizeof(length_bytes), file) != sizeof(length_bytes) ||
            fread(tag, 1, sizeof(tag), file) != sizeof(tag)) {
            backup_error(report, _("Arquivo de backup inválido.")); goto import_done;
        }
        iterations = backup_load_u32(kdf_bytes);
        if (kdf_id != MAILCLI_BACKUP_KDF_PBKDF2_SHA256 ||
            iterations < 100000U || iterations > 2000000U) {
            backup_error(report, _("Arquivo de backup inválido.")); goto import_done;
        }
    } else {
        backup_error(report, _("Arquivo de backup inválido.")); goto import_done;
    }
    size_t cipher_length = backup_load_u32(length_bytes);
    if (cipher_length == 0 || cipher_length > MAILCLI_BACKUP_LIMIT) {
        backup_error(report, _("Arquivo de backup excede o tamanho permitido.")); goto import_done;
    }
    cipher = malloc(cipher_length + 16); plain = malloc(cipher_length + 16);
    if (cipher == NULL || plain == NULL || fread(cipher, 1, cipher_length, file) != cipher_length || fgetc(file) != EOF) {
        backup_error(report, _("Não foi possível ler o arquivo de backup.")); goto import_done;
    }
    allocation_size = cipher_length + 16;
    if (check_only) { result = 0; goto import_done; }
    if (PKCS5_PBKDF2_HMAC(passphrase, (int)strlen(passphrase), salt, sizeof(salt), (int)iterations,
            EVP_sha256(), sizeof(key), key) != 1) goto import_done;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_length = 0, final_length = 0;
    size_t aad_length = backup_v2
        ? backup_v2_aad(aad, kdf_id, iterations, salt, nonce, (uint32_t)cipher_length) : 8U;
    const unsigned char *aad_data = backup_v2 ? aad : magic;
    int decrypted = ctx != NULL && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), NULL) == 1 &&
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, nonce) == 1 &&
        EVP_DecryptUpdate(ctx, NULL, &out_length, aad_data, (int)aad_length) == 1 &&
        EVP_DecryptUpdate(ctx, plain, &out_length, cipher, (int)cipher_length) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, sizeof(tag), tag) == 1;
    if (decrypted) decrypted = EVP_DecryptFinal_ex(ctx, plain + out_length, &final_length) == 1;
    if (ctx != NULL) EVP_CIPHER_CTX_free(ctx);
    if (!decrypted) { backup_error(report, _("Senha incorreta ou backup adulterado.")); goto import_done; }
    plain[out_length + final_length] = '\0';
    root = json_tokener_parse((const char *)plain);
    struct json_object *format = NULL;
    if (root == NULL || !json_object_object_get_ex(root, "format", &format) ||
        !json_object_is_type(format, json_type_string) ||
        strcmp(json_object_get_string(format), "mailcli-config-v1") != 0 ||
        !json_object_object_get_ex(root, "accounts", &accounts) ||
        !json_object_is_type(accounts, json_type_array)) {
        backup_error(report, _("Conteúdo do backup inválido.")); goto import_done;
    }
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) goto import_done;
    size_t imported = 0, count = json_object_array_length(accounts);
    int ok = 1;
    for (size_t i = 0; i < count && ok; ++i) {
        struct json_object *item = json_object_array_get_idx(accounts, i), *field = NULL, *credentials = NULL;
        if (item == NULL) { ok = 0; break; }
        const char *email, *imap, *smtp, *ca_file, *client_id;
        if (!json_object_object_get_ex(item, "email", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        email = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "imap_host", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        imap = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "smtp_host", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        smtp = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "tls_ca_file", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        ca_file = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "oauth_client_id", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        client_id = json_object_get_string(field);
        char existing_email[256], existing_imap[256], existing_smtp[256], existing_ca[512], existing_id[513];
        Account existing;
        if (storage_account_get(db, email, &existing, existing_email, sizeof(existing_email),
                existing_imap, sizeof(existing_imap), existing_smtp, sizeof(existing_smtp),
                existing_ca, sizeof(existing_ca), existing_id, sizeof(existing_id)) == 0) {
            backup_error(report, _("O backup contém uma conta que já está cadastrada.")); ok = 0; break;
        }
        const char *integer_keys[] = {"imap_port", "smtp_port", "provider", "imap_security", "smtp_security"};
        int numbers[5];
        for (int j = 0; j < 5; ++j) {
            if (!json_object_object_get_ex(item, integer_keys[j], &field) || !json_object_is_type(field, json_type_int)) { ok = 0; break; }
            numbers[j] = json_object_get_int(field);
        }
        if (!ok) break;
        if (numbers[2] < MAIL_PROVIDER_CUSTOM || numbers[2] > MAIL_PROVIDER_ZOHO ||
            (numbers[3] != MAIL_SECURITY_IMPLICIT_TLS && numbers[3] != MAIL_SECURITY_STARTTLS) ||
            (numbers[4] != MAIL_SECURITY_IMPLICIT_TLS && numbers[4] != MAIL_SECURITY_STARTTLS)) { ok = 0; break; }
        Account account = {email, email, imap, numbers[0], smtp, numbers[1],
            (MailProvider)numbers[2], (MailSecurity)numbers[3], (MailSecurity)numbers[4], ca_file, client_id};
        if (storage_account_add(db, &account) != 0) { ok = 0; break; }
        imported++;
        if (json_object_object_get_ex(item, "credentials", &credentials) && json_object_is_type(credentials, json_type_object)) {
            json_object_object_foreach(credentials, kind, secret) {
                if (!json_object_is_type(secret, json_type_string) ||
                    oauth_credential_import(email, kind, json_object_get_string(secret)) != 0) { ok = 0; break; }
            }
        }
    }
    if (ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
        report->imported = imported;
        result = 0;
    } else {
        int compensation_failed = 0;
        for (size_t i = 0; i < imported; ++i) {
            struct json_object *item = json_object_array_get_idx(accounts, i), *field = NULL;
            if (item && json_object_object_get_ex(item, "email", &field) &&
                oauth_forget(json_object_get_string(field)) != 0) compensation_failed = 1;
        }
        (void)sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        backup_error(report, compensation_failed
            ? _("A importação falhou; algumas credenciais podem ter permanecido no cofre.")
            : _("A importação falhou; nenhuma conta foi adicionada."));
    }
import_done:
    if (file) fclose(file);
    if (root) { wipe_json_credentials(root); json_object_put(root); }
    if (cipher) { OPENSSL_cleanse(cipher, allocation_size); free(cipher); }
    if (plain) { OPENSSL_cleanse(plain, allocation_size); free(plain); }
    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(aad, sizeof(aad));
    OPENSSL_cleanse(salt, sizeof(salt)); OPENSSL_cleanse(nonce, sizeof(nonce)); OPENSSL_cleanse(tag, sizeof(tag));
    if (result != 0 && report->error[0] == '\0') backup_error(report, "Backup operation failed.");
    return result;
}


int mail_backup_import(sqlite3 *db, const char *path, const char *passphrase, MailBackupResult *report)
{
    return backup_import(db, path, passphrase, report, 0);
}

int mail_backup_check(const char *path, MailBackupResult *report)
{
    return backup_import(NULL, path, NULL, report, 1);
}
