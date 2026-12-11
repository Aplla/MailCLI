#ifndef MAILCLI_MAILBOX_SERVICE_H
#define MAILCLI_MAILBOX_SERVICE_H
#include "network.h"

typedef struct {
    const Account *account;
    const char *username, *secret, *mailbox;
    int oauth2;
    atomic_bool *cancel;
} MailMailboxRequest;

typedef struct {
    size_t count;
    unsigned long uidvalidity, uidnext, highestmodseq;
    int status;
    char error[256];
} MailSnapshot;
/* All inputs/output buffers are borrowed for the call. Only COMPLETE outputs
 * may be published. Network methods do not touch SQLite or presentation. */
int mail_mailbox_sync(const MailMailboxRequest *request, const MailMessage *cached,
    const MailSnapshot *previous, MailMessage *messages, size_t capacity, MailSnapshot *result);
int mail_mailbox_search(const MailMailboxRequest *request, const char *query,
    MailMessage *messages, size_t capacity, size_t *count, char *error, size_t error_size);
int mail_mailbox_read(const MailMailboxRequest *request, unsigned long uid,
    MailMessage *message, char **body, size_t *length, char *error, size_t error_size);
/* Database methods run on the owning interface thread. Returned body from read
 * belongs to caller and must be freed. load returns 0 for a missing cache too. */
int mail_mailbox_load(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, MailSnapshot *snapshot);
int mail_mailbox_publish(sqlite3 *db, const char *email, const char *mailbox,
    const MailMessage *messages, const MailSnapshot *snapshot);
/* Explicit offline fallback, bounded by the caller's output capacity. */
int mail_mailbox_fallback(const MailMessage *cached, const MailSnapshot *previous,
    MailMessage *messages, size_t capacity, MailSnapshot *result);
int mail_mailbox_load_recent(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, size_t *count, unsigned long *uidvalidity);
#endif
