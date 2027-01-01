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
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <pthread.h>

#include "network_internal.h"
#include "i18n.h"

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
            _("Não foi possível abrir o anexo ou ele ultrapassa 10 MiB."));
        return -1;
    }
    *data = malloc((size_t)file_size);
    if (*data == NULL || fread(*data, 1, (size_t)file_size, file) != (size_t)file_size) {
        free(*data); *data = NULL; fclose(file);
        if (error && error_size) (void)snprintf(error, error_size, _("Não foi possível ler o arquivo anexado."));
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

static int append_subject_header(char *message, size_t capacity, size_t *message_length,
                                 const char *subject)
{
    int needs_encoding = 0;
    for (const unsigned char *p = (const unsigned char *)subject; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return -1;
        if (*p >= 0x80) needs_encoding = 1;
    }
    if (needs_encoding && !g_utf8_validate(subject, -1, NULL)) return -1;
    if (append_message(message, capacity, message_length, "Subject: ", 9) != 0) return -1;
    if (!needs_encoding) {
        return append_message(message, capacity, message_length, subject, strlen(subject)) == 0 &&
            append_message(message, capacity, message_length, "\r\n", 2) == 0 ? 0 : -1;
    }

    size_t subject_length = strlen(subject), offset = 0;
    int first_word = 1;
    while (offset < subject_length) {
        size_t chunk_length = subject_length - offset;
        if (chunk_length > 45) {
            chunk_length = 45;
            while (chunk_length > 0 &&
                (((unsigned char)subject[offset + chunk_length] & 0xc0U) == 0x80U))
                --chunk_length;
            if (chunk_length == 0) return -1;
        }
        unsigned char encoded[64];
        int encoded_length = EVP_EncodeBlock(encoded,
            (const unsigned char *)subject + offset, (int)chunk_length);
        if (encoded_length <= 0 || (size_t)encoded_length >= sizeof(encoded)) return -1;
        char word[80];
        int word_length = snprintf(word, sizeof(word), "=?UTF-8?B?%.*s?=",
            encoded_length, (const char *)encoded);
        if (word_length < 0 || (size_t)word_length >= sizeof(word)) return -1;
        const char *separator = first_word ? "" : "\r\n ";
        size_t separator_length = first_word ? 0 : 3;
        if (append_message(message, capacity, message_length, separator, separator_length) != 0 ||
            append_message(message, capacity, message_length, word, (size_t)word_length) != 0)
            return -1;
        first_word = 0;
        offset += chunk_length;
    }
    return append_message(message, capacity, message_length, "\r\n", 2);
}

static int append_base64_text(char *message, size_t capacity, size_t *message_length,
                              const char *body)
{
    size_t body_length = strlen(body);
    unsigned char normalized[16386];
    size_t normalized_length = 0;
    for (size_t i = 0; i < body_length; ++i) {
        if (body[i] == '\r') continue;
        if (body[i] == '\n') normalized[normalized_length++] = '\r';
        normalized[normalized_length++] = (unsigned char)body[i];
    }
    if (normalized_length < 2 || normalized[normalized_length - 2] != '\r' ||
        normalized[normalized_length - 1] != '\n') {
        normalized[normalized_length++] = '\r';
        normalized[normalized_length++] = '\n';
    }
    int result = append_base64(message, capacity, message_length,
        normalized, normalized_length);
    volatile unsigned char *wipe = normalized;
    for (size_t i = 0; i < sizeof(normalized); ++i) wipe[i] = 0;
    return result;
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
        if (error && error_size) (void)snprintf(error, error_size, _("Destinatário, assunto ou configuração SMTP inválidos."));
        return -1;
    }
    if (sent_mailbox != NULL && sent_mailbox[0] &&
        (strlen(sent_mailbox) > 255 || strpbrk(sent_mailbox, "\r\n") != NULL ||
         imap_username == NULL || imap_username[0] == '\0' ||
         !valid_host(account->imap_host) || account->imap_port < 1 || account->imap_port > 65535 ||
         (account->imap_security != MAIL_SECURITY_IMPLICIT_TLS &&
          account->imap_security != MAIL_SECURITY_STARTTLS))) {
        if (error && error_size) (void)snprintf(error, error_size, _("Invalid Sent mailbox configuration."));
        return -1;
    }
    has_attachment = load_attachment(attachment_path, &attachment_data, &attachment_length,
                                    attachment_name, error, error_size);
    if (has_attachment < 0) return -1;
    const char *scheme = account->smtp_security == MAIL_SECURITY_IMPLICIT_TLS ? "smtps" : "smtp";
    int url_length = snprintf(url, sizeof(url), "%s://%s:%d", scheme, account->smtp_host, account->smtp_port);
    if (url_length < 0 || (size_t)url_length >= sizeof(url)) {
        if (error && error_size) (void)snprintf(error, error_size, _("Endereço SMTP muito longo."));
        goto cleanup;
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
        if (error && error_size) (void)snprintf(error, error_size, _("Memória insuficiente para montar o e-mail."));
        goto cleanup;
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
    int header_length = snprintf(message, message_capacity,
        "Date: %s\r\nFrom: <%s>\r\nTo: <%s>\r\n",
        date, account->email, recipient);
    if (header_length < 0 || (size_t)header_length >= message_capacity) goto cleanup;
    message_length = (size_t)header_length;
    if (append_subject_header(message, message_capacity, &message_length, subject) != 0 ||
        append_message(message, message_capacity, &message_length,
            thread_headers, strlen(thread_headers)) != 0)
        goto cleanup;
    int mime_header_length;
    if (has_attachment) {
        mime_header_length = snprintf(message + message_length, message_capacity - message_length,
            "MIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary=\"%s\"\r\n\r\n"
            "--%s\r\nContent-Type: text/plain; charset=UTF-8\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\n", boundary, boundary);
    } else {
        mime_header_length = snprintf(message + message_length, message_capacity - message_length,
            "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\n");
    }
    if (mime_header_length < 0 || (size_t)mime_header_length >= message_capacity - message_length) goto cleanup;
    message_length += (size_t)mime_header_length;
    if (append_base64_text(message, message_capacity, &message_length, body) != 0) goto cleanup;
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
        if (error && error_size) (void)snprintf(error, error_size, _("Não foi possível iniciar libcurl."));
        goto cleanup;
    }
    curl = curl_easy_init();
    if (curl == NULL) { goto cleanup; }
#define SMTP_SETOPT(option, value) do { \
    CURLcode option_result = curl_easy_setopt(curl, option, value); \
    if (option_result != CURLE_OK) { \
        if (error && error_size) (void)snprintf(error, error_size, _("%s"), curl_easy_strerror(option_result)); \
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
        if (error && error_size) (void)snprintf(error, error_size, _("Could not configure SMTP cancellation."));
        goto smtp_cleanup;
    }
    CURLcode code = curl_easy_perform(curl);
    if (code == CURLE_OK) result = 0;
    else if (error && error_size) (void)snprintf(error, error_size, _("%s"),
        curl_error[0] ? curl_error : curl_easy_strerror(code));
smtp_cleanup:
#undef SMTP_SETOPT
    curl_easy_cleanup(curl);
    if (result == 0 && sent_mailbox != NULL && sent_mailbox[0] &&
        append_sent_copy(account, imap_username, secret, oauth2, sent_mailbox,
            message, message_length, cancel_requested) != 0) {
        result = 1;
        if (error && error_size) (void)snprintf(error, error_size,
            _("SMTP accepted the message, but the Sent copy was not confirmed. Do not resend."));
    }
cleanup:
    if (result != 0 && error && error_size && !error[0])
        (void)snprintf(error, error_size, _("Não foi possível enviar o e-mail."));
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

