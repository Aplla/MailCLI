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

#include "network_internal.h"
#include "i18n.h"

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
        if (error && error_size) (void)snprintf(error, error_size, _("Pasta de destino inválida."));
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
    if (error && error_size) (void)snprintf(error, error_size, _("Esta mensagem não contém anexos para baixar."));
    free(response.data);
    curl_easy_cleanup(curl);
    return -1;
attachment_fail:
    if (error && error_size && !error[0]) (void)snprintf(error, error_size, _("Não foi possível baixar os anexos da mensagem."));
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
        if (error && error_size) (void)snprintf(error, error_size, _("Pasta de destino inválida."));
        return -1;
    }
    if (!network_initialize() || (curl = curl_easy_init()) == NULL) {
        if (error && error_size) (void)snprintf(error, error_size,
            _("Não foi possível iniciar a conexão IMAP para exportar a mensagem."));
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
        if (error && error_size) (void)snprintf(error, error_size, _("Não foi possível criar o arquivo .eml."));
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
        (void)snprintf(error, error_size, _("Não foi possível exportar a mensagem como .eml."));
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

static int imap_has_capability(const char *response, const char *capability)
{
    const char *cursor = response;
    size_t length = strlen(capability);
    while (cursor && *cursor) {
        cursor = strcasestr(cursor, capability);
        if (cursor == NULL) return 0;
        int left_boundary = cursor == response || cursor[-1] == ' ' || cursor[-1] == '\t' ||
            cursor[-1] == '\r' || cursor[-1] == '\n';
        int right_boundary = cursor[length] == '\0' || cursor[length] == ' ' ||
            cursor[length] == '\t' || cursor[length] == '\r' || cursor[length] == '\n';
        if (left_boundary && right_boundary) return 1;
        cursor += length;
    }
    return 0;
}

int network_imap_sync_checkpoint_modseq(const Account *account, const char *username,
                              const char *secret,
                              int oauth2, const char *mailbox, const MailMessage *cached_messages,
                              size_t cached_count, unsigned long cached_uidvalidity,
                              MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size,
                              atomic_bool *cancel_requested, unsigned long cached_uidnext,
                              unsigned long *uidnext, unsigned long cached_highestmodseq,
                              unsigned long *highestmodseq)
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
    if (uidnext) *uidnext = 0;
    if (highestmodseq) *highestmodseq = 0;
    if (message_count) *message_count = 0;
    if (uidvalidity) *uidvalidity = 0;
    if (error && error_size) error[0] = '\0';
    if (account == NULL || messages == NULL || message_count == NULL || uidvalidity == NULL || capacity == 0) return -1;
    if (cancel_requested != NULL && atomic_load(cancel_requested)) {
        if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
        return -1;
    }
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    for (size_t i = 0; i < MAILCLI_INBOX_LIMIT; ++i) uid_categories[i] = MAIL_CATEGORY_UNKNOWN;
    if (cached_count > MAILCLI_INBOX_LIMIT) cached_count = MAILCLI_INBOX_LIMIT;
    if (!network_initialize()) {
        if (error && error_size) (void)snprintf(error, error_size, _("Não foi possível iniciar libcurl."));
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
    int condstore_supported = 0;
    if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "CAPABILITY") == CURLE_OK &&
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response) == CURLE_OK &&
        curl_easy_perform(curl) == CURLE_OK && !response.failed && response.data != NULL)
        condstore_supported = imap_has_capability(response.data, "CONDSTORE") ||
            imap_has_capability(response.data, "QRESYNC");
    free(response.data);
    response = (MailBuffer){0};
    char status_command[1024], encoded_status_mailbox[768];
    if (strchr(mailbox, '"') != NULL || strchr(mailbox, '\\') != NULL ||
        strchr(mailbox, '\r') != NULL || strchr(mailbox, '\n') != NULL ||
        network_imap_mailbox_encode_utf7(mailbox, encoded_status_mailbox,
            sizeof(encoded_status_mailbox)) != 0 ||
        snprintf(status_command, sizeof(status_command),
            condstore_supported
                ? "STATUS \"%s\" (UIDVALIDITY UIDNEXT HIGHESTMODSEQ)"
                : "STATUS \"%s\" (UIDVALIDITY UIDNEXT)", encoded_status_mailbox) >= (int)sizeof(status_command)) {
        if (error && error_size) (void)snprintf(error, error_size, _("Nome de pasta IMAP não aceito."));
        goto fail;
    }
    (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, status_command);
    (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    result = curl_easy_perform(curl);
    if (condstore_supported && (result != CURLE_OK || response.failed ||
        response.data == NULL || strcasestr(response.data, "UIDVALIDITY ") == NULL)) {
        free(response.data);
        response = (MailBuffer){0};
        condstore_supported = 0;
        (void)snprintf(status_command, sizeof(status_command),
            "STATUS \"%s\" (UIDVALIDITY UIDNEXT)", encoded_status_mailbox);
        (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, status_command);
        result = curl_easy_perform(curl);
    }
    if (cancel_requested != NULL && atomic_load(cancel_requested)) {
        if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
        goto fail;
    }
    if (result != CURLE_OK || response.failed || response.data == NULL) {
        if (error && error_size) (void)snprintf(error, error_size, _("IMAP STATUS: %s"), curl_easy_strerror(result));
        goto fail;
    }
    char *validity = strcasestr(response.data, "UIDVALIDITY ");
    if (validity == NULL) {
        if (error && error_size) (void)snprintf(error, error_size, _("O servidor não retornou UIDVALIDITY para a pasta."));
        goto fail;
    }
    validity += strlen("UIDVALIDITY ");
    char *validity_end = NULL;
    errno = 0;
    unsigned long parsed_validity = strtoul(validity, &validity_end, 10);
    if (validity_end == validity || parsed_validity == 0 || errno == ERANGE ||
        parsed_validity > UINT32_MAX) {
        if (error && error_size) (void)snprintf(error, error_size, _("UIDVALIDITY IMAP inválido."));
        goto fail;
    }
    unsigned long parsed_next = 0;
    char *next_field = strcasestr(response.data, "UIDNEXT ");
    if (next_field != NULL) {
        next_field += strlen("UIDNEXT ");
        char *end = NULL;
        errno = 0;
        parsed_next = strtoul(next_field, &end, 10);
        if (end == next_field || errno == ERANGE || parsed_next == 0 || parsed_next > UINT32_MAX ||
            (*end != ')' && *end != ' ' && *end != '\r' && *end != '\n')) goto fail;
    }
    unsigned long parsed_highestmodseq = 0;
    if (condstore_supported) {
        char *modseq_field = strcasestr(response.data, "HIGHESTMODSEQ ");
        if (modseq_field != NULL) {
            modseq_field += strlen("HIGHESTMODSEQ ");
            char *end = NULL;
            errno = 0;
            unsigned long long value = strtoull(modseq_field, &end, 10);
            if (end != modseq_field && errno != ERANGE && value > 0 && value <= INT64_MAX &&
                (*end == ')' || *end == ' ' || *end == '\r' || *end == '\n'))
                parsed_highestmodseq = (unsigned long)value;
            else condstore_supported = 0;
        } else condstore_supported = 0;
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
                if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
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
        /* Membership is still reconciled every time, so deletions, undeletes
         * and flags cannot be hidden by an unchanged UIDNEXT. */
        int incremental = cached_uidvalidity == parsed_validity && cached_uidnext > 1 &&
            parsed_next >= cached_uidnext && parsed_next != 0;
        char membership[128];
        if (incremental)
            (void)snprintf(membership, sizeof(membership), "UID SEARCH UID 1:%lu UNDELETED", cached_uidnext - 1);
        else (void)snprintf(membership, sizeof(membership), "UID SEARCH UNDELETED");
        (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, membership);
        (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        result = curl_easy_perform(curl);
        if (cancel_requested != NULL && atomic_load(cancel_requested)) {
            if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
            goto fail;
        }
        if (result != CURLE_OK) {
            if (error && error_size && !error[0]) (void)snprintf(error, error_size, _("IMAP SEARCH: %s"), curl_easy_strerror(result));
            goto fail;
        }
        if (response.failed) {
            if (error && error_size) (void)snprintf(error, error_size, _("Resposta IMAP excedeu o limite permitido."));
            goto fail;
        }
        if (parse_imap_search_uids(&response, uids, capacity, &uid_count) != 0) {
            if (error && error_size) (void)snprintf(error, error_size,
                _("IMAP SEARCH: resposta ausente ou lista UID inválida; cache anterior preservado."));
            goto fail;
        }
        if (incremental && parsed_next > cached_uidnext) {
            free(response.data);
            response = (MailBuffer){0};
            char command[128];
            (void)snprintf(command, sizeof(command), "UID SEARCH UID %lu:4294967295 UNDELETED", cached_uidnext);
            (void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command);
            (void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            unsigned long newer[MAILCLI_INBOX_LIMIT];
            size_t newer_count = 0;
            if (curl_easy_perform(curl) != CURLE_OK || response.failed ||
                operation_cancelled(cancel_requested, error, error_size) ||
                parse_imap_search_uids(&response, newer, capacity, &newer_count) != 0) goto fail;
            for (size_t i = 0; i < newer_count; ++i) {
                if (newer[i] < cached_uidnext) goto fail;
                if (uid_count == capacity) {
                    memmove(uids, uids + 1, (capacity - 1) * sizeof(*uids));
                    uid_count--;
                }
                uids[uid_count++] = newer[i];
            }
        }
        for (size_t i = 0; i < uid_count; ++i) uid_categories[i] = MAIL_CATEGORY_UNKNOWN;
        free(response.data);
        response = (MailBuffer){0};
    }
    if (uid_count == 0) {
        curl_easy_cleanup(curl);
        if (uidnext) *uidnext = parsed_next;
        if (highestmodseq) *highestmodseq = parsed_highestmodseq;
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
                if (error && error_size) (void)snprintf(error, error_size, _("Lista UID excedeu o limite interno."));
                goto fail;
            }
            uid_set_length += (size_t)written;
        }
        if (uid_set_length > 0) {
            char flags_command[4200];
            int changed_since_fetch = condstore_supported && cached_uidvalidity == parsed_validity &&
                cached_highestmodseq > 0 && cached_highestmodseq <= parsed_highestmodseq;
            int written = changed_since_fetch
                ? snprintf(flags_command, sizeof(flags_command),
                    "UID FETCH %s (UID FLAGS MODSEQ) (CHANGEDSINCE %lu)",
                    uid_set, cached_highestmodseq)
                : snprintf(flags_command, sizeof(flags_command),
                    condstore_supported ? "UID FETCH %s (UID FLAGS MODSEQ)" :
                        "UID FETCH %s (UID FLAGS)", uid_set);
            if (written < 0 || (size_t)written >= sizeof(flags_command) ||
                configure_mail_transfer(curl, account, username, secret, oauth2,
                    mailbox, url, sizeof(url), error, error_size) != 0 ||
                curl_easy_setopt(curl, CURLOPT_URL, url) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, flags_command) != CURLE_OK ||
                /* FETCH without a literal is protocol metadata, delivered by
                 * libcurl's header callback. Do not depend on body delivery. */
                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, collect_mail) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_response) != CURLE_OK ||
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, NULL) != CURLE_OK) goto fail;
            result = curl_easy_perform(curl);
            if (result != CURLE_OK && changed_since_fetch) {
                if (operation_cancelled(cancel_requested, error, error_size)) goto fail;
                free(response.data);
                response = (MailBuffer){0};
                changed_since_fetch = 0;
                (void)snprintf(flags_command, sizeof(flags_command),
                    "UID FETCH %s (UID FLAGS)", uid_set);
                if (curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, flags_command) != CURLE_OK ||
                    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, collect_mail) != CURLE_OK ||
                    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response) != CURLE_OK ||
                    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_response) != CURLE_OK ||
                    curl_easy_setopt(curl, CURLOPT_WRITEDATA, NULL) != CURLE_OK) goto fail;
                result = curl_easy_perform(curl);
            }
            if (cancel_requested != NULL && atomic_load(cancel_requested)) {
                if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
                goto fail;
            }
            if (result != CURLE_OK || response.failed || response.data == NULL) {
                if (error && error_size) (void)snprintf(error, error_size,
                    _("IMAP FETCH FLAGS: %s"), response.failed ? "resposta excedeu o limite" : curl_easy_strerror(result));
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
                    int parsed_flags = network_parse_imap_fetch_flags(line_buffer,
                        &uid, &is_read, &is_starred);
                    if (parsed_flags == 1) {
                        for (size_t j = 0; j < cached_count; ++j) {
                            if (cached_messages[j].uid != uid) continue;
                            cached_read[j] = (unsigned char)is_read;
                            cached_starred[j] = (unsigned char)is_starred;
                            cached_flags_valid[j] = 1;
                            break;
                        }
                    }
                    char *modseq = strcasestr(line_buffer, "MODSEQ (");
                    if (changed_since_fetch && parsed_flags == 1 && modseq == NULL) {
                        if (error && error_size) (void)snprintf(error, error_size,
                            _("Resposta IMAP CONDSTORE sem MODSEQ; cache anterior preservado."));
                        goto fail;
                    }
                    if (modseq != NULL) {
                        if (parsed_flags != 1) {
                            if (error && error_size) (void)snprintf(error, error_size,
                                _("Resposta IMAP CONDSTORE inválida; cache anterior preservado."));
                            goto fail;
                        }
                        modseq += strlen("MODSEQ (");
                        char *end = NULL;
                        errno = 0;
                        unsigned long long value = strtoull(modseq, &end, 10);
                        if (end == modseq || errno == ERANGE || value > INT64_MAX ||
                            (*end != ')' && *end != ' ' && *end != '\t')) {
                            if (error && error_size) (void)snprintf(error, error_size,
                                _("Resposta IMAP MODSEQ inválida; cache anterior preservado."));
                            goto fail;
                        }
                        if (value > parsed_highestmodseq)
                            parsed_highestmodseq = (unsigned long)value;
                    }
                }
                line = *line_end ? line_end + 1 : line_end;
            }
            for (size_t j = 0; j < cached_count; ++j) {
                if (cached_flags_requested[j] && !cached_flags_valid[j] && !changed_since_fetch) {
                    if (error && error_size) (void)snprintf(error, error_size,
                        _("Resposta IMAP FLAGS incompleta para UID %lu."), cached_messages[j].uid);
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
          if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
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
          if (error && error_size) (void)snprintf(error, error_size, _("Sincronização cancelada."));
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
                    _("Sincronização incompleta: falha no cabeçalho UID %lu; cache anterior preservado."), uid);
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
    if (uidnext) *uidnext = parsed_next;
    if (highestmodseq) *highestmodseq = parsed_highestmodseq;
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
        (void)snprintf(error, error_size, _("Não foi possível concluir a sincronização IMAP; cache anterior preservado."));
    return failure_status;
}
int network_imap_sync_checkpoint(const Account *account, const char *username,
                              const char *secret, int oauth2, const char *mailbox,
                              const MailMessage *cached_messages, size_t cached_count,
                              unsigned long cached_uidvalidity, MailMessage *messages,
                              size_t capacity, size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size, atomic_bool *cancel_requested,
                              unsigned long cached_uidnext, unsigned long *uidnext)
{
    unsigned long highestmodseq = 0;
    return network_imap_sync_checkpoint_modseq(account, username, secret, oauth2, mailbox,
        cached_messages, cached_count, cached_uidvalidity, messages, capacity,
        message_count, uidvalidity, error, error_size, cancel_requested, cached_uidnext,
        uidnext, 0, &highestmodseq);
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
    return network_imap_sync_checkpoint(account, username, secret, oauth2, mailbox,
        cached_messages, cached_count, cached_uidvalidity, messages, capacity,
        message_count, uidvalidity, error, error_size, cancel_requested, 0, NULL);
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
            (void)snprintf(error, error_size, _("%s"), response.failed
                ? _("A resposta da mensagem excedeu o limite permitido.")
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
            (void)snprintf(error, error_size, _("%s"), response.failed
                ? _("A resposta da mensagem excedeu o limite permitido.")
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
            (void)snprintf(error, error_size, _("Termo de busca remoto inválido."));
        return -1;
    }
    if (capacity > MAILCLI_INBOX_LIMIT) capacity = MAILCLI_INBOX_LIMIT;
    for (const unsigned char *p = (const unsigned char *)query; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) {
            if (error != NULL && error_size > 0)
                (void)snprintf(error, error_size, _("O termo contém caracteres de controle."));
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
            (void)snprintf(error, error_size, _("Termo de busca muito longo para o servidor."));
        goto search_cleanup;
    }
    command[used++] = '\"';
    command[used] = '\0';
    if (curl_easy_setopt(search_curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(search_curl, CURLOPT_WRITEDATA, &response) != CURLE_OK ||
        curl_easy_perform(search_curl) != CURLE_OK || response.failed || response.data == NULL) {
        if (error != NULL && error_size > 0)
            (void)snprintf(error, error_size, _("Não foi possível pesquisar no servidor IMAP."));
        goto search_cleanup;
    }
    if (parse_imap_search_uids(&response, uids, capacity, &uid_count) != 0) {
        if (error && error_size) (void)snprintf(error, error_size,
            _("IMAP SEARCH: resposta ausente ou lista UID inválida."));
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
                        _("Busca incompleta: falha no cabeçalho UID %lu; resultados descartados."),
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
            (void)snprintf(error, error_size, _("Não foi possível concluir a busca IMAP; resultados descartados."));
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

static void list_skip_space(const char **cursor)
{
    while (**cursor == ' ' || **cursor == '\t') ++*cursor;
}

static int list_read_token(const char **cursor, char *output, size_t capacity)
{
    size_t used = 0;
    list_skip_space(cursor);
    if (**cursor == '"') {
        ++*cursor;
        while (**cursor && **cursor != '"') {
            char value = **cursor;
            if (value == '\\') {
                ++*cursor;
                if (**cursor == '\0') return -1;
                value = **cursor;
            }
            if (used + 1 >= capacity) return -1;
            output[used++] = value;
            ++*cursor;
        }
        if (**cursor != '"') return -1;
        ++*cursor;
    } else {
        while (**cursor && **cursor != ' ' && **cursor != '\t' && **cursor != '\r' && **cursor != '\n') {
            if (**cursor == '{' || used + 1 >= capacity) return -1;
            output[used++] = **cursor;
            ++*cursor;
        }
        if (used == 0) return -1;
    }
    output[used] = '\0';
    return 0;
}

static int parse_list_mailbox(const char *line, char mailbox[256], int *is_sent)
{
    const char *cursor = line, *flags_start = NULL, *flags_end = NULL;
    char delimiter[32], encoded[1024];
    *is_sent = 0;
    if (g_ascii_strncasecmp(cursor, "* LIST ", 7) != 0) return 0;
    cursor += 7;
    list_skip_space(&cursor);
    if (*cursor == '(') {
        flags_start = ++cursor;
        flags_end = strchr(cursor, ')');
        if (flags_end == NULL) return -1;
        const char *flag = flags_start;
        while (flag < flags_end) {
            while (flag < flags_end && (*flag == ' ' || *flag == '\t')) ++flag;
            const char *end = flag;
            while (end < flags_end && *end != ' ' && *end != '\t') ++end;
            if ((size_t)(end - flag) == 5 && g_ascii_strncasecmp(flag, "\\Sent", 5) == 0)
                *is_sent = 1;
            flag = end;
        }
        cursor = flags_end + 1;
    } else {
        /* RFC 3501 LIST always starts with a flag list, including (). */
        return -1;
    }
    if (list_read_token(&cursor, delimiter, sizeof(delimiter)) != 0 ||
        list_read_token(&cursor, encoded, sizeof(encoded)) != 0 ||
        network_imap_mailbox_decode_utf7(encoded, mailbox, 256) != 0) return -1;
    return 1;
}

static int imap_list_request(const Account *account, const char *username,
    const char *secret, int oauth2, const char *command, MailBuffer *response,
    char *error, size_t error_size, atomic_bool *cancel_requested)
{
    CURL *curl = curl_easy_init();
    CURLcode result;
    char url[512];
    if (curl == NULL) return -1;
    response->limit = MAIL_IMAP_RESPONSE_LIMIT;
    if (configure_mail_transfer(curl, account, username, secret, oauth2, "INBOX",
            url, sizeof(url), error, error_size) != 0 ||
        configure_curl_cancellation(curl, cancel_requested) != 0 ||
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, command) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, response) != CURLE_OK) {
        curl_easy_cleanup(curl);
        return -1;
    }
    result = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    if (operation_cancelled(cancel_requested, error, error_size) ||
        result != CURLE_OK || response->failed || response->data == NULL) return -1;
    return 0;
}

static int parse_mailbox_list(const MailBuffer *response, char mailboxes[][256],
    size_t capacity, size_t *count, char sent_mailbox[256])
{
    const char *line = response->data;
    *count = 0;
    if (sent_mailbox) sent_mailbox[0] = '\0';
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        if (length > 2048) return -1;
        char buffer[2049], mailbox[256];
        memcpy(buffer, line, length);
        buffer[length] = '\0';
        if (length && buffer[length - 1] == '\r') buffer[length - 1] = '\0';
        int sent = 0;
        int parsed = parse_list_mailbox(buffer, mailbox, &sent);
        if (parsed < 0) return -1;
        if (parsed > 0) {
            if (*count == capacity) return -1;
            (void)snprintf(mailboxes[*count], 256, "%s", mailbox);
            ++*count;
            if (sent_mailbox && sent && sent_mailbox[0] == '\0')
                (void)snprintf(sent_mailbox, 256, "%s", mailbox);
        }
        line = end ? end + 1 : NULL;
    }
    return 0;
}

static int imap_list_mailboxes_internal(const Account *account, const char *username,
    const char *secret, int oauth2, char mailboxes[][256], size_t capacity,
    size_t *count, char sent_mailbox[256], char *error, size_t error_size,
    atomic_bool *cancel_requested, int discover_sent)
{
    MailBuffer response = {0};
    const char *command = discover_sent ? "LIST (SPECIAL-USE) \"\" \"*\"" : "LIST \"\" \"*\"";
    if (count) *count = 0;
    if (error && error_size) error[0] = '\0';
    if (sent_mailbox) sent_mailbox[0] = '\0';
    if (!account || !mailboxes || capacity == 0 || !count || !network_initialize()) return -1;
    int request_result = imap_list_request(account, username, secret, oauth2, command, &response,
        error, error_size, cancel_requested);
    int result = request_result;
    int retry_basic_list = request_result != 0;
    if (result == 0) {
        result = parse_mailbox_list(&response, mailboxes, capacity, count, sent_mailbox);
        retry_basic_list = discover_sent && result == 0 && sent_mailbox[0] == '\0';
    }
    if (retry_basic_list &&
        !(cancel_requested && atomic_load(cancel_requested))) {
        free(response.data);
        response = (MailBuffer){0};
        *count = 0;
        if (sent_mailbox) sent_mailbox[0] = '\0';
        if (error && error_size) error[0] = '\0';
        result = imap_list_request(account, username, secret, oauth2,
            "LIST \"\" \"*\"", &response, error, error_size, cancel_requested);
        if (result == 0) result = parse_mailbox_list(&response, mailboxes, capacity,
            count, sent_mailbox);
    }
    free(response.data);
    if (result != 0 || *count == 0 || (discover_sent && sent_mailbox[0] == '\0')) {
        if (error && error_size && !error[0])
            (void)snprintf(error, error_size, discover_sent
                ? _("O servidor não informou uma pasta com o atributo SPECIAL-USE \\Sent.")
                : _("Não foi possível listar as pastas IMAP."));
        return -1;
    }
    return 0;
}

int network_imap_list_mailboxes_cancelable(const Account *account, const char *username,
                                const char *secret, int oauth2, char mailboxes[][256],
                                size_t capacity, size_t *count, char *error,
                                size_t error_size, atomic_bool *cancel_requested)
{
    return imap_list_mailboxes_internal(account, username, secret, oauth2, mailboxes,
        capacity, count, NULL, error, error_size, cancel_requested, 0);
}

int network_imap_find_sent_mailbox(const Account *account, const char *username,
                                const char *secret, int oauth2, char mailbox[256],
                                char *error, size_t error_size)
{
    char mailboxes[128][256];
    size_t count = 0;
    return imap_list_mailboxes_internal(account, username, secret, oauth2, mailboxes,
        128, &count, mailbox, error, error_size, NULL, 1);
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
        if (error && error_size) (void)snprintf(error, error_size, _("Não foi possível iniciar libcurl."));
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
            (void)snprintf(error, error_size, _("%s"), curl_error[0] ? curl_error : curl_easy_strerror(result));
        goto fail_action;
    }
    curl_easy_cleanup(curl);
    return 0;
fail_action:
    curl_easy_cleanup(curl);
    return -1;
}

