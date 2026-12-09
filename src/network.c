#include "network.h"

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

#ifdef MAILCLI_PROTOCOL_TESTING
#define MAILCLI_AUTH_CONNECT_TIMEOUT 2L
#define MAILCLI_AUTH_TIMEOUT 2L
#define MAILCLI_MAIL_TIMEOUT 2L
#define MAILCLI_SMTP_CONNECT_TIMEOUT 2L
#define MAILCLI_SMTP_TIMEOUT 2L
#else
#define MAILCLI_AUTH_CONNECT_TIMEOUT 15L
#define MAILCLI_AUTH_TIMEOUT 30L
#define MAILCLI_MAIL_TIMEOUT 45L
#define MAILCLI_SMTP_CONNECT_TIMEOUT 15L
#define MAILCLI_SMTP_TIMEOUT 45L
#endif

typedef enum { MAIL_PROTOCOL_IMAP, MAIL_PROTOCOL_SMTP } MailProtocol;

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

static int valid_host(const char *host)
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

static int configure_curl_cancellation(CURL *curl, atomic_bool *cancel_requested)
{
    if (cancel_requested == NULL) return 0;
    return curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancel_curl_transfer) == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel_requested) == CURLE_OK ? 0 : -1;
}

static int operation_cancelled(atomic_bool *cancel_requested, char *error, size_t size)
{
    if (cancel_requested == NULL || !atomic_load(cancel_requested)) return 0;
    if (error && size) (void)snprintf(error, size, "Operação cancelada.");
    return 1;
}

static size_t discard_response(char *data, size_t size, size_t count, void *context)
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
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, "Configuração de servidor inválida.");
        return -1;
    }
    if (security != MAIL_SECURITY_IMPLICIT_TLS && security != MAIL_SECURITY_STARTTLS) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, "Modo TLS não reconhecido.");
        return -1;
    }
    if (protocol == MAIL_PROTOCOL_IMAP)
        scheme = security == MAIL_SECURITY_IMPLICIT_TLS ? "imaps" : "imap";
    else
        scheme = security == MAIL_SECURITY_IMPLICIT_TLS ? "smtps" : "smtp";
    if (snprintf(url, sizeof(url), "%s://%s:%d/", scheme, host, port) >= (int)sizeof(url)) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, "Endereço de servidor muito longo.");
        return -1;
    }

    code = network_initialize() ? CURLE_OK : CURLE_FAILED_INIT;
    if (code != CURLE_OK) {
        if (error != NULL && error_size > 0) (void)snprintf(error, error_size, "Não foi possível iniciar libcurl.");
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
        (void)snprintf(error, error_size, "%s", curl_error[0] != '\0' ? curl_error : curl_easy_strerror(code));

cleanup:
    if (result != 0 && error != NULL && error_size > 0 && error[0] == '\0') {
        const char *message = curl != NULL ? curl_easy_strerror(code) : "Não foi possível criar a conexão.";
        (void)snprintf(error, error_size, "%s", message);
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

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    size_t limit;
    size_t *budget_used;
    size_t budget_limit;
    int failed;
} MailBuffer;

#define MAIL_IMAP_RESPONSE_LIMIT (2U * 1024U * 1024U)
/* Caps active response-buffer capacity within one fetch batch. */
#define MAIL_IMAP_BUFFER_BUDGET (16U * 1024U * 1024U)
#define MAIL_IMAP_FETCH_BATCH_SIZE 4U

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

static size_t mail_fetch_buffer_budget(void)
{
#ifdef MAILCLI_PROTOCOL_TESTING
    if (test_buffer_budget != 0) return test_buffer_budget;
#endif
    return MAIL_IMAP_BUFFER_BUDGET;
}

static void free_mail_buffer(MailBuffer *buffer)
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

static size_t collect_mail(char *data, size_t size, size_t count, void *context)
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

static int configure_mail_transfer(CURL *curl, const Account *account,
                                   const char *username, const char *secret,
                                   int oauth2, const char *mailbox, char *url, size_t url_capacity,
                                   char *error, size_t error_size)
{
    const char *scheme = account->imap_security == MAIL_SECURITY_IMPLICIT_TLS ? "imaps" : "imap";
    if (valid_host(account->imap_host) == 0 || username == NULL || secret == NULL ||
        secret[0] == '\0' || account->imap_port < 1 || account->imap_port > 65535) {
        if (error && error_size) (void)snprintf(error, error_size, "Configuração IMAP inválida.");
        return -1;
    }
    if (mailbox == NULL || mailbox[0] == '\0' || strpbrk(mailbox, "\r\n") != NULL) {
        if (error && error_size) (void)snprintf(error, error_size, "Pasta IMAP inválida.");
        return -1;
    }
    char *escaped_mailbox = curl_easy_escape(curl, mailbox, 0);
    if (escaped_mailbox == NULL) return -1;
    int n = snprintf(url, url_capacity, "%s://%s:%d/%s", scheme,
                     account->imap_host, account->imap_port, escaped_mailbox);
    curl_free(escaped_mailbox);
    if (n < 0 || (size_t)n >= url_capacity) {
        if (error && error_size) (void)snprintf(error, error_size, "Endereço IMAP muito longo.");
        return -1;
    }
#define MAIL_SETOPT(option, value) do { \
    CURLcode option_result = curl_easy_setopt(curl, option, value); \
    if (option_result != CURLE_OK) { \
        if (error && error_size) (void)snprintf(error, error_size, "%s", curl_easy_strerror(option_result)); \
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

static void copy_header_value(const char *raw, size_t header_length, const char *wanted,
                              char *output, size_t capacity)
{
    size_t wanted_length = strlen(wanted);
    const char *line = raw;
    int collecting = 0;
    output[0] = '\0';
    while ((size_t)(line - raw) < header_length) {
        const char *end = strstr(line, "\n");
        size_t length = end ? (size_t)(end - line) : header_length - (size_t)(line - raw);
        if (length && line[length - 1] == '\r') length--;
        if (length == 0) break;
        if ((size_t)(line - raw) + length < header_length && (line[0] == ' ' || line[0] == '\t')) {
            if (collecting) {
                size_t have = strlen(output);
                if (have + length + 1 < capacity) {
                    output[have++] = ' ';
                    for (size_t i = 0; i < length; ++i) {
                        unsigned char ch = (unsigned char)line[i];
                        output[have + i] = (ch >= 0x20 && ch != 0x7f) ? (char)ch : ' ';
                    }
                    output[have + length] = '\0';
                }
            }
        } else if (length > wanted_length && strncasecmp(line, wanted, wanted_length) == 0 && line[wanted_length] == ':') {
            collecting = 1;
            const char *value = line + wanted_length + 1;
            while (*value == ' ' || *value == '\t') value++;
            size_t value_length = length - (size_t)(value - line);
            if (value_length >= capacity) value_length = capacity - 1;
            for (size_t i = 0; i < value_length; ++i) {
                unsigned char ch = (unsigned char)value[i];
                output[i] = (ch >= 0x20 && ch != 0x7f) ? (char)ch : ' ';
            }
            output[value_length] = '\0';
        } else collecting = 0;
        if (!end) break;
        line = end + 1;
    }
}

static int hex_value(unsigned char ch);
static size_t decode_base64(const char *input, size_t length, char *output, size_t capacity);

static size_t decode_header_q(const char *input, size_t length, char *output, size_t capacity)
{
    size_t used = 0;
    for (size_t i = 0; i < length && used + 1 < capacity; ++i) {
        if (input[i] == '_') output[used++] = ' ';
        else if (input[i] == '=' && i + 2 < length) {
            int high = hex_value((unsigned char)input[i + 1]);
            int low = hex_value((unsigned char)input[i + 2]);
            if (high >= 0 && low >= 0) {
                output[used++] = (char)((high << 4) | low);
                i += 2;
            } else output[used++] = input[i];
        } else output[used++] = input[i];
    }
    output[used] = '\0';
    return used;
}

static void append_header_text(char *output, size_t capacity, size_t *used,
                               const char *text, size_t length)
{
    size_t offset = 0;
    while (offset < length && *used + 1 < capacity) {
        gunichar character = g_utf8_get_char_validated(text + offset, (gssize)(length - offset));
        size_t character_length;
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            unsigned char byte = (unsigned char)text[offset++];
            output[(*used)++] = byte >= 0x20 && byte != 0x7f ? (char)byte : ' ';
            continue;
        }
        character_length = (size_t)(g_utf8_next_char(text + offset) - (text + offset));
        if (*used + character_length >= capacity) break;
        if (character < 0x20 || character == 0x7f) output[(*used)++] = ' ';
        else {
            memcpy(output + *used, text + offset, character_length);
            *used += character_length;
        }
        offset += character_length;
    }
    output[*used] = '\0';
}

static void decode_header_words(const char *input, char *output, size_t capacity)
{
    const char *cursor = input;
    size_t used = 0;
    int previous_encoded = 0;
    if (capacity == 0) return;
    output[0] = '\0';
    while (*cursor != '\0' && used + 1 < capacity) {
        const char *marker = strstr(cursor, "=?");
        if (marker == NULL) {
            append_header_text(output, capacity, &used, cursor, strlen(cursor));
            break;
        }
        size_t plain_length = (size_t)(marker - cursor);
        int only_whitespace = 1;
        for (size_t i = 0; i < plain_length; ++i)
            if (cursor[i] != ' ' && cursor[i] != '\t' && cursor[i] != '\r' && cursor[i] != '\n')
                only_whitespace = 0;
        if (!(previous_encoded && only_whitespace))
            append_header_text(output, capacity, &used, cursor, plain_length);

        const char *charset_start = marker + 2;
        const char *charset_end = strchr(charset_start, '?');
        const char *encoding = charset_end ? charset_end + 1 : NULL;
        const char *payload = encoding && encoding[0] && encoding[1] == '?' ? encoding + 2 : NULL;
        const char *word_end = payload ? strstr(payload, "?=") : NULL;
        if (charset_end == NULL || charset_end == charset_start ||
            (size_t)(charset_end - charset_start) >= 64 || payload == NULL || word_end == NULL ||
            (encoding[0] != 'B' && encoding[0] != 'b' && encoding[0] != 'Q' && encoding[0] != 'q')) {
            append_header_text(output, capacity, &used, marker, 2);
            cursor = marker + 2;
            previous_encoded = 0;
            continue;
        }

        char charset[64];
        size_t charset_length = (size_t)(charset_end - charset_start);
        memcpy(charset, charset_start, charset_length);
        charset[charset_length] = '\0';
        unsigned char decoded[2048];
        size_t encoded_length = (size_t)(word_end - payload);
        size_t decoded_length;
        if (encoding[0] == 'B' || encoding[0] == 'b')
            decoded_length = decode_base64(payload, encoded_length, (char *)decoded, sizeof(decoded));
        else
            decoded_length = decode_header_q(payload, encoded_length, (char *)decoded, sizeof(decoded));

        GError *conversion_error = NULL;
        gsize converted_length = 0;
        gchar *converted = g_convert((const gchar *)decoded, (gssize)decoded_length,
                                     "UTF-8", charset, NULL, &converted_length,
                                     &conversion_error);
        if (converted != NULL) {
            append_header_text(output, capacity, &used, converted, converted_length);
            g_free(converted);
        } else if (g_utf8_validate((const gchar *)decoded, (gssize)decoded_length, NULL)) {
            append_header_text(output, capacity, &used, (const char *)decoded, decoded_length);
        } else {
            append_header_text(output, capacity, &used, marker,
                               (size_t)(word_end + 2 - marker));
        }
        if (conversion_error != NULL) g_error_free(conversion_error);
        cursor = word_end + 2;
        previous_encoded = 1;
    }
}

static int base64_value(unsigned char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

static size_t decode_base64(const char *input, size_t length, char *output, size_t capacity)
{
    unsigned char quartet[4];
    size_t quartet_size = 0, used = 0;
    if (input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    for (size_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)input[i];
        if (isspace(ch)) continue;
        if (ch != '=' && base64_value(ch) < 0) return SIZE_MAX;
        quartet[quartet_size++] = ch;
        if (quartet_size == 4) {
            int a = base64_value(quartet[0]), b = base64_value(quartet[1]);
            int c = quartet[2] == '=' ? 0 : base64_value(quartet[2]);
            int d = quartet[3] == '=' ? 0 : base64_value(quartet[3]);
            if (a < 0 || b < 0 || c < 0 || d < 0 || quartet[0] == '=' || quartet[1] == '=' ||
                (quartet[2] == '=' && quartet[3] != '=') ||
                (quartet[2] == '=' && (b & 15) != 0) ||
                (quartet[3] == '=' && quartet[2] != '=' && (c & 3) != 0)) return SIZE_MAX;
            size_t count = quartet[2] == '=' ? 1U : (quartet[3] == '=' ? 2U : 3U);
            if (count > capacity - 1U - used) return SIZE_MAX;
            output[used++] = (char)((a << 2) | (b >> 4));
            if (count > 1U) output[used++] = (char)((b << 4) | (c >> 2));
            if (count > 2U) output[used++] = (char)((c << 6) | d);
            quartet_size = 0;
            if (count != 3U) {
                for (++i; i < length; ++i)
                    if (!isspace((unsigned char)input[i])) return SIZE_MAX;
                break;
            }
        }
    }
    if (quartet_size != 0) return SIZE_MAX;
    output[used] = '\0';
    return used;
}

static int hex_value(unsigned char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = (unsigned char)tolower(ch);
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static size_t decode_quoted_printable(const char *input, size_t length,
                                      char *output, size_t capacity)
{
    size_t used = 0;
    if (input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    for (size_t i = 0; i < length; ++i) {
        if (input[i] == '=' && i + 1 < length && input[i + 1] == '\r') {
            i++;
            if (i + 1 < length && input[i + 1] == '\n') i++;
        } else if (input[i] == '=' && i + 1 < length && input[i + 1] == '\n') {
            i++;
        } else if (input[i] == '=' && i + 2 < length) {
            int hi = hex_value((unsigned char)input[i + 1]);
            int lo = hex_value((unsigned char)input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                if (used >= capacity - 1U) return SIZE_MAX;
                output[used++] = (char)((hi << 4) | lo);
                i += 2;
            } else return SIZE_MAX;
        } else if (input[i] == '=') return SIZE_MAX;
        else {
            if (used >= capacity - 1U) return SIZE_MAX;
            output[used++] = input[i];
        }
    }
    output[used] = '\0';
    return used;
}

static size_t decode_transfer(const char *encoding, const char *input, size_t length,
                              char *output, size_t capacity)
{
    if (encoding == NULL || input == NULL || output == NULL || capacity == 0) return SIZE_MAX;
    while (isspace((unsigned char)*encoding)) encoding++;
    if (*encoding == '\0' || strcasecmp(encoding, "7bit") == 0 ||
        strcasecmp(encoding, "8bit") == 0 || strcasecmp(encoding, "binary") == 0) {
        if (length > capacity - 1U) return SIZE_MAX;
        memcpy(output, input, length);
        output[length] = '\0';
        return length;
    }
    if (strcasecmp(encoding, "base64") == 0)
        return decode_base64(input, length, output, capacity);
    if (strcasecmp(encoding, "quoted-printable") == 0)
        return decode_quoted_printable(input, length, output, capacity);
    return SIZE_MAX;
}

static size_t html_append_codepoint(char *output, size_t capacity, size_t used, unsigned long value)
{
    char encoded[6];
    int length;
    if (value == 0 || value > 0x10ffffUL || (value >= 0xd800UL && value <= 0xdfffUL)) value = 0xfffdUL;
    if (value <= 0x7fUL) { encoded[0] = (char)value; length = 1; }
    else if (value <= 0x7ffUL) {
        encoded[0] = (char)(0xc0U | (value >> 6));
        encoded[1] = (char)(0x80U | (value & 0x3fU)); length = 2;
    } else if (value <= 0xffffUL) {
        encoded[0] = (char)(0xe0U | (value >> 12));
        encoded[1] = (char)(0x80U | ((value >> 6) & 0x3fU));
        encoded[2] = (char)(0x80U | (value & 0x3fU)); length = 3;
    } else {
        encoded[0] = (char)(0xf0U | (value >> 18));
        encoded[1] = (char)(0x80U | ((value >> 12) & 0x3fU));
        encoded[2] = (char)(0x80U | ((value >> 6) & 0x3fU));
        encoded[3] = (char)(0x80U | (value & 0x3fU)); length = 4;
    }
    if (capacity == 0 || used + (size_t)length >= capacity) return used;
    memcpy(output + used, encoded, (size_t)length);
    return used + (size_t)length;
}

static int html_entity_value(const char *entity, size_t length, unsigned long *value)
{
    struct Entity { const char *name; unsigned long value; };
    static const struct Entity named[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
        {"nbsp", ' '}, {"#39", '\''}, {"copy", 0xa9}, {"reg", 0xae},
        {"ndash", 0x2013}, {"mdash", 0x2014}, {"hellip", 0x2026},
        {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201c},
        {"rdquo", 0x201d}, {"euro", 0x20ac}
    };
    if (length > 1 && entity[0] == '#') {
        char number[16];
        size_t offset = 1;
        int base = 10;
        if (offset < length && (entity[offset] == 'x' || entity[offset] == 'X')) {
            base = 16; offset++;
        }
        if (length - offset == 0 || length - offset >= sizeof(number)) return 0;
        memcpy(number, entity + offset, length - offset);
        number[length - offset] = '\0';
        char *end = NULL;
        errno = 0;
        unsigned long parsed = strtoul(number, &end, base);
        if (errno != 0 || end == number || *end != '\0') return 0;
        *value = parsed;
        return 1;
    }
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i) {
        if (strlen(named[i].name) == length && strncasecmp(entity, named[i].name, length) == 0) {
            *value = named[i].value;
            return 1;
        }
    }
    return 0;
}

size_t network_html_to_text(const char *html, size_t length, char *output, size_t capacity)
{
    size_t used = 0;
    int pending_space = 0;
    if (output == NULL || capacity == 0 || length > (size_t)G_MAXSSIZE) return 0;
    output[0] = '\0';
    if (html == NULL) return 0;
    for (size_t i = 0; i < length && used + 1 < capacity;) {
        if (html[i] == '<') {
            if (i + 3 < length && memcmp(html + i, "<!--", 4) == 0) {
                const char *end = g_strstr_len(html + i + 4, (gssize)(length - i - 4), "-->");
                if (end == NULL) break;
                i = (size_t)(end - html) + 3;
                continue;
            }
            size_t close = i + 1;
            while (close < length && html[close] != '>') close++;
            if (close == length) { i++; continue; }
            size_t name = i + 1;
            while (name < close && isspace((unsigned char)html[name])) name++;
            int closing = name < close && html[name] == '/';
            if (closing) name++;
            size_t name_end = name;
            while (name_end < close && (isalnum((unsigned char)html[name_end]) || html[name_end] == '-')) name_end++;
            size_t name_length = name_end - name;
            if ((!closing && ((name_length == 5 && strncasecmp(html + name, "style", 5) == 0) ||
                              (name_length == 6 && strncasecmp(html + name, "script", 6) == 0) ||
                              (name_length == 4 && strncasecmp(html + name, "head", 4) == 0)))) {
                char end_tag[12];
                (void)snprintf(end_tag, sizeof(end_tag), "</%.*s", (int)name_length, html + name);
                const char *end = g_strstr_len(html + close + 1, (gssize)(length - close - 1), end_tag);
                if (end == NULL) break;
                const char *end_close = memchr(end, '>', length - (size_t)(end - html));
                if (end_close == NULL) break;
                i = (size_t)(end_close - html) + 1;
                pending_space = 1;
                continue;
            }
            int is_br = name_length == 2 && strncasecmp(html + name, "br", 2) == 0;
            int block = (name_length == 1 && strncasecmp(html + name, "p", 1) == 0) ||
                (name_length == 3 && strncasecmp(html + name, "div", 3) == 0) ||
                (name_length == 2 && (strncasecmp(html + name, "li", 2) == 0 ||
                    strncasecmp(html + name, "tr", 2) == 0 || strncasecmp(html + name, "h1", 2) == 0 ||
                    strncasecmp(html + name, "h2", 2) == 0 || strncasecmp(html + name, "h3", 2) == 0 || is_br));
            if (block && (closing || is_br)) {
                while (used > 0 && output[used - 1] == ' ') used--;
                if (used > 0 && output[used - 1] != '\n' && used + 1 < capacity) output[used++] = '\n';
            } else if (name_length == 2 && strncasecmp(html + name, "td", 2) == 0 && closing) {
                pending_space = 1;
            } else pending_space = 1;
            i = close + 1;
            continue;
        }
        if (html[i] == '&') {
            size_t end = i + 1;
            while (end < length && end - i <= 16 && html[end] != ';' &&
                   (isalnum((unsigned char)html[end]) || html[end] == '#')) end++;
            if (end < length && html[end] == ';' && end > i + 1) {
                unsigned long value;
                if (html_entity_value(html + i + 1, end - i - 1, &value)) {
                    if (value <= 0x20UL) pending_space = 1;
                    else {
                        if (pending_space && used > 0 && output[used - 1] != '\n' &&
                            output[used - 1] != ' ' && used + 1 < capacity) output[used++] = ' ';
                        pending_space = 0;
                        used = html_append_codepoint(output, capacity, used, value);
                    }
                    i = end + 1;
                    continue;
                }
            }
        }
        unsigned char ch = (unsigned char)html[i++];
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
            pending_space = 1;
            continue;
        }
        if (ch < 0x20 || ch == 0x7f) continue;
        if (pending_space && used > 0 && output[used - 1] != '\n' && output[used - 1] != ' ' && used + 1 < capacity)
            output[used++] = ' ';
        pending_space = 0;
        output[used++] = (char)ch;
    }
    while (used > 0 && (output[used - 1] == ' ' || output[used - 1] == '\n')) used--;
    output[used] = '\0';
    return used;
}

static const char *find_mime_bytes(const char *data, size_t data_length,
                                   const char *needle, size_t needle_length)
{
    if (data == NULL || needle == NULL || needle_length == 0 || needle_length > data_length)
        return NULL;
    return memmem(data, data_length, needle, needle_length);
}

/* MIME delimiters only count at line starts, with a legal delimiter suffix. */
static const char *find_mime_boundary(const char *data, size_t data_length,
                                      const char *delimiter, size_t delimiter_length)
{
    size_t offset = 0;
    while (offset <= data_length && delimiter_length <= data_length - offset) {
        size_t line_start = offset;
        const char *candidate = find_mime_bytes(data + offset, data_length - offset,
            delimiter, delimiter_length);
        if (candidate == NULL) return NULL;
        offset = (size_t)(candidate - data);
        line_start = offset;
        if (line_start == 0 || data[line_start - 1] == '\n') {
            size_t suffix = line_start + delimiter_length;
            int closing = suffix + 1U < data_length && data[suffix] == '-' &&
                data[suffix + 1U] == '-';
            if (closing) suffix += 2U;
            while (suffix < data_length && (data[suffix] == ' ' || data[suffix] == '\t')) suffix++;
            if (suffix == data_length || data[suffix] == '\n' ||
                (data[suffix] == '\r' && suffix + 1U < data_length && data[suffix + 1U] == '\n'))
                return candidate;
        }
        offset = line_start + delimiter_length;
    }
    return NULL;
}

static int extract_mime_part(const char *headers, size_t header_length,
                             const char *payload, size_t payload_length,
                             char *output, size_t capacity, unsigned depth, int html_part)
{
    char content_type[256] = {0}, encoding[64] = {0}, disposition[128] = {0};
    if (output == NULL || capacity == 0) return 0;
    copy_header_value(headers, header_length, "Content-Type", content_type, sizeof(content_type));
    copy_header_value(headers, header_length, "Content-Transfer-Encoding", encoding, sizeof(encoding));
    copy_header_value(headers, header_length, "Content-Disposition", disposition, sizeof(disposition));
    if (strcasestr(disposition, "attachment") != NULL) return 0;
    if (depth < 8 && strcasestr(content_type, "multipart/") != NULL) {
        char *boundary = strcasestr(content_type, "boundary=");
        if (boundary != NULL) {
            boundary += 9;
            char delimiter[200];
            size_t n = 0;
            if (*boundary == '"') {
                boundary++;
                while (boundary[n] && boundary[n] != '"' && n + 3 < sizeof(delimiter)) n++;
            } else {
                while (boundary[n] && boundary[n] != ';' && boundary[n] != ' ' && n + 3 < sizeof(delimiter)) n++;
            }
            if (n > 0) {
                delimiter[0] = '-'; delimiter[1] = '-';
                memcpy(delimiter + 2, boundary, n); delimiter[n + 2] = '\0';
                size_t delimiter_length = n + 2;
                const char *part = payload;
                const char *payload_end = payload + payload_length;
                while (part < payload_end) {
                    const char *start = find_mime_boundary(part,
                        (size_t)(payload_end - part), delimiter, delimiter_length);
                    if (start == NULL) break;
                    start += delimiter_length;
                    size_t remaining = (size_t)(payload_end - start);
                    if (remaining >= 2 && start[0] == '-' && start[1] == '-') break;
                    if (remaining >= 2 && start[0] == '\r' && start[1] == '\n') start += 2;
                    else if (remaining >= 1 && start[0] == '\n') start++;
                    const char *next = find_mime_boundary(start,
                        (size_t)(payload_end - start), delimiter, delimiter_length);
                    if (next == NULL) break;
                    const char *split = find_mime_bytes(start, (size_t)(next - start),
                        "\r\n\r\n", 4);
                    size_t split_size = 4;
                    if (split == NULL) {
                        split = find_mime_bytes(start, (size_t)(next - start), "\n\n", 2);
                        split_size = 2;
                    }
                    if (split != NULL) {
                        size_t part_header_length = (size_t)(split - start);
                        const char *part_body = split + split_size;
                        size_t part_body_length = (size_t)(next - part_body);
                        if (extract_mime_part(start, part_header_length, part_body,
                                part_body_length, output, capacity, depth + 1, html_part)) return 1;
                    }
                    part = next;
                }
            }
        }
        return 0;
    }
    if (!html_part && (strncasecmp(content_type, "text/plain", 10) == 0 || content_type[0] == '\0')) {
        char *decoded = malloc(payload_length + 1);
        if (decoded == NULL) return 0;
        size_t decoded_size = decode_transfer(encoding, payload, payload_length,
            decoded, payload_length + 1);
        if (decoded_size == SIZE_MAX) { free(decoded); return 0; }
        char charset[80] = {0};
        const char *charset_start = strcasestr(content_type, "charset=");
        if (charset_start != NULL) {
            charset_start += 8;
            size_t charset_length = 0;
            if (*charset_start == '\"' || *charset_start == '\'') {
                char quote = *charset_start++;
                while (charset_start[charset_length] && charset_start[charset_length] != quote &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            } else {
                while (charset_start[charset_length] && charset_start[charset_length] != ';' &&
                       !isspace((unsigned char)charset_start[charset_length]) &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            }
            if (charset_length > 0) {
                memcpy(charset, charset_start, charset_length);
                charset[charset_length] = '\0';
            }
        }
        gchar *utf8 = NULL;
        gsize utf8_length = 0;
        GError *conversion_error = NULL;
        if (charset[0] != '\0' && g_ascii_strcasecmp(charset, "utf-8") != 0 &&
            g_ascii_strcasecmp(charset, "us-ascii") != 0)
            utf8 = g_convert(decoded, (gssize)decoded_size, "UTF-8", charset,
                             NULL, &utf8_length, &conversion_error);
        if (conversion_error != NULL) g_error_free(conversion_error);
        const char *text = utf8 != NULL ? utf8 : decoded;
        size_t text_length = utf8 != NULL ? (size_t)utf8_length : decoded_size;
        if (text_length == 0) {
            if (utf8 != NULL) g_free(utf8);
            free(decoded);
            return 0;
        }
        if (strcasestr(text, "<html") || strcasestr(text, "<body") ||
            strcasestr(text, "<style") || strcasestr(text, "<table"))
            (void)network_html_to_text(text, text_length, output, capacity);
        else {
            size_t copy_size = text_length < capacity - 1 ? text_length : capacity - 1;
            size_t used = 0;
            for (size_t i = 0; i < copy_size && used + 1 < capacity; ++i) {
                unsigned char ch = (unsigned char)text[i];
                if (ch == '\r') continue;
                output[used++] = (ch < 0x20 && ch != '\n' && ch != '\t') || ch == 0x7f
                    ? ' ' : (char)ch;
            }
            output[used] = '\0';
        }
        if (utf8 != NULL) g_free(utf8);
        free(decoded);
        return 1;
    }
    if (html_part && strncasecmp(content_type, "text/html", 9) == 0) {
        char *decoded = malloc(payload_length + 1);
        if (decoded == NULL) return 0;
        size_t decoded_size = decode_transfer(encoding, payload, payload_length,
                                              decoded, payload_length + 1);
        if (decoded_size == SIZE_MAX) { free(decoded); return 0; }
        char charset[80] = {0};
        const char *charset_start = strcasestr(content_type, "charset=");
        if (charset_start != NULL) {
            charset_start += 8;
            size_t charset_length = 0;
            if (*charset_start == '\"' || *charset_start == '\'') {
                char quote = *charset_start++;
                while (charset_start[charset_length] && charset_start[charset_length] != quote &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            } else {
                while (charset_start[charset_length] && charset_start[charset_length] != ';' &&
                       !isspace((unsigned char)charset_start[charset_length]) &&
                       charset_length + 1 < sizeof(charset)) charset_length++;
            }
            if (charset_length > 0) {
                memcpy(charset, charset_start, charset_length);
                charset[charset_length] = '\0';
            }
        }
        gchar *utf8 = NULL;
        gsize utf8_length = 0;
        GError *conversion_error = NULL;
        if (charset[0] != '\0' && g_ascii_strcasecmp(charset, "utf-8") != 0 &&
            g_ascii_strcasecmp(charset, "us-ascii") != 0)
            utf8 = g_convert(decoded, (gssize)decoded_size, "UTF-8", charset,
                             NULL, &utf8_length, &conversion_error);
        if (conversion_error != NULL) g_error_free(conversion_error);
        (void)network_html_to_text(utf8 != NULL ? utf8 : decoded,
            utf8 != NULL ? (size_t)utf8_length : decoded_size, output, capacity);
        if (utf8 != NULL) g_free(utf8);
        free(decoded);
        return 1;
    }
    return 0;
}

static int text_contains_any(const char *text, const char *const values[], size_t count)
{
    if (text == NULL) return 0;
    for (size_t i = 0; i < count; ++i)
        if (strcasestr(text, values[i]) != NULL) return 1;
    return 0;
}

MailCategory network_classify_message_category(const char *raw, size_t header_length,
                                                const char *from, const char *subject,
                                                int gmail_extensions)
{
    char list_id[256] = {0}, list_post[256] = {0}, unsubscribe[256] = {0};
    char precedence[64] = {0}, auto_submitted[64] = {0};
    if (gmail_extensions) {
        const char *labels = strcasestr(raw, "X-GM-LABELS");
        const char *labels_end = labels ? strchr(labels, ')') : NULL;
        if (labels && (size_t)(labels - raw) < header_length && labels_end &&
            (size_t)(labels_end - raw) < header_length) {
            if (strcasestr(labels, "CATEGORY_SOCIAL") && strcasestr(labels, "CATEGORY_SOCIAL") < labels_end)
                return MAIL_CATEGORY_SOCIAL;
            if (strcasestr(labels, "CATEGORY_PROMOTIONS") && strcasestr(labels, "CATEGORY_PROMOTIONS") < labels_end)
                return MAIL_CATEGORY_PROMOTIONS;
            if (strcasestr(labels, "CATEGORY_UPDATES") && strcasestr(labels, "CATEGORY_UPDATES") < labels_end)
                return MAIL_CATEGORY_UPDATES;
            if (strcasestr(labels, "CATEGORY_FORUMS") && strcasestr(labels, "CATEGORY_FORUMS") < labels_end)
                return MAIL_CATEGORY_FORUMS;
            if (strcasestr(labels, "CATEGORY_PURCHASES") && strcasestr(labels, "CATEGORY_PURCHASES") < labels_end)
                return MAIL_CATEGORY_PURCHASES;
            if (strcasestr(labels, "CATEGORY_PERSONAL") && strcasestr(labels, "CATEGORY_PERSONAL") < labels_end)
                return MAIL_CATEGORY_PRIMARY;
        }
    }
    copy_header_value(raw, header_length, "List-ID", list_id, sizeof(list_id));
    copy_header_value(raw, header_length, "List-Post", list_post, sizeof(list_post));
    copy_header_value(raw, header_length, "List-Unsubscribe", unsubscribe, sizeof(unsubscribe));
    copy_header_value(raw, header_length, "Precedence", precedence, sizeof(precedence));
    copy_header_value(raw, header_length, "Auto-Submitted", auto_submitted, sizeof(auto_submitted));
    if (list_id[0] || list_post[0]) return MAIL_CATEGORY_FORUMS;
    static const char *const social_domains[] = {
        "facebook.com", "instagram.com", "linkedin.com", "twitter.com", "x.com",
        "tiktok.com", "snapchat.com", "pinterest.com", "reddit.com"
    };
    if (text_contains_any(from, social_domains, sizeof(social_domains) / sizeof(social_domains[0])))
        return MAIL_CATEGORY_SOCIAL;
    static const char *const purchase_terms[] = {
        "compra", "pedido", "order", "purchase", "invoice", "nota fiscal", "rastreio", "tracking"
    };
    if (text_contains_any(subject, purchase_terms, sizeof(purchase_terms) / sizeof(purchase_terms[0])))
        return MAIL_CATEGORY_PURCHASES;
    static const char *const promotion_terms[] = {
        "promoção", "promocao", "oferta", "desconto", "cupom", "sale", "deal", "newsletter"
    };
    if (unsubscribe[0] || strcasestr(precedence, "bulk") ||
        text_contains_any(subject, promotion_terms, sizeof(promotion_terms) / sizeof(promotion_terms[0])))
        return MAIL_CATEGORY_PROMOTIONS;
    static const char *const update_terms[] = {
        "recibo", "pedido", "entrega", "fatura", "verificação", "verificacao",
        "segurança", "seguranca", "alerta", "confirmação", "confirmacao", "código", "codigo"
    };
    if (auto_submitted[0] || text_contains_any(from, (const char *const[]){"no-reply", "noreply", "notification"}, 3) ||
        text_contains_any(subject, update_terms, sizeof(update_terms) / sizeof(update_terms[0])))
        return MAIL_CATEGORY_UPDATES;
    return MAIL_CATEGORY_PRIMARY;
}

static void parse_message(unsigned long uid, const char *raw, MailMessage *message,
                          int gmail_extensions)
{
    const char *separator = strstr(raw, "\r\n\r\n");
    size_t separator_size = 4;
    if (separator == NULL) { separator = strstr(raw, "\n\n"); separator_size = 2; }
    message->uid = uid;
    message->is_read = 0;
    message->is_starred = 0;
    message->from[0] = message->subject[0] = message->date[0] = message->body[0] = '\0';
    message->message_id[0] = '\0';
    size_t header_length = separator == NULL ? strlen(raw) : (size_t)(separator - raw);
    const char *header_end = raw + header_length;
    const char *flags = strcasestr(raw, "FLAGS (");
    if (flags != NULL && flags < header_end) {
        const char *flags_end = strchr(flags, ')');
        if (flags_end != NULL && flags_end < header_end) {
            size_t flags_length = (size_t)(flags_end - flags);
            message->is_read = strncasecmp(flags, "FLAGS (", 7) == 0 &&
                strcasestr(flags, "\\Seen") != NULL &&
                (size_t)(strcasestr(flags, "\\Seen") - flags) < flags_length;
            const char *starred = strcasestr(flags, "\\Flagged");
            message->is_starred = starred != NULL &&
                (size_t)(starred - flags) < flags_length;
        }
    }
    char from_header[sizeof(message->from)] = {0};
    char subject_header[sizeof(message->subject)] = {0};
    copy_header_value(raw, header_length, "From", from_header, sizeof(from_header));
    copy_header_value(raw, header_length, "Subject", subject_header, sizeof(subject_header));
    decode_header_words(from_header, message->from, sizeof(message->from));
    decode_header_words(subject_header, message->subject, sizeof(message->subject));
    message->category = network_classify_message_category(raw, header_length,
        message->from, message->subject, gmail_extensions);
    copy_header_value(raw, header_length, "Date", message->date, sizeof(message->date));
    copy_header_value(raw, header_length, "Message-ID", message->message_id, sizeof(message->message_id));
    const char *body = separator == NULL ? "" : separator + separator_size;
    size_t body_length = strlen(body);
    if (body_length > 0 && network_extract_text_body(raw, strlen(raw),
            message->body, sizeof(message->body)) == 0)
        (void)snprintf(message->body, sizeof(message->body), "(Mensagem sem parte de texto legível.)");
}

int network_parse_imap_fetch_flags(const char *line, unsigned long *uid,
                                   int *is_read, int *is_starred)
{
    if (line == NULL || uid == NULL || is_read == NULL || is_starred == NULL) return -1;
    size_t length = strlen(line);
    const char *uid_text = strcasestr(line, "UID ");
    const char *flags = strcasestr(line, "FLAGS (");
    if (uid_text == NULL || flags == NULL || uid_text >= line + length || flags >= line + length)
        return 0;
    uid_text += 4;
    char *uid_end = NULL;
    errno = 0;
    unsigned long parsed_uid = strtoul(uid_text, &uid_end, 10);
    const char *flags_end = strchr(flags, ')');
    if (uid_end == uid_text || parsed_uid == 0 || errno == ERANGE || flags_end == NULL ||
        uid_end > line + length || flags_end >= line + length) return 0;
    int seen_exact = 0, starred_exact = 0;
    const char *cursor = flags + strlen("FLAGS (");
    while (cursor < flags_end) {
        while (cursor < flags_end && (*cursor == ' ' || *cursor == '\t')) cursor++;
        const char *token_end = cursor;
        while (token_end < flags_end && *token_end != ' ' && *token_end != '\t') token_end++;
        size_t token_length = (size_t)(token_end - cursor);
        if (token_length == strlen("\\Seen") && strncasecmp(cursor, "\\Seen", token_length) == 0)
            seen_exact = 1;
        if (token_length == strlen("\\Flagged") && strncasecmp(cursor, "\\Flagged", token_length) == 0)
            starred_exact = 1;
        cursor = token_end;
    }
    *uid = parsed_uid;
    *is_read = seen_exact;
    *is_starred = starred_exact;
    return 1;
}

size_t network_extract_text_body(const char *raw, size_t raw_length,
                                 char *output, size_t capacity)
{
    const char *separator;
    size_t separator_size = 4;
    size_t header_length;
    const char *body;
    size_t body_length;
    if (output == NULL || capacity == 0) return 0;
    output[0] = '\0';
    if (raw == NULL || raw_length > (size_t)G_MAXSSIZE) return 0;
    separator = find_mime_bytes(raw, raw_length, "\r\n\r\n", 4);
    if (separator == NULL) {
        separator = find_mime_bytes(raw, raw_length, "\n\n", 2);
        separator_size = 2;
    }
    if (separator == NULL) return 0;
    header_length = (size_t)(separator - raw);
    body = separator + separator_size;
    body_length = raw_length - header_length - separator_size;
    const char *first_line_end = memchr(raw, '\n', raw_length);
    if (first_line_end != NULL && first_line_end - raw < 256 &&
        find_mime_bytes(raw, (size_t)(first_line_end - raw), " FETCH ", 7) != NULL &&
        memchr(raw, '{', (size_t)(first_line_end - raw)) != NULL &&
        body_length >= 3 && body[body_length - 3] == ')' &&
        body[body_length - 2] == '\r' && body[body_length - 1] == '\n')
        body_length -= 3;
    if (body_length == 0) return 0;
    if (!extract_mime_part(raw, header_length, body, body_length,
            output, capacity, 0, 0) &&
        !extract_mime_part(raw, header_length, body, body_length,
            output, capacity, 0, 1)) return 0;
    return strlen(output);
}

static int mime_parameter_value(const char *header, const char *wanted,
                                char *value, size_t capacity)
{
    const char *cursor = header;
    if (header == NULL || wanted == NULL || value == NULL || capacity == 0) return 0;
    value[0] = '\0';
    while ((cursor = strchr(cursor, ';')) != NULL) {
        const char *key = ++cursor;
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        key = cursor;
        while (*cursor && *cursor != '=' && *cursor != ';' && *cursor != '\r' && *cursor != '\n') cursor++;
        const char *key_end = cursor;
        while (key_end > key && (key_end[-1] == ' ' || key_end[-1] == '\t')) key_end--;
        if (*cursor != '=') continue;
        cursor++;
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        size_t key_length = (size_t)(key_end - key);
        int matches = strlen(wanted) == key_length && strncasecmp(key, wanted, key_length) == 0;
        char quote = (*cursor == '"' || *cursor == '\'') ? *cursor++ : '\0';
        size_t used = 0;
        while (*cursor && (quote ? *cursor != quote : *cursor != ';' && *cursor != '\r' && *cursor != '\n')) {
            if (quote && *cursor == '\\' && cursor[1] != '\0') cursor++;
            if (matches) {
                if (used + 1 >= capacity) return -1;
                value[used++] = *cursor;
            }
            cursor++;
        }
        if (matches) {
            while (used > 0 && (value[used - 1] == ' ' || value[used - 1] == '\t')) used--;
            value[used] = '\0';
            return used > 0 ? 1 : 0;
        }
        if (*cursor == ';') continue;
        if (*cursor == '\0') break;
    }
    return 0;
}

static int decode_rfc2231_value(const char *encoded, char *output, size_t capacity)
{
    const char *first_quote = strchr(encoded, '\'');
    const char *second_quote = first_quote ? strchr(first_quote + 1, '\'') : NULL;
    if (!first_quote || !second_quote || first_quote == encoded) return -1;
    size_t charset_length = (size_t)(first_quote - encoded);
    if (!((charset_length == 5 && strncasecmp(encoded, "UTF-8", 5) == 0) ||
          (charset_length == 8 && strncasecmp(encoded, "US-ASCII", 8) == 0) ||
          (charset_length == 10 && strncasecmp(encoded, "ISO-8859-1", 10) == 0))) return -1;
    char charset[32];
    const char *cursor = second_quote + 1;
    size_t used = 0;
    gchar *utf8 = NULL;
    gsize bytes_read = 0, bytes_written = 0;
    GError *conversion_error = NULL;
    memcpy(charset, encoded, charset_length);
    charset[charset_length] = '\0';
    char decoded[512];
    while (*cursor) {
        unsigned char byte = (unsigned char)*cursor++;
        if (byte == '%') {
            int high, low;
            if (cursor[0] == '\0' || cursor[1] == '\0' ||
                !g_ascii_isxdigit(cursor[0]) || !g_ascii_isxdigit(cursor[1])) return -1;
            high = g_ascii_xdigit_value(cursor[0]);
            low = g_ascii_xdigit_value(cursor[1]);
            byte = (unsigned char)((high << 4) | low);
            cursor += 2;
        }
        if (byte == '\0' || used + 1 >= sizeof(decoded)) return -1;
        decoded[used++] = (char)byte;
    }
    if (used == 0) return -1;
    decoded[used] = '\0';
    utf8 = g_convert(decoded, (gssize)used, "UTF-8", charset,
                     &bytes_read, &bytes_written, &conversion_error);
    if (conversion_error != NULL) g_error_free(conversion_error);
    if (utf8 == NULL || bytes_read != used || bytes_written >= capacity) {
        g_free(utf8);
        return -1;
    }
    memcpy(output, utf8, bytes_written);
    output[bytes_written] = '\0';
    g_free(utf8);
    return 0;
}

static int decode_rfc2231_segments(const char *header, const char *base_name,
                                   char *output, size_t capacity)
{
    char joined[512] = {0};
    char key[64], part[512];
    size_t used = 0;
    unsigned segments = 0;
    if (header == NULL || base_name == NULL) return 0;
    for (unsigned index = 0; index < 16; ++index) {
        int key_length = snprintf(key, sizeof(key), "%s*%u*", base_name, index);
        if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
        int result = mime_parameter_value(header, key, part, sizeof(part));
        if (result != 1) {
            if (index == 0) return 0;
            key_length = snprintf(key, sizeof(key), "%s*%u", base_name, index);
            if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
            if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
            for (unsigned later = index + 1; later < 16; ++later) {
                key_length = snprintf(key, sizeof(key), "%s*%u*", base_name, later);
                if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
                if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
            }
            break;
        }
        size_t part_length = strlen(part);
        if (part_length >= sizeof(joined) - used) return -1;
        memcpy(joined + used, part, part_length);
        used += part_length;
        joined[used] = '\0';
        segments++;
    }
    if (segments == 0) return 0;
    int key_length = snprintf(key, sizeof(key), "%s*16*", base_name);
    if (key_length < 0 || (size_t)key_length >= sizeof(key)) return -1;
    if (mime_parameter_value(header, key, part, sizeof(part)) == 1) return -1;
    return decode_rfc2231_value(joined, output, capacity) == 0 ? 1 : -1;
}

int network_decode_mime_filename(const char *content_disposition,
                                 const char *content_type,
                                 char *output, size_t capacity)
{
    char value[512];
    int result;
    if (output == NULL || capacity == 0) return -1;
    output[0] = '\0';
    result = mime_parameter_value(content_disposition, "filename*", value, sizeof(value));
    if (result == 1 && decode_rfc2231_value(value, output, capacity) == 0) return 1;
    result = decode_rfc2231_segments(content_disposition, "filename", output, capacity);
    if (result == 1) return 1;
    result = mime_parameter_value(content_disposition, "filename", value, sizeof(value));
    if (result == 1) goto plain_value;
    result = mime_parameter_value(content_type, "name*", value, sizeof(value));
    if (result == 1 && decode_rfc2231_value(value, output, capacity) == 0) return 1;
    result = decode_rfc2231_segments(content_type, "name", output, capacity);
    if (result == 1) return 1;
    result = mime_parameter_value(content_type, "name", value, sizeof(value));
    if (result != 1) return 0;
plain_value:
    if (strlen(value) >= capacity) return -1;
    (void)snprintf(output, capacity, "%s", value);
    return 1;
}

static int write_attachment_file(const char *directory, unsigned long uid, const char *name,
                                 const char *encoding, const char *payload, size_t payload_length,
                                 char filenames[][256], size_t capacity, size_t *count)
{
    char safe_name[256] = {0};
    char path[PATH_MAX];
    char *decoded;
    size_t decoded_size;
    const char *base = name;
    for (const char *p = name; *p; ++p) if (*p == '/' || *p == '\\') base = p + 1;
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)base; *p && used + 1 < sizeof(safe_name); ++p) {
        if (isalnum(*p) || *p == '.' || *p == '_' || *p == '-') safe_name[used++] = (char)*p;
        else safe_name[used++] = '_';
    }
    safe_name[used] = '\0';
    if (used == 0 || strcmp(safe_name, ".") == 0 || strcmp(safe_name, "..") == 0 ||
        *count >= capacity) return -1;
    if (payload_length > 14U * 1024U * 1024U) return -1;
    decoded = malloc(payload_length + 1U);
    if (decoded == NULL) return -1;
    decoded_size = decode_transfer(encoding, payload, payload_length, decoded, payload_length + 1U);
    if (decoded_size == SIZE_MAX || decoded_size > 10U * 1024U * 1024U) { free(decoded); return -1; }
    int n = snprintf(path, sizeof(path), "%s/%lu-%zu-%s", directory, uid, *count + 1, safe_name);
    if (n < 0 || (size_t)n >= sizeof(path)) { free(decoded); return -1; }
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (descriptor < 0) { free(decoded); return -1; }
    size_t offset = 0;
    while (offset < decoded_size) {
        ssize_t written = write(descriptor, decoded + offset, decoded_size - offset);
        if (written > 0) offset += (size_t)written;
        else if (written < 0 && errno == EINTR) continue;
        else { close(descriptor); unlink(path); free(decoded); return -1; }
    }
    free(decoded);
    if (close(descriptor) != 0) { unlink(path); return -1; }
    (void)snprintf(filenames[*count], sizeof(filenames[*count]), "%s", safe_name);
    (*count)++;
    return 0;
}

static void remove_saved_attachments(const char *directory, unsigned long uid,
                                    char filenames[][256], size_t *count)
{
    if (filenames == NULL || count == NULL) return;
    for (size_t i = 0; i < *count; ++i) {
        char path[PATH_MAX];
        int n = snprintf(path, sizeof(path), "%s/%lu-%zu-%s",
            directory, uid, i + 1, filenames[i]);
        if (n >= 0 && (size_t)n < sizeof(path)) (void)unlink(path);
        filenames[i][0] = '\0';
    }
    *count = 0;
}

static int save_mime_attachments(const char *headers, size_t header_length,
                                 const char *payload, size_t payload_length,
                                 const char *directory, unsigned long uid,
                                 char filenames[][256], size_t capacity, size_t *count,
                                 unsigned depth)
{
    char content_type[512] = {0}, disposition[512] = {0}, encoding[64] = {0};
    copy_header_value(headers, header_length, "Content-Type", content_type, sizeof(content_type));
    copy_header_value(headers, header_length, "Content-Disposition", disposition, sizeof(disposition));
    copy_header_value(headers, header_length, "Content-Transfer-Encoding", encoding, sizeof(encoding));
    if (depth < 8 && strcasestr(content_type, "multipart/") != NULL) {
        char *boundary = strcasestr(content_type, "boundary=");
        if (boundary == NULL) return 0;
        boundary += 9;
        char delimiter[256];
        size_t boundary_length = 0;
        if (*boundary == '"') {
            boundary++;
            while (boundary[boundary_length] && boundary[boundary_length] != '"' && boundary_length + 3 < sizeof(delimiter)) boundary_length++;
        } else {
            while (boundary[boundary_length] && boundary[boundary_length] != ';' && boundary[boundary_length] != ' ' && boundary_length + 3 < sizeof(delimiter)) boundary_length++;
        }
        if (boundary_length == 0) return 0;
        delimiter[0] = '-'; delimiter[1] = '-';
        memcpy(delimiter + 2, boundary, boundary_length);
        delimiter[boundary_length + 2] = '\0';
        size_t delimiter_length = boundary_length + 2;
        const char *part = payload;
        const char *payload_end = payload + payload_length;
        while (part < payload_end && *count < capacity) {
            const char *start = find_mime_boundary(part,
                (size_t)(payload_end - part), delimiter, delimiter_length);
            if (start == NULL) break;
            start += delimiter_length;
            size_t remaining = (size_t)(payload_end - start);
            if (remaining >= 2 && start[0] == '-' && start[1] == '-') break;
            if (remaining >= 2 && start[0] == '\r' && start[1] == '\n') start += 2;
            else if (remaining >= 1 && start[0] == '\n') start++;
            const char *next = find_mime_boundary(start,
                (size_t)(payload_end - start), delimiter, delimiter_length);
            if (next == NULL) break;
            const char *split = find_mime_bytes(start, (size_t)(next - start),
                "\r\n\r\n", 4);
            size_t separator_size = 4;
            if (split == NULL) {
                split = find_mime_bytes(start, (size_t)(next - start), "\n\n", 2);
                separator_size = 2;
            }
            if (split != NULL) {
                const char *part_body = split + separator_size;
                size_t part_headers = (size_t)(split - start);
                size_t part_body_size = (size_t)(next - part_body);
                /* The CRLF immediately before a boundary frames the MIME part; keep
                 * any earlier CR/LF bytes because they may belong to a binary file. */
                if (part_body_size >= 2 && part_body[part_body_size - 2] == '\r' &&
                    part_body[part_body_size - 1] == '\n') part_body_size -= 2;
                else if (part_body_size >= 1 && part_body[part_body_size - 1] == '\n') part_body_size--;
                if (save_mime_attachments(start, part_headers, part_body, part_body_size,
                        directory, uid, filenames, capacity, count, depth + 1) != 0)
                    return -1;
            }
            part = next;
        }
        return 0;
    }
    char filename[256] = {0};
    if (network_decode_mime_filename(disposition, content_type, filename, sizeof(filename)) != 1)
        return 0;
    char decoded_filename[sizeof(filename)] = {0};
    decode_header_words(filename, decoded_filename, sizeof(decoded_filename));
    if (write_attachment_file(directory, uid, decoded_filename, encoding, payload, payload_length,
            filenames, capacity, count) != 0) return -1;
    return 0;
}

int network_imap_download_attachments(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char filenames[][256], size_t capacity,
                                size_t *count, char *error, size_t error_size)
{
    return network_imap_download_attachments_cancelable(account, username, secret, oauth2, mailbox, uid, directory, filenames, capacity, count, error, error_size, NULL);
}

int network_imap_download_attachments_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char filenames[][256], size_t capacity,
                                size_t *count, char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    MailBuffer response = {.limit = 14U * 1024U * 1024U};
    char url[512], command[128];
    struct stat directory_info;
    if (count) *count = 0;
    if (error && error_size) error[0] = '\0';
    if (!account || !mailbox || !directory || !filenames || !capacity || !count || !uid ||
        stat(directory, &directory_info) != 0 || !S_ISDIR(directory_info.st_mode)) {
        if (error && error_size) (void)snprintf(error, error_size, "Pasta de destino inválida.");
        return -1;
    }
    if (!network_initialize()) return -1;
    curl = curl_easy_init();
    if (!curl) { return -1; }
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto attachment_fail;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
            url, sizeof(url), error, error_size) != 0) goto attachment_fail;
    (void)snprintf(command, sizeof(command), "UID FETCH %lu BODY.PEEK[]", uid);
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_perform(curl) != CURLE_OK || response.failed || !response.data) goto attachment_fail;
    char *literal = strstr(response.data, "BODY[] {");
    if (literal == NULL) literal = strstr(response.data, "BODY.PEEK[] {");
    if (literal == NULL) goto no_attachments;
    char *literal_start = strchr(literal, '{');
    char *literal_end = literal_start ? strchr(literal_start, '}') : NULL;
    if (!literal_end || literal_end + 2 >= response.data + response.length ||
        literal_end[1] != '\r' || literal_end[2] != '\n') goto attachment_fail;
    errno = 0;
    char *length_end = NULL;
    unsigned long raw_length = strtoul(literal_start + 1, &length_end, 10);
    if (errno == ERANGE || length_end != literal_end || raw_length > response.length) goto attachment_fail;
    const char *raw = literal_end + 3;
    if ((size_t)(response.data + response.length - raw) < raw_length) goto attachment_fail;
    const char *separator = memmem(raw, raw_length, "\r\n\r\n", 4);
    size_t separator_size = 4;
    if (!separator) { separator = memmem(raw, raw_length, "\n\n", 2); separator_size = 2; }
    if (!separator || (size_t)(separator - raw) + separator_size > raw_length) goto attachment_fail;
    if (save_mime_attachments(raw, (size_t)(separator - raw), separator + separator_size,
            raw_length - (size_t)(separator + separator_size - raw), directory, uid,
            filenames, capacity, count, 0) != 0 ||
        operation_cancelled(cancel_requested, error, error_size)) {
        remove_saved_attachments(directory, uid, filenames, count);
        goto attachment_fail;
    }
    if (*count == 0) goto no_attachments;
    free(response.data);
    curl_easy_cleanup(curl);
    return 0;
no_attachments:
    if (error && error_size) (void)snprintf(error, error_size, "Esta mensagem não contém anexos para baixar.");
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
attachment_fail:
    if (error && error_size && !error[0]) (void)snprintf(error, error_size, "Não foi possível baixar os anexos da mensagem.");
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
}

int network_imap_export_message_eml(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char *filename, size_t filename_size,
                                char *error, size_t error_size)
{
    return network_imap_export_message_eml_cancelable(account, username, secret, oauth2, mailbox, uid, directory, filename, filename_size, error, error_size, NULL);
}

int network_imap_export_message_eml_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char *filename, size_t filename_size,
                                char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    MailBuffer response = {.limit = 14U * 1024U * 1024U};
    char url[512], command[128], path[PATH_MAX];
    struct stat info;
    if (filename != NULL && filename_size > 0) filename[0] = '\0';
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || mailbox == NULL || directory == NULL || uid == 0 ||
        filename == NULL || filename_size == 0 || stat(directory, &info) != 0 || !S_ISDIR(info.st_mode)) {
        if (error && error_size) (void)snprintf(error, error_size, "Pasta de destino inválida.");
        return -1;
    }
    if (!network_initialize() || (curl = curl_easy_init()) == NULL) {
        if (error && error_size) (void)snprintf(error, error_size,
            "Não foi possível iniciar a conexão IMAP para exportar a mensagem.");
        return -1;
    }
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto eml_fail;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
            url, sizeof(url), error, error_size) != 0) goto eml_fail;
    (void)snprintf(command, sizeof(command), "UID FETCH %lu BODY.PEEK[]", uid);
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_perform(curl) != CURLE_OK || response.failed || response.data == NULL) goto eml_fail;
    char *literal = strstr(response.data, "BODY[] {");
    if (literal == NULL) literal = strstr(response.data, "BODY.PEEK[] {");
    char *literal_start = literal ? strchr(literal, '{') : NULL;
    char *literal_end = literal_start ? strchr(literal_start, '}') : NULL;
    if (literal_end == NULL || literal_end + 2 >= response.data + response.length ||
        literal_end[1] != '\r' || literal_end[2] != '\n') goto eml_fail;
    errno = 0;
    char *length_end = NULL;
    unsigned long raw_length = strtoul(literal_start + 1, &length_end, 10);
    if (errno == ERANGE || length_end != literal_end || raw_length > 14U * 1024U * 1024U) goto eml_fail;
    const char *raw = literal_end + 3;
    if ((size_t)(response.data + response.length - raw) < raw_length) goto eml_fail;
    char leaf[64];
    (void)snprintf(leaf, sizeof(leaf), "mailcli-%lu.eml", uid);
    int n = snprintf(path, sizeof(path), "%s/%s", directory, leaf);
    if (n < 0 || (size_t)n >= sizeof(path) || strlen(leaf) >= filename_size) goto eml_fail;
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
        S_IRUSR | S_IWUSR);
    if (descriptor < 0) {
        if (error && error_size) (void)snprintf(error, error_size, "Não foi possível criar o arquivo .eml.");
        goto eml_fail;
    }
    size_t written = 0;
    while (written < raw_length) {
        if (operation_cancelled(cancel_requested, error, error_size)) {
            (void)close(descriptor); (void)unlink(path); goto eml_fail;
        }
        ssize_t amount = write(descriptor, raw + written, (size_t)raw_length - written);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) { (void)close(descriptor); (void)unlink(path); goto eml_fail; }
        written += (size_t)amount;
    }
    if (close(descriptor) != 0) { (void)unlink(path); goto eml_fail; }
    (void)snprintf(filename, filename_size, "%s", leaf);
    free(response.data);
    curl_easy_cleanup(curl);
    return 0;
eml_fail:
    if (error && error_size && error[0] == '\0')
        (void)snprintf(error, error_size, "Não foi possível exportar a mensagem como .eml.");
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
}

/* A successful tagged command without a valid SEARCH line is not an empty
 * mailbox. Reject malformed UID lists instead of publishing a truncated set. */
static int parse_imap_search_uids(const MailBuffer *response, unsigned long *uids,
                                  size_t capacity, size_t *count)
{
    *count = 0;
    const char *search = response->data ? strstr(response->data, "* SEARCH") : NULL;
    if (search == NULL || (search != response->data && search[-1] != '\n')) return -1;
    const char *line_end = strchr(search, '\n');
    if (line_end == NULL) return -1;
    if (line_end > search && line_end[-1] == '\r') line_end--;
    search += 8;
    if (search < line_end && *search != ' ' && *search != '\t') return -1;
    while (search < line_end) {
        while (search < line_end && (*search == ' ' || *search == '\t')) search++;
        if (search == line_end) break;
        if (!isdigit((unsigned char)*search)) return -1;
        char *end = NULL;
        errno = 0;
        unsigned long uid = strtoul(search, &end, 10);
        if (end == search || end > line_end || uid == 0 || errno == ERANGE || uid > UINT32_MAX)
            return -1;
        if (end < line_end && *end != ' ' && *end != '\t') return -1;
        if (*count == capacity) {
            memmove(uids, uids + 1, (capacity - 1) * sizeof(*uids));
            (*count)--;
        }
        uids[(*count)++] = uid;
        search = end;
    }
    return 0;
}

int network_imap_fetch_mailbox_cached_cancelable(const Account *account, const char *username,
                              const char *secret,
                              int oauth2, const char *mailbox, const MailMessage *cached_messages,
                              size_t cached_count, unsigned long cached_uidvalidity,
                              MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size,
                              atomic_bool *cancel_requested)
{
    unsigned long uids[MAILCLI_INBOX_LIMIT];
    int uid_categories[MAILCLI_INBOX_LIMIT];
    size_t uid_count = 0;
    CURL *curl = NULL;
    CURLM *multi = NULL;
    CURL *fetch_handles[MAILCLI_INBOX_LIMIT] = {0};
    MailBuffer fetch_responses[MAILCLI_INBOX_LIMIT] = {{0}};
    CURLcode fetch_results[MAILCLI_INBOX_LIMIT] = {0};
    char fetch_errors[MAILCLI_INBOX_LIMIT][CURL_ERROR_SIZE] = {{0}};
    int fetch_done[MAILCLI_INBOX_LIMIT] = {0};
    int fetch_cached[MAILCLI_INBOX_LIMIT] = {0};
    unsigned char cached_read[MAILCLI_INBOX_LIMIT] = {0};
    unsigned char cached_starred[MAILCLI_INBOX_LIMIT] = {0};
    unsigned char cached_flags_valid[MAILCLI_INBOX_LIMIT] = {0};
    unsigned char cached_flags_requested[MAILCLI_INBOX_LIMIT] = {0};
    size_t task_buffer_used = 0;
    MailBuffer response = {0};
    char url[512];
    CURLcode result;
    int failure_status = MAIL_SYNC_ERROR;
    if (message_count) *message_count = 0;
    if (uidvalidity) *uidvalidity = 0;
    if (error && error_size) error[0] = '\0';
    if (account == NULL || messages == NULL || message_count == NULL || uidvalidity == NULL || capacity == 0) return -1;
    if (cancel_requested != NULL && atomic_load(cancel_requested)) {
        if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
        return -1;
    }
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    for (size_t i = 0; i < MAILCLI_INBOX_LIMIT; ++i) uid_categories[i] = MAIL_CATEGORY_UNKNOWN;
    if (cached_count > MAILCLI_INBOX_LIMIT) cached_count = MAILCLI_INBOX_LIMIT;
    if (!network_initialize()) {
        if (error && error_size) (void)snprintf(error, error_size, "Não foi possível iniciar libcurl.");
        return -1;
    }
    curl = curl_easy_init();
    if (curl == NULL) { return -1; }
    if (configure_curl_cancellation(curl, cancel_requested) != 0) goto fail;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
                                url, sizeof(url), error, error_size) != 0) goto fail;
    (void)curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 7L);
    (void)curl_easy_setopt(curl, CURLOPT_TIMEOUT, 18L);
    int root_length = snprintf(url, sizeof(url), "%s://%s:%d/",
        account->imap_security == MAIL_SECURITY_IMPLICIT_TLS ? "imaps" : "imap",
        account->imap_host, account->imap_port);
    if (root_length < 0 || (size_t)root_length >= sizeof(url)) goto fail;
    (void)curl_easy_setopt(curl, CURLOPT_URL, url);
    char status_command[512];
    if (strchr(mailbox, '"') != NULL || strchr(mailbox, '\\') != NULL ||
        snprintf(status_command, sizeof(status_command), "STATUS \"%s\" (UIDVALIDITY)", mailbox) >= (int)sizeof(status_command)) {
        if (error && error_size) (void)snprintf(error, error_size, "Nome de pasta IMAP não aceito.");
        goto fail;
    }
    (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, status_command);
    (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    result = curl_easy_perform(curl);
    if (cancel_requested != NULL && atomic_load(cancel_requested)) {
        if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
        goto fail;
    }
    if (result != CURLE_OK || response.failed || response.data == NULL) {
        if (error && error_size) (void)snprintf(error, error_size, "IMAP STATUS: %s", curl_easy_strerror(result));
        goto fail;
    }
    char *validity = strcasestr(response.data, "UIDVALIDITY ");
    if (validity == NULL) {
        if (error && error_size) (void)snprintf(error, error_size, "O servidor não retornou UIDVALIDITY para a pasta.");
        goto fail;
    }
    validity += strlen("UIDVALIDITY ");
    char *validity_end = NULL;
    errno = 0;
    unsigned long parsed_validity = strtoul(validity, &validity_end, 10);
    if (validity_end == validity || parsed_validity == 0 || errno == ERANGE ||
        parsed_validity > UINT32_MAX) {
        if (error && error_size) (void)snprintf(error, error_size, "UIDVALIDITY IMAP inválido.");
        goto fail;
    }
    *uidvalidity = parsed_validity;
    free(response.data);
    response = (MailBuffer){0};
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
            url, sizeof(url), error, error_size) != 0) goto fail;
    if (account->provider == MAIL_PROVIDER_GMAIL && strcasecmp(mailbox, "INBOX") == 0 &&
        capacity >= 6 * 50) {
        static const char *const queries[] = {
            "category:primary", "category:social", "category:promotions",
            "category:updates", "category:forums", "category:purchases"
        };
        int gmail_search_supported = 1;
        for (size_t category = 0; category < sizeof(queries) / sizeof(queries[0]); ++category) {
            char search_command[128];
            unsigned long category_uids[50];
            size_t category_count = 0;
            (void)snprintf(search_command, sizeof(search_command),
                "UID SEARCH X-GM-RAW \"%s\"", queries[category]);
            (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, search_command);
            (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            result = curl_easy_perform(curl);
            if (cancel_requested != NULL && atomic_load(cancel_requested)) {
                if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
                goto fail;
            }
            if (result != CURLE_OK || response.failed) goto fail;
            if (parse_imap_search_uids(&response, category_uids, 50, &category_count) != 0) {
                gmail_search_supported = 0;
                category_count = 0;
            }
            free(response.data);
            response = (MailBuffer){0};
            for (size_t i = 0; i < category_count; ++i) {
                int duplicate = 0;
                for (size_t j = 0; j < uid_count; ++j)
                    if (uids[j] == category_uids[i]) { duplicate = 1; break; }
                if (!duplicate && uid_count < capacity) {
                    uids[uid_count] = category_uids[i];
                    uid_categories[uid_count++] = (int)category;
                }
            }
        }
        if (!gmail_search_supported) uid_count = 0;
    }
    if (account->provider != MAIL_PROVIDER_GMAIL || uid_count == 0) {
        (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "UID SEARCH UNDELETED");
        (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        result = curl_easy_perform(curl);
        if (cancel_requested != NULL && atomic_load(cancel_requested)) {
            if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
            goto fail;
        }
        if (result != CURLE_OK) {
            if (error && error_size && !error[0]) (void)snprintf(error, error_size, "IMAP SEARCH: %s", curl_easy_strerror(result));
            goto fail;
        }
        if (response.failed) {
            if (error && error_size) (void)snprintf(error, error_size, "Resposta IMAP excedeu o limite permitido.");
            goto fail;
        }
        if (parse_imap_search_uids(&response, uids, capacity, &uid_count) != 0) {
            if (error && error_size) (void)snprintf(error, error_size,
                "IMAP SEARCH: resposta ausente ou lista UID inválida; cache anterior preservado.");
            goto fail;
        }
        for (size_t i = 0; i < uid_count; ++i) uid_categories[i] = MAIL_CATEGORY_UNKNOWN;
        free(response.data);
        response = (MailBuffer){0};
    }
    if (uid_count == 0) {
        curl_easy_cleanup(curl);
            return 0;
    }
    failure_status = MAIL_SYNC_INCOMPLETE;
    if (cached_messages != NULL && cached_uidvalidity == parsed_validity && cached_count > 0) {
        char uid_set[4096] = {0};
        size_t uid_set_length = 0;
        for (size_t i = 0; i < uid_count; ++i) {
            unsigned long uid = uids[i];
            for (size_t j = 0; j < cached_count; ++j) {
                if (cached_messages[j].uid == uid) {
                    cached_flags_requested[j] = 1;
                    break;
                }
            }
            int found = 0;
            for (size_t j = 0; j < cached_count; ++j)
                if (cached_messages[j].uid == uid) { found = 1; break; }
            if (!found) continue;
            int written = snprintf(uid_set + uid_set_length, sizeof(uid_set) - uid_set_length,
                "%s%lu", uid_set_length ? "," : "", uid);
            if (written < 0 || (size_t)written >= sizeof(uid_set) - uid_set_length) {
                if (error && error_size) (void)snprintf(error, error_size, "Lista UID excedeu o limite interno.");
                goto fail;
            }
            uid_set_length += (size_t)written;
        }
        if (uid_set_length > 0) {
            char flags_command[4200];
            int written = snprintf(flags_command, sizeof(flags_command),
                "UID FETCH %s (UID FLAGS)", uid_set);
            if (written < 0 || (size_t)written >= sizeof(flags_command) ||
                configure_mail_transfer(curl, account, username, secret, oauth2,
                    mailbox, url, sizeof(url), error, error_size) != 0 ||
                curl_easy_setopt(curl, CURLOPT_URL, url) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, flags_command) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK) goto fail;
            result = curl_easy_perform(curl);
            if (cancel_requested != NULL && atomic_load(cancel_requested)) {
                if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
                goto fail;
            }
            if (result != CURLE_OK || response.failed || response.data == NULL) {
                if (error && error_size) (void)snprintf(error, error_size,
                    "IMAP FETCH FLAGS: %s", response.failed ? "resposta excedeu o limite" : curl_easy_strerror(result));
                goto fail;
            }
            const char *line = response.data;
            while (*line != '\0') {
                const char *line_end = strchr(line, '\n');
                if (line_end == NULL) line_end = line + strlen(line);
                char line_buffer[512];
                size_t line_length = (size_t)(line_end - line);
                if (line_length < sizeof(line_buffer)) {
                    memcpy(line_buffer, line, line_length);
                    line_buffer[line_length] = '\0';
                    unsigned long uid = 0;
                    int is_read = 0, is_starred = 0;
                    if (network_parse_imap_fetch_flags(line_buffer, &uid, &is_read, &is_starred) == 1) {
                        for (size_t j = 0; j < cached_count; ++j) {
                            if (cached_messages[j].uid != uid) continue;
                            cached_read[j] = (unsigned char)is_read;
                            cached_starred[j] = (unsigned char)is_starred;
                            cached_flags_valid[j] = 1;
                            break;
                        }
                    }
                }
                line = *line_end ? line_end + 1 : line_end;
            }
            for (size_t j = 0; j < cached_count; ++j) {
                if (cached_flags_requested[j] && !cached_flags_valid[j]) {
                    if (error && error_size) (void)snprintf(error, error_size,
                        "Resposta IMAP FLAGS incompleta para UID %lu.", cached_messages[j].uid);
                    goto fail;
                }
            }
            free(response.data);
            response = (MailBuffer){0};
        }
    }
    multi = curl_multi_init();
    if (multi == NULL) goto fail;
    (void)curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS,
        (long)MAIL_IMAP_FETCH_BATCH_SIZE);
    (void)curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS,
        (long)MAIL_IMAP_FETCH_BATCH_SIZE);
    for (size_t batch_start = 0; batch_start < uid_count;
         batch_start += MAIL_IMAP_FETCH_BATCH_SIZE) {
      if (cancel_requested != NULL && atomic_load(cancel_requested)) {
          if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
          goto fail;
      }
      size_t batch_end = batch_start + MAIL_IMAP_FETCH_BATCH_SIZE;
      if (batch_end > uid_count) batch_end = uid_count;
      for (size_t index = batch_start; index < batch_end; index++) {
        char fetch_url[512];
        char fetch_command[128];
        unsigned long uid = uids[uid_count - index - 1];
        const MailMessage *cached = NULL;
        if (cached_messages != NULL && cached_uidvalidity == parsed_validity) {
            for (size_t old_index = 0; old_index < cached_count; ++old_index) {
                if (cached_messages[old_index].uid == uid &&
                    (account->provider != MAIL_PROVIDER_GMAIL || strcasecmp(mailbox, "INBOX") != 0 ||
                     cached_messages[old_index].category != MAIL_CATEGORY_UNKNOWN)) {
                    cached = &cached_messages[old_index];
                    break;
                }
            }
        }
        if (cached != NULL) {
            messages[index] = *cached;
            for (size_t old_index = 0; old_index < cached_count; ++old_index) {
                if (cached_messages[old_index].uid == uid && cached_flags_valid[old_index]) {
                    network_apply_remote_flags(&messages[index], 1,
                        cached_read[old_index], cached_starred[old_index]);
                    break;
                }
            }
            if (uid_categories[uid_count - index - 1] >= MAIL_CATEGORY_PRIMARY)
                messages[index].category = (MailCategory)uid_categories[uid_count - index - 1];
            fetch_done[index] = 1;
            fetch_cached[index] = 1;
            continue;
        }
        fetch_handles[index] = curl_easy_init();
        if (fetch_handles[index] == NULL) goto fail;
        if (configure_curl_cancellation(fetch_handles[index], cancel_requested) != 0)
            goto fail;
        fetch_responses[index].limit = MAIL_IMAP_RESPONSE_LIMIT;
        fetch_responses[index].budget_used = &task_buffer_used;
        fetch_responses[index].budget_limit = mail_fetch_buffer_budget();
        if (configure_mail_transfer(fetch_handles[index], account, username, secret,
                oauth2, mailbox, fetch_url, sizeof(fetch_url), error, error_size) != 0)
            goto fail;
        (void)curl_easy_setopt(fetch_handles[index], CURLOPT_CONNECTTIMEOUT, 7L);
        (void)curl_easy_setopt(fetch_handles[index], CURLOPT_TIMEOUT, 18L);
        (void)snprintf(fetch_command, sizeof(fetch_command),
            account->provider == MAIL_PROVIDER_GMAIL
                ? "UID FETCH %lu (FLAGS X-GM-LABELS BODY.PEEK[HEADER])"
                : "UID FETCH %lu (FLAGS BODY.PEEK[HEADER])", uid);
        if (curl_easy_setopt(fetch_handles[index], CURLOPT_URL, fetch_url) != CURLE_OK ||
            curl_easy_setopt(fetch_handles[index], CURLOPT_CUSTOMREQUEST, fetch_command) != CURLE_OK ||
            curl_easy_setopt(fetch_handles[index], CURLOPT_ERRORBUFFER, fetch_errors[index]) != CURLE_OK ||
            curl_easy_setopt(fetch_handles[index], CURLOPT_WRITEDATA, &fetch_responses[index]) != CURLE_OK ||
            curl_easy_setopt(fetch_handles[index], CURLOPT_PRIVATE, &fetch_responses[index]) != CURLE_OK ||
            curl_multi_add_handle(multi, fetch_handles[index]) != CURLM_OK)
            goto fail;
      }
      int running = 0;
      CURLMcode multi_result;
      size_t pending = 0;
      for (size_t index = batch_start; index < batch_end; ++index)
          if (fetch_handles[index] != NULL) pending++;
      if (pending > 0) {
        do {
            multi_result = curl_multi_perform(multi, &running);
            if (multi_result != CURLM_OK) goto fail;
            if (running > 0 && curl_multi_wait(multi, NULL, 0, 1000, NULL) != CURLM_OK)
                goto fail;
        } while (running > 0);
      }
      if (cancel_requested != NULL && atomic_load(cancel_requested)) {
          if (error && error_size) (void)snprintf(error, error_size, "Sincronização cancelada.");
          goto fail;
      }
      int remaining = 0;
      CURLMsg *message;
      while ((message = curl_multi_info_read(multi, &remaining)) != NULL) {
        if (message->msg != CURLMSG_DONE) continue;
        MailBuffer *completed = NULL;
        if (curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, &completed) != CURLE_OK)
            continue;
        for (size_t index = batch_start; index < batch_end; ++index) {
            if (completed == &fetch_responses[index]) {
                fetch_results[index] = message->data.result;
                fetch_done[index] = 1;
                break;
            }
        }
      }
      for (size_t index = batch_start; index < batch_end; index++) {
        unsigned long uid = uids[uid_count - index - 1];
        if (!network_imap_fetch_item_valid(fetch_done[index],
                fetch_results[index] == CURLE_OK, fetch_cached[index],
                fetch_responses[index].failed, fetch_responses[index].data != NULL)) {
            if (error && error_size)
                (void)snprintf(error, error_size,
                    "Sincronização incompleta: falha no cabeçalho UID %lu; cache anterior preservado.", uid);
            goto fail;
        } else {
          size_t output_index = *message_count;
          if (!fetch_cached[index]) {
            parse_message(uid, fetch_responses[index].data, &messages[output_index],
                account->provider == MAIL_PROVIDER_GMAIL);
            if (uid_categories[uid_count - index - 1] >= MAIL_CATEGORY_PRIMARY)
                messages[output_index].category = (MailCategory)uid_categories[uid_count - index - 1];
            free_mail_buffer(&fetch_responses[index]);
          } else messages[output_index] = messages[index];
          (*message_count)++;
        }
        if (fetch_handles[index] != NULL) {
            (void)curl_multi_remove_handle(multi, fetch_handles[index]);
            curl_easy_cleanup(fetch_handles[index]);
            fetch_handles[index] = NULL;
        }
      }
    }
    if (*message_count == 0 && uid_count > 0) goto fail;
    curl_multi_cleanup(multi);
    curl_easy_cleanup(curl);
    return 0;
fail:
    for (size_t index = 0; index < MAILCLI_INBOX_LIMIT; index++) {
        if (fetch_handles[index] != NULL) {
            if (multi != NULL) (void)curl_multi_remove_handle(multi, fetch_handles[index]);
            curl_easy_cleanup(fetch_handles[index]);
        }
        free_mail_buffer(&fetch_responses[index]);
    }
    if (multi != NULL) curl_multi_cleanup(multi);
    free(response.data);
    curl_easy_cleanup(curl);
    *message_count = 0;
    *uidvalidity = 0;
    if (error && error_size && error[0] == '\0')
        (void)snprintf(error, error_size, "Não foi possível concluir a sincronização IMAP; cache anterior preservado.");
    return failure_status;
}

int network_imap_fetch_mailbox_cached(const Account *account, const char *username,
                              const char *secret, int oauth2, const char *mailbox,
                              const MailMessage *cached_messages, size_t cached_count,
                              unsigned long cached_uidvalidity, MailMessage *messages,
                              size_t capacity, size_t *message_count,
                              unsigned long *uidvalidity, char *error, size_t error_size)
{
    return network_imap_fetch_mailbox_cached_cancelable(account, username, secret, oauth2,
        mailbox, cached_messages, cached_count, cached_uidvalidity, messages, capacity,
        message_count, uidvalidity, error, error_size, NULL);
}

int network_imap_fetch_message(const Account *account, const char *username, const char *secret,
                              int oauth2, const char *mailbox, unsigned long uid,
                              MailMessage *message, char *error, size_t error_size)
{
    CURL *curl = NULL;
    MailBuffer response = {0};
    char url[512];
    char command[128];
    CURLcode result;
    if (error && error_size) error[0] = '\0';
    if (!account || !mailbox || !message || uid == 0 || !network_initialize()) return -1;
    curl = curl_easy_init();
    if (!curl) return -1;
    if (configure_mail_transfer(curl, account, username, secret, oauth2,
            mailbox, url, sizeof(url), error, error_size) != 0) goto fail;
    (void)snprintf(command, sizeof(command), account->provider == MAIL_PROVIDER_GMAIL
        ? "UID FETCH %lu (FLAGS X-GM-LABELS BODY.PEEK[])"
        : "UID FETCH %lu (FLAGS BODY.PEEK[])", uid);
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK) goto fail;
    result = curl_easy_perform(curl);
    if (result != CURLE_OK || response.failed || response.data == NULL) {
        if (error && error_size)
            (void)snprintf(error, error_size, "%s", response.failed
                ? "A resposta da mensagem excedeu o limite permitido."
                : curl_easy_strerror(result));
        goto fail;
    }
    parse_message(uid, response.data, message, account->provider == MAIL_PROVIDER_GMAIL);
    free(response.data);
    curl_easy_cleanup(curl);
    return 0;
fail:
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
}

int network_imap_fetch_message_full(const Account *account, const char *username,
                                   const char *secret, int oauth2, const char *mailbox,
                                   unsigned long uid, MailMessage *message,
                                   char **body, size_t *body_length,
                                   char *error, size_t error_size)
{
    return network_imap_fetch_message_full_cancelable(account, username, secret, oauth2, mailbox, uid, message, body, body_length, error, error_size, NULL);
}

int network_imap_fetch_message_full_cancelable(const Account *account, const char *username,
                                   const char *secret, int oauth2, const char *mailbox,
                                   unsigned long uid, MailMessage *message,
                                   char **body, size_t *body_length,
                                   char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    MailBuffer response = {0};
    char url[512], command[128];
    CURLcode result;
    size_t output_capacity;
    if (body != NULL) *body = NULL;
    if (body_length != NULL) *body_length = 0;
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || mailbox == NULL || message == NULL || body == NULL ||
        body_length == NULL || uid == 0 || !network_initialize()) return -1;
    curl = curl_easy_init();
    if (curl == NULL) return -1;
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto full_fail;
    if (configure_mail_transfer(curl, account, username, secret, oauth2,
            mailbox, url, sizeof(url), error, error_size) != 0) goto full_fail;
    (void)snprintf(command, sizeof(command), account->provider == MAIL_PROVIDER_GMAIL
        ? "UID FETCH %lu (FLAGS X-GM-LABELS BODY.PEEK[])"
        : "UID FETCH %lu (FLAGS BODY.PEEK[])", uid);
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK) goto full_fail;
    result = curl_easy_perform(curl);
    if (result != CURLE_OK || response.failed || response.data == NULL) {
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "%s", response.failed
                ? "A resposta da mensagem excedeu o limite permitido."
                : curl_easy_strerror(result));
        goto full_fail;
    }
    parse_message(uid, response.data, message, account->provider == MAIL_PROVIDER_GMAIL);
    if (response.length > (SIZE_MAX - 1) / 4) goto full_fail;
    output_capacity = response.length * 4 + 1;
    *body = malloc(output_capacity);
    if (*body == NULL) goto full_fail;
    *body_length = network_extract_text_body(response.data, response.length,
                                              *body, output_capacity);
    if (*body_length == 0) {
        static const char fallback[] = "(Mensagem sem parte de texto legível.)";
        memcpy(*body, fallback, sizeof(fallback));
        *body_length = sizeof(fallback) - 1;
    }
    free(response.data);
    curl_easy_cleanup(curl);
    return 0;
full_fail:
    free(*body);
    *body = NULL;
    *body_length = 0;
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
}

int network_imap_search_mailbox(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, const char *query,
                               MailMessage *messages, size_t capacity, size_t *message_count,
                               char *error, size_t error_size)
{
    return network_imap_search_mailbox_cancelable(account, username, secret, oauth2, mailbox, query, messages, capacity, message_count, error, error_size, NULL);
}

int network_imap_search_mailbox_cancelable(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, const char *query,
                               MailMessage *messages, size_t capacity, size_t *message_count,
                               char *error, size_t error_size, atomic_bool *cancel_requested)
{
    unsigned long uids[MAILCLI_INBOX_LIMIT];
    size_t uid_count = 0;
    CURL *search_curl = NULL;
    CURLM *multi = NULL;
    MailBuffer response = {0};
    MailBuffer fetched[MAIL_IMAP_FETCH_BATCH_SIZE] = {{0}};
    CURL *handles[MAIL_IMAP_FETCH_BATCH_SIZE] = {0};
    CURLcode results[MAIL_IMAP_FETCH_BATCH_SIZE] = {0};
    char fetch_errors[MAIL_IMAP_FETCH_BATCH_SIZE][CURL_ERROR_SIZE] = {{0}};
    char url[512], command[512];
    int result = -1;
    size_t task_buffer_used = 0;

    if (message_count != NULL) *message_count = 0;
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || mailbox == NULL || query == NULL || messages == NULL ||
        message_count == NULL || capacity == 0 || query[0] == '\0' ||
        strlen(query) > 128 || strpbrk(query, "\r\n") != NULL) {
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "Termo de busca remoto inválido.");
        return -1;
    }
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    for (const unsigned char *p = (const unsigned char *)query; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) {
            if (error != NULL && error_size > 0)
                (void)snprintf(error, error_size, "O termo contém caracteres de controle.");
            return -1;
        }
    }
    if (!network_initialize() || (search_curl = curl_easy_init()) == NULL) return -1;
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(search_curl, cancel_requested) != 0) goto search_cleanup;
    if (configure_mail_transfer(search_curl, account, username, secret, oauth2,
            mailbox, url, sizeof(url), error, error_size) != 0) goto search_cleanup;
    size_t used = (size_t)snprintf(command, sizeof(command), "UID SEARCH CHARSET UTF-8 TEXT \"");
    for (size_t i = 0; query[i] != '\0' && used + 3 < sizeof(command); ++i) {
        if (query[i] == '\\' || query[i] == '\"') command[used++] = '\\';
        command[used++] = query[i];
    }
    if (used + 2 >= sizeof(command)) {
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "Termo de busca muito longo para o servidor.");
        goto search_cleanup;
    }
    command[used++] = '\"';
    command[used] = '\0';
    if (curl_easy_setopt(search_curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(search_curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_perform(search_curl) != CURLE_OK || response.failed || response.data == NULL) {
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, "Não foi possível pesquisar no servidor IMAP.");
        goto search_cleanup;
    }
    if (parse_imap_search_uids(&response, uids, capacity, &uid_count) != 0) {
        if (error && error_size) (void)snprintf(error, error_size,
            "IMAP SEARCH: resposta ausente ou lista UID inválida.");
        goto search_cleanup;
    }
    free(response.data);
    response = (MailBuffer){0};
    if (uid_count == 0) { result = 0; goto search_cleanup; }
    multi = curl_multi_init();
    if (multi == NULL) goto search_cleanup;
    if (curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS,
            (long)MAIL_IMAP_FETCH_BATCH_SIZE) != CURLM_OK ||
        curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS,
            (long)MAIL_IMAP_FETCH_BATCH_SIZE) != CURLM_OK) goto search_cleanup;
    for (size_t batch_start = 0; batch_start < uid_count;
         batch_start += MAIL_IMAP_FETCH_BATCH_SIZE) {
        if (operation_cancelled(cancel_requested, error, error_size)) goto search_cleanup;
        size_t batch_count = uid_count - batch_start;
        if (batch_count > MAIL_IMAP_FETCH_BATCH_SIZE) batch_count = MAIL_IMAP_FETCH_BATCH_SIZE;
        for (size_t index = 0; index < batch_count; ++index) {
            size_t newest_index = uid_count - batch_start - index - 1;
            char fetch_url[512];
            results[index] = CURLE_FAILED_INIT; /* Missing completion is failure. */
            fetched[index].limit = MAIL_IMAP_RESPONSE_LIMIT;
            fetched[index].budget_used = &task_buffer_used;
            fetched[index].budget_limit = mail_fetch_buffer_budget();
            handles[index] = curl_easy_init();
            if (handles[index] == NULL || configure_curl_cancellation(handles[index], cancel_requested) != 0 || configure_mail_transfer(handles[index], account,
                    username, secret, oauth2, mailbox, fetch_url, sizeof(fetch_url),
                    error, error_size) != 0) goto search_cleanup;
            (void)curl_easy_setopt(handles[index], CURLOPT_CONNECTTIMEOUT, 7L);
            (void)curl_easy_setopt(handles[index], CURLOPT_TIMEOUT, 18L);
            (void)snprintf(command, sizeof(command), account->provider == MAIL_PROVIDER_GMAIL
                ? "UID FETCH %lu (FLAGS X-GM-LABELS BODY.PEEK[HEADER])"
                : "UID FETCH %lu (FLAGS BODY.PEEK[HEADER])", uids[newest_index]);
            if (curl_easy_setopt(handles[index], CURLOPT_URL, fetch_url) != CURLE_OK ||
                curl_easy_setopt(handles[index], CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
                curl_easy_setopt(handles[index], CURLOPT_ERRORBUFFER, fetch_errors[index]) != CURLE_OK ||
                curl_easy_setopt(handles[index], CURLOPT_WRITEDATA, &fetched[index]) != CURLE_OK ||
                curl_easy_setopt(handles[index], CURLOPT_PRIVATE, &fetched[index]) != CURLE_OK ||
                curl_multi_add_handle(multi, handles[index]) != CURLM_OK) goto search_cleanup;
        }
        int running = 0;
        do {
            if (curl_multi_perform(multi, &running) != CURLM_OK) goto search_cleanup;
            if (running > 0 && curl_multi_wait(multi, NULL, 0, 1000, NULL) != CURLM_OK)
                goto search_cleanup;
            if (operation_cancelled(cancel_requested, error, error_size)) goto search_cleanup;
        } while (running > 0);
        int remaining = 0;
        CURLMsg *completed;
        while ((completed = curl_multi_info_read(multi, &remaining)) != NULL) {
            if (completed->msg != CURLMSG_DONE) continue;
            MailBuffer *buffer = NULL;
            if (curl_easy_getinfo(completed->easy_handle, CURLINFO_PRIVATE, &buffer) != CURLE_OK)
                continue;
            for (size_t index = 0; index < batch_count; ++index)
                if (buffer == &fetched[index]) { results[index] = completed->data.result; break; }
        }
        for (size_t index = 0; index < batch_count; ++index) {
            size_t newest_index = uid_count - batch_start - index - 1;
            if (results[index] != CURLE_OK || fetched[index].failed || fetched[index].data == NULL) {
                if (error != NULL && error_size > 0)
                    (void)snprintf(error, error_size,
                        "Busca incompleta: falha no cabeçalho UID %lu; resultados descartados.",
                        uids[newest_index]);
                goto search_cleanup;
            }
            parse_message(uids[newest_index], fetched[index].data, &messages[*message_count],
                          account->provider == MAIL_PROVIDER_GMAIL);
            (*message_count)++;
            (void)curl_multi_remove_handle(multi, handles[index]);
            curl_easy_cleanup(handles[index]);
            handles[index] = NULL;
            free_mail_buffer(&fetched[index]);
        }
    }
    result = 0;
search_cleanup:
    free(response.data);
    for (size_t index = 0; index < MAIL_IMAP_FETCH_BATCH_SIZE; ++index) {
        if (handles[index] != NULL) {
            if (multi != NULL) (void)curl_multi_remove_handle(multi, handles[index]);
            curl_easy_cleanup(handles[index]);
        }
        free_mail_buffer(&fetched[index]);
    }
    if (multi != NULL) curl_multi_cleanup(multi);
    if (search_curl != NULL) curl_easy_cleanup(search_curl);
    if (result != 0) {
        *message_count = 0;
        if (error != NULL && error_size > 0 && error[0] == '\0')
            (void)snprintf(error, error_size, "Não foi possível concluir a busca IMAP; resultados descartados.");
    }
    return result;
}

int network_imap_fetch_recent(const Account *account, const char *username, const char *secret,
                              int oauth2, MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size)
{
    return network_imap_fetch_recent_cached(account, username, secret, oauth2,
        NULL, 0, 0, messages, capacity, message_count, uidvalidity, error, error_size);
}

int network_imap_fetch_recent_cached(const Account *account, const char *username, const char *secret,
                              int oauth2, const MailMessage *cached_messages,
                              size_t cached_count, unsigned long cached_uidvalidity,
                              MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size)
{
    return network_imap_fetch_mailbox_cached(account, username, secret, oauth2, "INBOX",
        cached_messages, cached_count, cached_uidvalidity, messages, capacity,
        message_count, uidvalidity, error, error_size);
}

int network_imap_list_mailboxes_cancelable(const Account *account, const char *username,
                                const char *secret, int oauth2, char mailboxes[][256],
                                size_t capacity, size_t *count, char *error,
                                size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    MailBuffer response = {0};
    char url[512];
    if (count) *count = 0;
    if (error && error_size) error[0] = '\0';
    if (!account || !mailboxes || capacity == 0 || !count) return -1;
    if (!network_initialize()) return -1;
    curl = curl_easy_init();
    if (!curl) { return -1; }
    if (configure_mail_transfer(curl, account, username, secret, oauth2, "INBOX",
            url, sizeof(url), error, error_size) != 0) goto list_fail;
    if (configure_curl_cancellation(curl, cancel_requested) != 0) goto list_fail;
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "LIST \"\" \"*\"") != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_perform(curl) != CURLE_OK || response.failed || !response.data) goto list_fail;
    char *line = response.data;
    while (*line && *count < capacity) {
        char *end = strchr(line, '\n');
        if (end) *end = '\0';
        char *first = strchr(line, '"');
        char *last = strrchr(line, '"');
        if (first && last && last > first) {
            first++;
            size_t n = (size_t)(last - first);
            if (n > 0 && n < sizeof(mailboxes[0])) {
                memcpy(mailboxes[*count], first, n);
                mailboxes[*count][n] = '\0';
                (*count)++;
            }
        }
        if (!end) break;
        line = end + 1;
    }
    free(response.data);
    curl_easy_cleanup(curl);
    return *count ? 0 : -1;
list_fail:
    if (error && error_size && !error[0]) (void)snprintf(error, error_size, "Não foi possível listar as pastas IMAP.");
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
}

int network_imap_list_mailboxes(const Account *account, const char *username, const char *secret,
                                int oauth2, char mailboxes[][256], size_t capacity, size_t *count,
                                char *error, size_t error_size)
{
    return network_imap_list_mailboxes_cancelable(account, username, secret, oauth2,
        mailboxes, capacity, count, error, error_size, NULL);
}

int network_imap_message_action_mailbox(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, unsigned long uid, MailMessageAction action,
                               char *error, size_t error_size)
{
    return network_imap_message_action_mailbox_cancelable(account, username, secret, oauth2, mailbox, uid, action, error, error_size, NULL);
}

int network_imap_message_action_mailbox_cancelable(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, unsigned long uid, MailMessageAction action,
                               char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = NULL;
    CURLcode result;
    char url[512], command[128], curl_error[CURL_ERROR_SIZE] = {0};
    const char *flags;
    const char *operation;
    if (error && error_size) error[0] = '\0';
    if (account == NULL || uid == 0) return -1;
    switch (action) {
    case MAIL_ACTION_MARK_READ: operation = "+FLAGS.SILENT"; flags = "\\Seen"; break;
    case MAIL_ACTION_MARK_UNREAD: operation = "-FLAGS.SILENT"; flags = "\\Seen"; break;
    case MAIL_ACTION_STAR: operation = "+FLAGS.SILENT"; flags = "\\Flagged"; break;
    case MAIL_ACTION_UNSTAR: operation = "-FLAGS.SILENT"; flags = "\\Flagged"; break;
    case MAIL_ACTION_DELETE: operation = "+FLAGS.SILENT"; flags = "\\Deleted"; break;
    case MAIL_ACTION_ARCHIVE: operation = "-FLAGS.SILENT"; flags = "\\Inbox"; break;
    default: return -1;
    }
    if (!network_initialize()) {
        if (error && error_size) (void)snprintf(error, error_size, "Não foi possível iniciar libcurl.");
        return -1;
    }
    curl = curl_easy_init();
    if (curl == NULL) { return -1; }
    if (operation_cancelled(cancel_requested, error, error_size) ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto fail_action;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
            url, sizeof(url), error, error_size) != 0) goto fail_action;
    (void)snprintf(command, sizeof(command), "UID STORE %lu %s (%s)", uid, operation, flags);
    if (curl_easy_setopt(curl, CURLOPT_URL, url) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curl_error) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_response) != CURLE_OK) goto fail_action;
    result = curl_easy_perform(curl);
    if (result != CURLE_OK) {
        if (error && error_size)
            (void)snprintf(error, error_size, "%s", curl_error[0] ? curl_error : curl_easy_strerror(result));
        goto fail_action;
    }
    curl_easy_cleanup(curl);
    return 0;
fail_action:
    curl_easy_cleanup(curl);
    return -1;
}

typedef struct { const char *data; size_t length; size_t offset; } UploadBuffer;

static size_t read_upload(char *destination, size_t size, size_t count, void *context)
{
    UploadBuffer *upload = context;
    if (size != 0 && count > SIZE_MAX / size) return CURL_READFUNC_ABORT;
    size_t available = size * count;
    size_t remaining = upload->length - upload->offset;
    if (available > remaining) available = remaining;
    if (available) memcpy(destination, upload->data + upload->offset, available);
    upload->offset += available;
    return available;
}

/* Upload the exact MIME bytes already accepted by SMTP. No automatic retries:
 * a lost APPEND response may still mean the server stored the copy. */
static int append_sent_copy(const Account *account, const char *username,
                            const char *secret, int oauth2, const char *mailbox,
                            const char *message, size_t length,
                            atomic_bool *cancel_requested)
{
    CURL *curl = curl_easy_init();
    if (curl == NULL) return -1;
    char url[2048], error[256];
    MailBuffer response = {0};
    UploadBuffer upload = {message, length, 0};
    int result = -1;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, mailbox,
            url, sizeof(url), error, sizeof(error)) != 0 ||
        configure_curl_cancellation(curl, cancel_requested) != 0) goto done;
    if (curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_READFUNCTION, read_upload) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_READDATA, &upload) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)length) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L) != CURLE_OK) goto done;
    if (curl_easy_perform(curl) == CURLE_OK) result = 0;
done:
    curl_easy_cleanup(curl);
    free_mail_buffer(&response);
    return result;
}

static int valid_mailbox_address(const char *address)
{
    return provider_valid_email(address);
}

static int valid_message_id(const char *message_id)
{
    if (message_id == NULL || message_id[0] == '\0') return 1;
    size_t length = strlen(message_id);
    if (length < 5 || length >= 256 || message_id[0] != '<' || message_id[length - 1] != '>') return 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)message_id[i];
        if (!isalnum(ch) && !strchr("<>@._+-!%~", (int)ch)) return 0;
    }
    return strchr(message_id, '@') != NULL;
}

static int load_attachment(const char *path, unsigned char **data, size_t *length,
                           char filename[256], char *error, size_t error_size)
{
    FILE *file;
    long file_size;
    const char *base;
    if (path == NULL || path[0] == '\0') { *data = NULL; *length = 0; filename[0] = '\0'; return 0; }
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0 || (file_size = ftell(file)) <= 0 ||
        file_size > 10L * 1024L * 1024L || fseek(file, 0, SEEK_SET) != 0) {
        if (file) fclose(file);
        if (error && error_size) (void)snprintf(error, error_size,
            "Não foi possível abrir o anexo ou ele ultrapassa 10 MiB.");
        return -1;
    }
    *data = malloc((size_t)file_size);
    if (*data == NULL || fread(*data, 1, (size_t)file_size, file) != (size_t)file_size) {
        free(*data); *data = NULL; fclose(file);
        if (error && error_size) (void)snprintf(error, error_size, "Não foi possível ler o arquivo anexado.");
        return -1;
    }
    fclose(file);
    *length = (size_t)file_size;
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t used = 0;
    for (size_t i = 0; base[i] && used + 1 < 256; ++i) {
        unsigned char ch = (unsigned char)base[i];
        filename[used++] = (isalnum(ch) || strchr("._-", (int)ch)) ? (char)ch : '_';
    }
    filename[used] = '\0';
    if (used == 0) (void)snprintf(filename, 256, "anexo.bin");
    return 1;
}

static int append_message(char *message, size_t capacity, size_t *length,
                          const char *data, size_t amount)
{
    if (*length >= capacity || amount > capacity - *length - 1) return -1;
    memcpy(message + *length, data, amount);
    *length += amount;
    message[*length] = '\0';
    return 0;
}

static int append_base64(char *message, size_t capacity, size_t *message_length,
                         const unsigned char *data, size_t length)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t line_length = 0;
    for (size_t i = 0; i < length; i += 3) {
        unsigned a = data[i], b = i + 1 < length ? data[i + 1] : 0;
        unsigned c = i + 2 < length ? data[i + 2] : 0;
        char block[4] = {alphabet[a >> 2], alphabet[((a & 3U) << 4) | (b >> 4)],
            i + 1 < length ? alphabet[((b & 15U) << 2) | (c >> 6)] : '=',
            i + 2 < length ? alphabet[c & 63U] : '='};
        if (append_message(message, capacity, message_length, block, sizeof(block)) != 0) return -1;
        line_length += sizeof(block);
        if (line_length == 76) {
            if (append_message(message, capacity, message_length, "\r\n", 2) != 0) return -1;
            line_length = 0;
        }
    }
    if (line_length && append_message(message, capacity, message_length, "\r\n", 2) != 0) return -1;
    return 0;
}

int network_smtp_send_with_copy(const Account *account, const char *username, const char *secret,
                      int oauth2, const char *recipient, const char *subject,
                      const char *body, const char *in_reply_to,
                      const char *attachment_path,
                      char *error, size_t error_size,
                      atomic_bool *cancel_requested, const char *imap_username,
                      const char *sent_mailbox)
{
    CURL *curl = NULL;
    struct curl_slist *recipients = NULL;
    char url[512], curl_error[CURL_ERROR_SIZE] = {0};
    char *message = NULL;
    unsigned char *attachment_data = NULL;
    size_t attachment_length = 0;
    char attachment_name[256] = {0};
    int has_attachment = 0;
    size_t message_capacity, message_length = 0;
    UploadBuffer upload;
    int result = -1;
    if (error && error_size) error[0] = '\0';
    if (account == NULL || username == NULL || secret == NULL || secret[0] == '\0' ||
        subject == NULL || body == NULL || !valid_host(account->smtp_host) ||
        !valid_mailbox_address(recipient) || !valid_mailbox_address(account->email) ||
        !valid_message_id(in_reply_to) ||
        (account->smtp_security != MAIL_SECURITY_IMPLICIT_TLS &&
         account->smtp_security != MAIL_SECURITY_STARTTLS) ||
        account->smtp_port < 1 || account->smtp_port > 65535 ||
        strpbrk(subject, "\r\n") != NULL || strlen(subject) > 512 || strlen(body) > 8192) {
        if (error && error_size) (void)snprintf(error, error_size, "Destinatário, assunto ou configuração SMTP inválidos.");
        return -1;
    }
    if (sent_mailbox != NULL && sent_mailbox[0] &&
        (strlen(sent_mailbox) > 255 || strpbrk(sent_mailbox, "\r\n") != NULL ||
         imap_username == NULL || imap_username[0] == '\0' ||
         !valid_host(account->imap_host) || account->imap_port < 1 || account->imap_port > 65535 ||
         (account->imap_security != MAIL_SECURITY_IMPLICIT_TLS &&
          account->imap_security != MAIL_SECURITY_STARTTLS))) {
        if (error && error_size) (void)snprintf(error, error_size, "Invalid Sent mailbox configuration.");
        return -1;
    }
    has_attachment = load_attachment(attachment_path, &attachment_data, &attachment_length,
                                    attachment_name, error, error_size);
    if (has_attachment < 0) return -1;
    const char *scheme = account->smtp_security == MAIL_SECURITY_IMPLICIT_TLS ? "smtps" : "smtp";
    int url_length = snprintf(url, sizeof(url), "%s://%s:%d", scheme, account->smtp_host, account->smtp_port);
    if (url_length < 0 || (size_t)url_length >= sizeof(url)) {
        if (error && error_size) (void)snprintf(error, error_size, "Endereço SMTP muito longo.");
        return -1;
    }
    /* Every LF in the plain-text body is expanded to CRLF below.  Reserve
       the worst case so the MIME body is never silently truncated. */
    message_capacity = strlen(account->email) + strlen(recipient) + strlen(subject) +
        2 * strlen(body) +
        (in_reply_to ? 2 * strlen(in_reply_to) : 0) + 2048;
    if (attachment_length > 0) {
        size_t encoded = ((attachment_length + 2) / 3) * 4;
        message_capacity += encoded + (encoded / 76 + 1) * 2 + strlen(attachment_name) * 2;
    }
    message = malloc(message_capacity);
    if (message == NULL) {
        if (error && error_size) (void)snprintf(error, error_size, "Memória insuficiente para montar o e-mail.");
        return -1;
    }
    time_t now = time(NULL);
    struct tm utc;
    char date[64] = "Thu, 01 Jan 1970 00:00:00 +0000";
    if (gmtime_r(&now, &utc) != NULL)
        (void)strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S +0000", &utc);
    char thread_headers[600] = {0};
    if (in_reply_to != NULL && in_reply_to[0] != '\0')
        (void)snprintf(thread_headers, sizeof(thread_headers),
            "In-Reply-To: %s\r\nReferences: %s\r\n", in_reply_to, in_reply_to);
    unsigned char random_boundary[12] = {0};
    char boundary[40] = {0};
    if (RAND_bytes(random_boundary, sizeof(random_boundary)) == 1) {
        size_t offset = (size_t)snprintf(boundary, sizeof(boundary), "mailcli-");
        for (size_t i = 0; i < sizeof(random_boundary) && offset + 2 < sizeof(boundary); ++i)
            offset += (size_t)snprintf(boundary + offset, sizeof(boundary) - offset,
                                       "%02x", random_boundary[i]);
    } else (void)snprintf(boundary, sizeof(boundary), "mailcli-%lu", (unsigned long)now);
    int header_length;
    if (has_attachment) {
        header_length = snprintf(message, message_capacity,
            "Date: %s\r\nFrom: <%s>\r\nTo: <%s>\r\nSubject: %s\r\n%s"
            "MIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary=\"%s\"\r\n\r\n"
            "--%s\r\nContent-Type: text/plain; charset=UTF-8\r\n"
            "Content-Transfer-Encoding: 8bit\r\n\r\n",
            date, account->email, recipient, subject, thread_headers, boundary, boundary);
    } else {
        header_length = snprintf(message, message_capacity,
            "Date: %s\r\nFrom: <%s>\r\nTo: <%s>\r\nSubject: %s\r\n%s"
            "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n"
            "Content-Transfer-Encoding: 8bit\r\n\r\n",
            date, account->email, recipient, subject, thread_headers);
    }
    if (header_length < 0 || (size_t)header_length >= message_capacity) goto cleanup;
    message_length = (size_t)header_length;
    for (size_t i = 0; body[i]; ++i) {
        if (body[i] == '\r') continue;
        if (body[i] == '\n' && append_message(message, message_capacity,
                &message_length, "\r", 1) != 0) goto cleanup;
        if (append_message(message, message_capacity, &message_length, body + i, 1) != 0)
            goto cleanup;
    }
    if (message_length < 2 || message[message_length - 2] != '\r' || message[message_length - 1] != '\n') {
        if (append_message(message, message_capacity, &message_length, "\r\n", 2) != 0)
            goto cleanup;
    }
    if (has_attachment) {
        char attachment_headers[768];
        int attachment_headers_length = snprintf(attachment_headers, sizeof(attachment_headers),
            "--%s\r\nContent-Type: application/octet-stream; name=\"%s\"\r\n"
            "Content-Disposition: attachment; filename=\"%s\"\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\n",
            boundary, attachment_name, attachment_name);
        if (attachment_headers_length < 0 ||
            (size_t)attachment_headers_length >= sizeof(attachment_headers) ||
            append_message(message, message_capacity, &message_length, attachment_headers,
                           (size_t)attachment_headers_length) != 0 ||
            append_base64(message, message_capacity, &message_length, attachment_data,
                          attachment_length) != 0) goto cleanup;
        char final_boundary[96];
        int final_length = snprintf(final_boundary, sizeof(final_boundary), "--%s--\r\n", boundary);
        if (final_length < 0 || (size_t)final_length >= sizeof(final_boundary) ||
            append_message(message, message_capacity, &message_length, final_boundary,
                           (size_t)final_length) != 0) goto cleanup;
    }
    message[message_length] = '\0';
    char recipient_path[260];
    (void)snprintf(recipient_path, sizeof(recipient_path), "<%s>", recipient);
    recipients = curl_slist_append(NULL, recipient_path);
    if (recipients == NULL) goto cleanup;
    if (!network_initialize()) {
        if (error && error_size) (void)snprintf(error, error_size, "Não foi possível iniciar libcurl.");
        goto cleanup;
    }
    curl = curl_easy_init();
    if (curl == NULL) { goto cleanup; }
#define SMTP_SETOPT(option, value) do { \
    CURLcode option_result = curl_easy_setopt(curl, option, value); \
    if (option_result != CURLE_OK) { \
        if (error && error_size) (void)snprintf(error, error_size, "%s", curl_easy_strerror(option_result)); \
        goto smtp_cleanup; \
    } \
} while (0)
    SMTP_SETOPT(CURLOPT_URL, url);
    SMTP_SETOPT(CURLOPT_USERNAME, username);
    SMTP_SETOPT(CURLOPT_ERRORBUFFER, curl_error);
    SMTP_SETOPT(CURLOPT_CONNECTTIMEOUT, MAILCLI_SMTP_CONNECT_TIMEOUT);
    SMTP_SETOPT(CURLOPT_TIMEOUT, MAILCLI_SMTP_TIMEOUT);
    SMTP_SETOPT(CURLOPT_NOSIGNAL, 1L);
    SMTP_SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
    SMTP_SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
    if (account->tls_ca_file && account->tls_ca_file[0])
        SMTP_SETOPT(CURLOPT_CAINFO, account->tls_ca_file);
    SMTP_SETOPT(CURLOPT_MAIL_FROM, account->email);
    SMTP_SETOPT(CURLOPT_MAIL_RCPT, recipients);
    SMTP_SETOPT(CURLOPT_READFUNCTION, read_upload);
    upload = (UploadBuffer){message, message_length, 0};
    SMTP_SETOPT(CURLOPT_READDATA, &upload);
    SMTP_SETOPT(CURLOPT_INFILESIZE_LARGE, (curl_off_t)message_length);
    SMTP_SETOPT(CURLOPT_UPLOAD, 1L);
    if (oauth2) {
        SMTP_SETOPT(CURLOPT_XOAUTH2_BEARER, secret);
        SMTP_SETOPT(CURLOPT_LOGIN_OPTIONS, "AUTH=XOAUTH2");
    } else SMTP_SETOPT(CURLOPT_PASSWORD, secret);
    if (account->smtp_security == MAIL_SECURITY_STARTTLS)
        SMTP_SETOPT(CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
    if (configure_curl_cancellation(curl, cancel_requested) != 0) {
        if (error && error_size) (void)snprintf(error, error_size, "Could not configure SMTP cancellation.");
        goto smtp_cleanup;
    }
    CURLcode code = curl_easy_perform(curl);
    if (code == CURLE_OK) result = 0;
    else if (error && error_size) (void)snprintf(error, error_size, "%s",
        curl_error[0] ? curl_error : curl_easy_strerror(code));
smtp_cleanup:
#undef SMTP_SETOPT
    curl_easy_cleanup(curl);
    if (result == 0 && sent_mailbox != NULL && sent_mailbox[0] &&
        append_sent_copy(account, imap_username, secret, oauth2, sent_mailbox,
            message, message_length, cancel_requested) != 0) {
        result = 1;
        if (error && error_size) (void)snprintf(error, error_size,
            "SMTP accepted the message, but the Sent copy was not confirmed. Do not resend.");
    }
cleanup:
    if (result != 0 && error && error_size && !error[0])
        (void)snprintf(error, error_size, "Não foi possível enviar o e-mail.");
    if (recipients) curl_slist_free_all(recipients);
    if (message) {
        volatile char *p = message;
        size_t remaining = message_capacity;
        while (remaining--) *p++ = '\0';
        free(message);
    }
    if (attachment_data != NULL) {
        volatile unsigned char *p = attachment_data;
        size_t remaining = attachment_length;
        while (remaining--) *p++ = 0;
        free(attachment_data);
    }
    return result;
}

int network_smtp_send_full_cancelable(const Account *account, const char *username,
                      const char *secret, int oauth2, const char *recipient,
                      const char *subject, const char *body, const char *in_reply_to,
                      const char *attachment_path, char *error, size_t error_size,
                      atomic_bool *cancel_requested)
{
    return network_smtp_send_with_copy(account, username, secret, oauth2, recipient,
        subject, body, in_reply_to, attachment_path, error, error_size,
        cancel_requested, NULL, NULL);
}

int network_smtp_send_full(const Account *account, const char *username, const char *secret,
                      int oauth2, const char *recipient, const char *subject,
                      const char *body, const char *in_reply_to,
                      const char *attachment_path,
                      char *error, size_t error_size)
{
    return network_smtp_send_full_cancelable(account, username, secret, oauth2,
        recipient, subject, body, in_reply_to, attachment_path,
        error, error_size, NULL);
}

int network_smtp_send(const Account *account, const char *username, const char *secret,
                      int oauth2, const char *recipient, const char *subject,
                      const char *body, char *error, size_t error_size)
{
    return network_smtp_send_full(account, username, secret, oauth2, recipient,
        subject, body, NULL, NULL, error, error_size);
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
