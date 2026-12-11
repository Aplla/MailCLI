#ifndef MAILCLI_NETWORK_INTERNAL_H
#define MAILCLI_NETWORK_INTERNAL_H
#include "network.h"
#include <curl/curl.h>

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


int valid_host(const char *host);
int configure_curl_cancellation(CURL *curl, atomic_bool *cancel_requested);
int operation_cancelled(atomic_bool *cancel_requested, char *error, size_t size);
size_t discard_response(char *data, size_t size, size_t count, void *context);
size_t mail_fetch_buffer_budget(void);
void free_mail_buffer(MailBuffer *buffer);
size_t collect_mail(char *data, size_t size, size_t count, void *context);
int configure_mail_transfer(CURL *curl, const Account *account,
                                   const char *username, const char *secret,
                                   int oauth2, const char *mailbox, char *url, size_t url_capacity,
                                   char *error, size_t error_size);
void copy_header_value(const char *raw, size_t header_length, const char *wanted,
                              char *output, size_t capacity);
void parse_message(unsigned long uid, const char *raw, MailMessage *message,
                          int gmail_extensions);
void remove_saved_attachments(const char *directory, unsigned long uid,
                                    char filenames[][256], size_t *count);
int save_mime_attachments(const char *headers, size_t header_length,
                                 const char *payload, size_t payload_length,
                                 const char *directory, unsigned long uid,
                                 char filenames[][256], size_t capacity, size_t *count,
                                 unsigned depth);
#endif
