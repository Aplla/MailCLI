#include "network.h"
#include "i18n.h"

#include <curl/curl.h>
#include <glib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/rand.h>
#include <pthread.h>

#include "network_internal.h"

static pthread_once_t curl_init_once = PTHREAD_ONCE_INIT;
static CURLcode curl_init_status = CURLE_FAILED_INIT;

static void initialize_curl_global(void)
{
    curl_init_status = curl_global_init(CURL_GLOBAL_DEFAULT);
}

int network_initialize(void)
{
    if (pthread_once(&curl_init_once, initialize_curl_global) != 0) return 0;
    return curl_init_status == CURLE_OK;
}

static int append_mailbox_output(char *output, size_t capacity, size_t *used,
                                 const char *bytes, size_t length)
{
    if (length >= capacity - *used) return -1;
    memcpy(output + *used, bytes, length);
    *used += length;
    output[*used] = '\0';
    return 0;
}

int network_imap_mailbox_encode_utf7(const char *utf8, char *output, size_t capacity)
{
    GByteArray *run;
    size_t used = 0, input_length;
    const char *cursor;
    if (output == NULL || capacity == 0) return -1;
    output[0] = '\0';
    if (utf8 == NULL || (input_length = strlen(utf8)) > 1024 ||
        !g_utf8_validate(utf8, (gssize)input_length, NULL)) return -1;
    run = g_byte_array_new();
    if (run == NULL) return -1;
    cursor = utf8;
    while (*cursor) {
        gunichar character = g_utf8_get_char(cursor);
        if (character >= 0x20 && character <= 0x7e) {
            if (run->len != 0) {
                gchar *base64 = g_base64_encode(run->data, run->len);
                size_t encoded_length = base64 ? strlen(base64) : 0;
                while (encoded_length && base64[encoded_length - 1] == '=') --encoded_length;
                for (size_t i = 0; i < encoded_length; ++i)
                    if (base64[i] == '/') base64[i] = ',';
                if (base64 == NULL || append_mailbox_output(output, capacity, &used, "&", 1) != 0 ||
                    append_mailbox_output(output, capacity, &used, base64, encoded_length) != 0 ||
                    append_mailbox_output(output, capacity, &used, "-", 1) != 0) {
                    g_free(base64); g_byte_array_unref(run); output[0] = '\0'; return -1;
                }
                g_free(base64);
                g_byte_array_set_size(run, 0);
            }
            if (character == '&') {
                if (append_mailbox_output(output, capacity, &used, "&-", 2) != 0) {
                    g_byte_array_unref(run); output[0] = '\0'; return -1;
                }
            } else {
                char ascii = (char)character;
                if (append_mailbox_output(output, capacity, &used, &ascii, 1) != 0) {
                    g_byte_array_unref(run); output[0] = '\0'; return -1;
                }
            }
        } else {
            char encoded_utf8[8];
            gint byte_count = g_unichar_to_utf8(character, encoded_utf8);
            glong units = 0;
            gunichar2 *utf16 = g_utf8_to_utf16(encoded_utf8, byte_count, NULL, &units, NULL);
            if (units <= 0 || utf16 == NULL) { g_free(utf16); g_byte_array_unref(run); output[0] = '\0'; return -1; }
            for (glong i = 0; i < units; ++i) {
                guint8 octets[2] = {(guint8)(utf16[i] >> 8), (guint8)(utf16[i] & 0xff)};
                g_byte_array_append(run, octets, sizeof(octets));
            }
            g_free(utf16);
        }
        cursor = g_utf8_next_char(cursor);
    }
    if (run->len != 0) {
        gchar *base64 = g_base64_encode(run->data, run->len);
        size_t encoded_length = base64 ? strlen(base64) : 0;
        while (encoded_length && base64[encoded_length - 1] == '=') --encoded_length;
        for (size_t i = 0; i < encoded_length; ++i)
            if (base64[i] == '/') base64[i] = ',';
        if (base64 == NULL || append_mailbox_output(output, capacity, &used, "&", 1) != 0 ||
            append_mailbox_output(output, capacity, &used, base64, encoded_length) != 0 ||
            append_mailbox_output(output, capacity, &used, "-", 1) != 0) {
            g_free(base64); g_byte_array_unref(run); output[0] = '\0'; return -1;
        }
        g_free(base64);
    }
    g_byte_array_unref(run);
    return 0;
}

int network_imap_mailbox_decode_utf7(const char *modified_utf7, char *output, size_t capacity)
{
    size_t used = 0;
    if (output == NULL || capacity == 0) return -1;
    output[0] = '\0';
    if (modified_utf7 == NULL || strlen(modified_utf7) > 1024) return -1;
    for (size_t i = 0; modified_utf7[i] != '\0';) {
        if (modified_utf7[i] == '&') {
            size_t end = i + 1;
            while (modified_utf7[end] != '\0' && modified_utf7[end] != '-') ++end;
            if (modified_utf7[end] != '-') { output[0] = '\0'; return -1; }
            if (end == i + 1) {
                if (append_mailbox_output(output, capacity, &used, "&", 1) != 0) { output[0] = '\0'; return -1; }
            } else {
                size_t encoded_length = end - i - 1;
                gchar *base64 = g_strndup(modified_utf7 + i + 1, encoded_length);
                if (base64 == NULL) { output[0] = '\0'; return -1; }
                for (size_t j = 0; j < encoded_length; ++j) {
                    if (base64[j] == ',') base64[j] = '/';
                    else if (!(g_ascii_isalnum(base64[j]) || base64[j] == '+' || base64[j] == '/')) {
                        g_free(base64); output[0] = '\0'; return -1;
                    }
                }
                size_t padded_length = encoded_length + ((4 - encoded_length % 4) % 4);
                gchar *padded = g_malloc(padded_length + 1);
                if (padded == NULL) { g_free(base64); output[0] = '\0'; return -1; }
                memcpy(padded, base64, encoded_length);
                for (size_t j = encoded_length; j < padded_length; ++j) padded[j] = '=';
                padded[padded_length] = '\0';
                gsize decoded_length = 0;
                guchar *decoded = g_base64_decode(padded, &decoded_length);
                GError *conversion_error = NULL;
                gsize bytes_read = 0, bytes_written = 0;
                gchar *utf8 = decoded && decoded_length % 2 == 0
                    ? g_convert((const gchar *)decoded, (gssize)decoded_length,
                        "UTF-8", "UTF-16BE", &bytes_read, &bytes_written, &conversion_error)
                    : NULL;
                int valid = utf8 != NULL && bytes_read == decoded_length &&
                    memchr(utf8, '\0', bytes_written) == NULL;
                if (valid) valid = append_mailbox_output(output, capacity, &used, utf8, bytes_written) == 0;
                if (conversion_error) g_error_free(conversion_error);
                g_free(utf8); g_free(decoded); g_free(padded); g_free(base64);
                if (!valid) { output[0] = '\0'; return -1; }
            }
            i = end + 1;
        } else {
            unsigned char c = (unsigned char)modified_utf7[i];
            if (c < 0x20 || c > 0x7e) { output[0] = '\0'; return -1; }
            output[used] = (char)c;
            ++used;
            if (used >= capacity) { output[0] = '\0'; return -1; }
            output[used] = '\0';
            ++i;
        }
    }
    return 0;
}

int valid_host(const char *host)
{
    return provider_valid_host(host);
}

static int cancel_curl_transfer(void *context, curl_off_t download_total,
                               curl_off_t download_now, curl_off_t upload_total,
                               curl_off_t upload_now)
{
    (void)download_total;
    (void)download_now;
    (void)upload_total;
    (void)upload_now;
    atomic_bool *cancel_requested = context;
    return cancel_requested != NULL && atomic_load(cancel_requested);
}

int configure_curl_cancellation(CURL *curl, atomic_bool *cancel_requested)
{
    if (cancel_requested == NULL) return 0;
    return curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancel_curl_transfer) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel_requested) == CURLE_OK ? 0 : -1;
}

int operation_cancelled(atomic_bool *cancel_requested, char *error, size_t size)
{
    if (cancel_requested == NULL || !atomic_load(cancel_requested)) return 0;
    if (error && size) (void)snprintf(error, size, _("Operação cancelada."));
    return 1;
}

size_t discard_response(char *data, size_t size, size_t count, void *context)
{
    (void)data;
    (void)context;
    if (size != 0 && count > (size_t)-1 / size) return 0;
    return size * count;
}

static int authenticate(const char *host, int port, MailSecurity security, const char *username,
                        const char *secret, int oauth2, const char *ca_file, MailProtocol protocol,
                        char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    CURLcode code;
    char url[512];
    char curl_error[CURL_ERROR_SIZE] = {0};
    const char *scheme;
    const char *command = "NOOP";
    int result = -1;

    if (error != NULL && error_size > 0) error[0] = '\0';
    if (!valid_host(host) || username == NULL || secret == NULL || secret[0] == '\0' || port < 1 || port > 65535) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, _("Configuração de servidor inválida."));
        return -1;
    }
    if (security != MAIL_SECURITY_IMPLICIT_TLS && security != MAIL_SECURITY_STARTTLS) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, _("Modo TLS não reconhecido."));
        return -1;
    }
    if (protocol == MAIL_PROTOCOL_IMAP)
        scheme = security == MAIL_SECURITY_IMPLICIT_TLS ? "imaps" : "imap";
    else
        scheme = security == MAIL_SECURITY_IMPLICIT_TLS ? "smtps" : "smtp";
    if (snprintf(url, sizeof(url), "%s://%s:%d/", scheme, host, port) >= (int)sizeof(url)) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, _("Endereço de servidor muito longo."));
        return -1;
    }

    code = network_initialize() ? CURLE_OK : CURLE_FAILED_INIT;
    if (code != CURLE_OK) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, _("Não foi possível iniciar libcurl."));
        return -1;
    }
    curl = curl_easy_init();
    if (curl == NULL) goto cleanup;
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto cleanup;

#define SETOPT(option, value) do { code = curl_easy_setopt(curl, option, value); if (code != CURLE_OK) goto cleanup; } while (0)
    SETOPT(CURLOPT_URL, url);
    SETOPT(CURLOPT_USERNAME, username);
    SETOPT(CURLOPT_ERRORBUFFER, curl_error);
    SETOPT(CURLOPT_CONNECTTIMEOUT, MAILCLI_AUTH_CONNECT_TIMEOUT);
    SETOPT(CURLOPT_TIMEOUT, MAILCLI_AUTH_TIMEOUT);
    SETOPT(CURLOPT_NOSIGNAL, 1L);
    SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
    SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
    if (ca_file != NULL && ca_file[0] != '\0') SETOPT(CURLOPT_CAINFO, ca_file);
    SETOPT(CURLOPT_WRITEFUNCTION, discard_response);
    SETOPT(CURLOPT_CUSTOMREQUEST, command);
    SETOPT(CURLOPT_NOBODY, 1L);
    if (security == MAIL_SECURITY_STARTTLS)
        SETOPT(CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
    if (oauth2) {
        SETOPT(CURLOPT_XOAUTH2_BEARER, secret);
        SETOPT(CURLOPT_LOGIN_OPTIONS, "AUTH=XOAUTH2");
    } else {
        SETOPT(CURLOPT_PASSWORD, secret);
    }
#undef SETOPT

    code = curl_easy_perform(curl);
    if (code == CURLE_OK) result = 0;
    else if (error != NULL && error_size > 0)
        (void)snprintf(error, error_size, _("%s"), curl_error[0] != '\0' ? curl_error : curl_easy_strerror(code));

cleanup:
    if (result != 0 && error != NULL && error_size > 0 && error[0] == '\0') {
        const char *message = curl != NULL ? curl_easy_strerror(code) : _("Não foi possível criar a conexão.");
        (void)snprintf(error, error_size, _("%s"), message);
    }
    if (curl != NULL) curl_easy_cleanup(curl);
    return result;
}

int network_imap_authenticate(const Account *account, const char *username, const char *secret, int oauth2, char *error, size_t error_size)
{
    if (account == NULL) return -1;
    return authenticate(account->imap_host, account->imap_port, account->imap_security, username,
                        secret, oauth2, account->tls_ca_file, MAIL_PROTOCOL_IMAP, error, error_size, NULL);
}

int network_smtp_authenticate(const Account *account, const char *username, const char *secret, int oauth2, char *error, size_t error_size)
{
    if (account == NULL) return -1;
    return authenticate(account->smtp_host, account->smtp_port, account->smtp_security, username,
                        secret, oauth2, account->tls_ca_file, MAIL_PROTOCOL_SMTP, error, error_size, NULL);
}

#ifdef MAILCLI_PROTOCOL_TESTING
/* Thread-local fault injection/metrics; absent from production builds. */
static _Thread_local size_t test_buffer_budget;
static _Thread_local size_t test_buffer_live;
static _Thread_local size_t test_buffer_peak;
static _Thread_local size_t test_allocations_left = SIZE_MAX;

void network_test_buffer_configure(size_t budget, size_t allocations_left)
{
    test_buffer_budget = budget;
    test_buffer_live = test_buffer_peak = 0;
    test_allocations_left = allocations_left;
}

void network_test_buffer_metrics(size_t *live, size_t *peak)
{
    *live = test_buffer_live;
    *peak = test_buffer_peak;
}
#endif

size_t mail_fetch_buffer_budget(void)
{
#ifdef MAILCLI_PROTOCOL_TESTING
    if (test_buffer_budget != 0) return test_buffer_budget;
#endif
    return MAIL_IMAP_BUFFER_BUDGET;
}

void free_mail_buffer(MailBuffer *buffer)
{
    if (buffer == NULL) return;
    if (buffer->budget_used != NULL) {
#ifdef MAILCLI_PROTOCOL_TESTING
        test_buffer_live -= buffer->capacity;
#endif
        if (buffer->capacity <= *buffer->budget_used) *buffer->budget_used -= buffer->capacity;
        else *buffer->budget_used = 0;
    }
    free(buffer->data);
    *buffer = (MailBuffer){0};
}

size_t collect_mail(char *data, size_t size, size_t count, void *context)
{
    MailBuffer *buffer = context;
    size_t amount;
    if (size != 0 && count > SIZE_MAX / size) return 0;
    amount = size * count;
    size_t limit = buffer->limit ? buffer->limit : 2U * 1024U * 1024U;
    if (buffer->length > limit || amount > limit - buffer->length) {
        buffer->failed = 1;
        return 0;
    }
    if (buffer->length + amount + 1 > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity : 4096;
        while (capacity < buffer->length + amount + 1) capacity *= 2;
        size_t growth = capacity - buffer->capacity;
        if (buffer->budget_used != NULL &&
            (*buffer->budget_used > buffer->budget_limit ||
             growth > buffer->budget_limit - *buffer->budget_used)) {
            buffer->failed = 1;
            return 0;
        }
#ifdef MAILCLI_PROTOCOL_TESTING
        if (buffer->budget_used != NULL && test_allocations_left != SIZE_MAX) {
            if (test_allocations_left == 0) { buffer->failed = 1; return 0; }
            test_allocations_left--;
        }
#endif
        char *grown = realloc(buffer->data, capacity);
        if (grown == NULL) { buffer->failed = 1; return 0; }
        buffer->data = grown;
        buffer->capacity = capacity;
        if (buffer->budget_used != NULL) *buffer->budget_used += growth;
#ifdef MAILCLI_PROTOCOL_TESTING
        if (buffer->budget_used != NULL) {
            test_buffer_live += growth;
            if (test_buffer_live > test_buffer_peak) test_buffer_peak = test_buffer_live;
        }
#endif
    }
    memcpy(buffer->data + buffer->length, data, amount);
    buffer->length += amount;
    buffer->data[buffer->length] = '\0';
    return amount;
}

#ifdef MAILCLI_TESTING
int network_test_mail_buffer_two_writes(size_t response_limit, size_t budget_limit,
                                        size_t first_size, size_t second_size,
                                        size_t *budget_used, int *failed)
{
    size_t internal_budget_used = 0;
    MailBuffer buffer = {.limit = response_limit, .budget_used = &internal_budget_used,
                         .budget_limit = budget_limit};
    const size_t chunks[] = {first_size, second_size};
    if (budget_used == NULL || failed == NULL) return -1;
    *budget_used = 0;
    *failed = 0;
    for (size_t index = 0; index < sizeof(chunks) / sizeof(chunks[0]); ++index) {
        char *chunk = malloc(chunks[index] ? chunks[index] : 1U);
        if (chunk == NULL) { free_mail_buffer(&buffer); return -1; }
        memset(chunk, 'x', chunks[index]);
        size_t written = collect_mail(chunk, 1, chunks[index], &buffer);
        free(chunk);
        if (written != chunks[index]) break;
    }
    *budget_used = internal_budget_used;
    *failed = buffer.failed;
    free_mail_buffer(&buffer);
    return 0;
}
#endif

int configure_mail_transfer(CURL *curl, const Account *account,
                                   const char *username, const char *secret,
                                   int oauth2, const char *mailbox, char *url, size_t url_capacity,
                                   char *error, size_t error_size)
{
    const char *scheme = account->imap_security == MAIL_SECURITY_IMPLICIT_TLS ? "imaps" : "imap";
    if (valid_host(account->imap_host) == 0 || username == NULL || secret == NULL ||
        secret[0] == '\0' || account->imap_port < 1 || account->imap_port > 65535) {
        if (error && error_size) (void)snprintf(error, error_size, _("Configuração IMAP inválida."));
        return -1;
    }
    if (mailbox == NULL || mailbox[0] == '\0' || strpbrk(mailbox, "\r\n") != NULL) {
        if (error && error_size) (void)snprintf(error, error_size, _("Pasta IMAP inválida."));
        return -1;
    }
    char encoded_mailbox[3072];
    if (network_imap_mailbox_encode_utf7(mailbox, encoded_mailbox, sizeof(encoded_mailbox)) != 0) {
        if (error && error_size) (void)snprintf(error, error_size, _("Nome de pasta IMAP inválido."));
        return -1;
    }
    char *escaped_mailbox = curl_easy_escape(curl, encoded_mailbox, 0);
    if (escaped_mailbox == NULL) return -1;
    int n = snprintf(url, url_capacity, "%s://%s:%d/%s", scheme,
                     account->imap_host, account->imap_port, escaped_mailbox);
    curl_free(escaped_mailbox);
    if (n < 0 || (size_t)n >= url_capacity) {
        if (error && error_size) (void)snprintf(error, error_size, _("Endereço IMAP muito longo."));
        return -1;
    }
#define MAIL_SETOPT(option, value) do { \
    CURLcode option_result = curl_easy_setopt(curl, option, value); \
    if (option_result != CURLE_OK) { \
        if (error && error_size) (void)snprintf(error, error_size, _("%s"), curl_easy_strerror(option_result)); \
        return -1; \
    } \
} while (0)
    MAIL_SETOPT(CURLOPT_URL, url);
    MAIL_SETOPT(CURLOPT_USERNAME, username);
    MAIL_SETOPT(CURLOPT_CONNECTTIMEOUT, MAILCLI_AUTH_CONNECT_TIMEOUT);
    MAIL_SETOPT(CURLOPT_TIMEOUT, MAILCLI_MAIL_TIMEOUT);
    MAIL_SETOPT(CURLOPT_NOSIGNAL, 1L);
    MAIL_SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
    MAIL_SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
    if (account->tls_ca_file && account->tls_ca_file[0])
        MAIL_SETOPT(CURLOPT_CAINFO, account->tls_ca_file);
    MAIL_SETOPT(CURLOPT_WRITEFUNCTION, collect_mail);
    if (oauth2) {
        MAIL_SETOPT(CURLOPT_XOAUTH2_BEARER, secret);
        MAIL_SETOPT(CURLOPT_LOGIN_OPTIONS, "AUTH=XOAUTH2");
    } else {
        MAIL_SETOPT(CURLOPT_PASSWORD, secret);
    }
    if (account->imap_security == MAIL_SECURITY_STARTTLS)
        MAIL_SETOPT(CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
#undef MAIL_SETOPT
    return 0;
}

int network_imap_authenticate_cancelable(const Account *account, const char *username,
        const char *secret, int oauth2, char *error, size_t error_size,
        atomic_bool *cancel_requested)
{
    if (!account) return -1;
    return authenticate(account->imap_host, account->imap_port, account->imap_security,
        username, secret, oauth2, account->tls_ca_file, MAIL_PROTOCOL_IMAP,
        error, error_size, cancel_requested);
}
