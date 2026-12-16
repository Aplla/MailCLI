#ifndef MAILCLI_NETWORK_H
#define MAILCLI_NETWORK_H

#include "storage.h"
#include <stddef.h>
#include <stdatomic.h>
int network_initialize(void);

typedef enum {
    MAIL_ACTION_MARK_READ,
    MAIL_ACTION_MARK_UNREAD,
    MAIL_ACTION_STAR,
    MAIL_ACTION_UNSTAR,
    MAIL_ACTION_DELETE,
    MAIL_ACTION_ARCHIVE
} MailMessageAction;

/* Mailbox synchronization results. Only COMPLETE publishes a usable snapshot.
 * On ERROR/INCOMPLETE, count and UIDVALIDITY are zero; callers retain the old
 * cache and must ignore the output array (which may contain staged messages).
 * INCOMPLETE means UIDs were found but the requested snapshot was not obtained.
 */
typedef enum {
    MAIL_SYNC_COMPLETE = 0,
    MAIL_SYNC_ERROR = -1,
    MAIL_SYNC_INCOMPLETE = -2
} MailSyncStatus;

static inline int network_imap_fetch_item_valid(int completed, int transport_ok, int cached,
                                                int response_failed, int response_available)
{
    return completed && transport_ok &&
        (cached || (!response_failed && response_available));
}

static inline void network_apply_remote_flags(MailMessage *message, int flags_valid,
                                              int is_read, int is_starred)
{
    if (message != NULL && flags_valid) {
        message->is_read = is_read != 0;
        message->is_starred = is_starred != 0;
    }
}

MailCategory network_classify_message_category(const char *headers, size_t header_length,
                                                const char *from, const char *subject,
                                                int gmail_extensions);
size_t network_html_to_text(const char *html, size_t length, char *output, size_t capacity);
/* Removes only leaked conditional-comment directives from already decoded text. */
void network_sanitize_display_text(char *text);
size_t network_extract_text_body(const char *raw, size_t raw_length,
                                 char *output, size_t capacity);
int network_decode_mime_filename(const char *content_disposition,
                                 const char *content_type,
                                 char *output, size_t capacity);
int network_parse_imap_fetch_flags(const char *line, unsigned long *uid,
                                   int *is_read, int *is_starred);

int network_imap_authenticate(const Account *account, const char *username, const char *secret, int oauth2, char *error, size_t error_size);
int network_smtp_authenticate(const Account *account, const char *username, const char *secret, int oauth2, char *error, size_t error_size);
int network_imap_fetch_recent(const Account *account, const char *username, const char *secret,
                              int oauth2, MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size);
int network_imap_fetch_recent_cached(const Account *account, const char *username, const char *secret,
                                    int oauth2, const MailMessage *cached_messages,
                                    size_t cached_count, unsigned long cached_uidvalidity,
                                    MailMessage *messages, size_t capacity,
                                    size_t *message_count, unsigned long *uidvalidity,
                                    char *error, size_t error_size);
int network_imap_fetch_mailbox_cached(const Account *account, const char *username, const char *secret,
                                    int oauth2, const char *mailbox, const MailMessage *cached_messages,
                                    size_t cached_count, unsigned long cached_uidvalidity,
                                    MailMessage *messages, size_t capacity, size_t *message_count,
                                    unsigned long *uidvalidity, char *error, size_t error_size);
int network_imap_fetch_mailbox_cached_cancelable(const Account *account, const char *username,
                                    const char *secret, int oauth2, const char *mailbox,
                                    const MailMessage *cached_messages, size_t cached_count,
                                    unsigned long cached_uidvalidity, MailMessage *messages,
                                    size_t capacity, size_t *message_count,
                                    unsigned long *uidvalidity, char *error, size_t error_size,
                                    atomic_bool *cancel_requested);
int network_imap_fetch_message(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, unsigned long uid,
                               MailMessage *message, char *error, size_t error_size);
int network_imap_fetch_message_full(const Account *account, const char *username,
                                   const char *secret, int oauth2, const char *mailbox,
                                   unsigned long uid, MailMessage *message,
                                   char **body, size_t *body_length,
                                   char *error, size_t error_size);
int network_imap_fetch_message_full_cancelable(const Account *account, const char *username,
                                   const char *secret, int oauth2, const char *mailbox,
                                   unsigned long uid, MailMessage *message,
                                   char **body, size_t *body_length,
                                   char *error, size_t error_size, atomic_bool *cancel_requested);
/* Search returns 0 only when all selected headers were fetched; on failure,
 * count is zero and the output array must be ignored. */
int network_imap_search_mailbox(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, const char *query,
                               MailMessage *messages, size_t capacity, size_t *message_count,
                               char *error, size_t error_size);
int network_imap_search_mailbox_cancelable(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, const char *query,
                               MailMessage *messages, size_t capacity, size_t *message_count,
                               char *error, size_t error_size, atomic_bool *cancel_requested);
int network_imap_list_mailboxes(const Account *account, const char *username, const char *secret,
                                int oauth2, char mailboxes[][256], size_t capacity, size_t *count,
                                char *error, size_t error_size);
int network_imap_list_mailboxes_cancelable(const Account *account, const char *username,
                                const char *secret, int oauth2, char mailboxes[][256],
                                size_t capacity, size_t *count, char *error,
                                size_t error_size, atomic_bool *cancel_requested);
int network_imap_find_sent_mailbox(const Account *account, const char *username,
                                const char *secret, int oauth2, char mailbox[256],
                                char *error, size_t error_size);
int network_imap_mailbox_encode_utf7(const char *utf8, char *output, size_t capacity);
int network_imap_mailbox_decode_utf7(const char *modified_utf7, char *output, size_t capacity);
int network_imap_download_attachments(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char filenames[][256], size_t capacity,
                                size_t *count, char *error, size_t error_size);
int network_imap_download_attachments_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char filenames[][256], size_t capacity,
                                size_t *count, char *error, size_t error_size, atomic_bool *cancel_requested);
int network_imap_export_message_eml(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char *filename, size_t filename_size,
                                char *error, size_t error_size);
int network_imap_export_message_eml_cancelable(const Account *account, const char *username, const char *secret,
                                int oauth2, const char *mailbox, unsigned long uid,
                                const char *directory, char *filename, size_t filename_size,
                                char *error, size_t error_size, atomic_bool *cancel_requested);
int network_smtp_send(const Account *account, const char *username, const char *secret,
                      int oauth2, const char *recipient, const char *subject,
                      const char *body, char *error, size_t error_size);
/* Returns 1 when SMTP succeeded but the optional Sent copy failed; never resend. */
int network_smtp_send_with_copy(const Account *account, const char *username,
                           const char *secret, int oauth2, const char *recipient,
                           const char *subject, const char *body, const char *in_reply_to,
                           const char *attachment_path, char *error, size_t error_size,
                           atomic_bool *cancel_requested, const char *imap_username,
                           const char *sent_mailbox);
int network_smtp_send_full(const Account *account, const char *username, const char *secret,
                           int oauth2, const char *recipient, const char *subject,
                           const char *body, const char *in_reply_to,
                           const char *attachment_path, char *error, size_t error_size);
int network_smtp_send_full_cancelable(const Account *account, const char *username,
                           const char *secret, int oauth2, const char *recipient,
                           const char *subject, const char *body, const char *in_reply_to,
                           const char *attachment_path, char *error, size_t error_size,
                           atomic_bool *cancel_requested);
int network_imap_message_action(const Account *account, const char *username, const char *secret,
                               int oauth2, unsigned long uid, MailMessageAction action,
                               char *error, size_t error_size);
int network_imap_message_action_mailbox(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, unsigned long uid, MailMessageAction action,
                               char *error, size_t error_size);
int network_imap_message_action_mailbox_cancelable(const Account *account, const char *username, const char *secret,
                               int oauth2, const char *mailbox, unsigned long uid, MailMessageAction action,
                               char *error, size_t error_size, atomic_bool *cancel_requested);

int network_imap_authenticate_cancelable(const Account *account, const char *username,
        const char *secret, int oauth2, char *error, size_t error_size,
        atomic_bool *cancel_requested);

int network_imap_sync_checkpoint(const Account *account, const char *username,
                              const char *secret,
                              int oauth2, const char *mailbox, const MailMessage *cached_messages,
                              size_t cached_count, unsigned long cached_uidvalidity,
                              MailMessage *messages, size_t capacity,
                              size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size,
                              atomic_bool *cancel_requested, unsigned long cached_uidnext, unsigned long *uidnext);
int network_imap_sync_checkpoint_modseq(const Account *account, const char *username,
                              const char *secret, int oauth2, const char *mailbox,
                              const MailMessage *cached_messages, size_t cached_count,
                              unsigned long cached_uidvalidity, MailMessage *messages,
                              size_t capacity, size_t *message_count, unsigned long *uidvalidity,
                              char *error, size_t error_size, atomic_bool *cancel_requested,
                              unsigned long cached_uidnext, unsigned long *uidnext,
                              unsigned long cached_highestmodseq, unsigned long *highestmodseq);

#endif
