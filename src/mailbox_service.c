#include "mailbox_service.h"
#include <string.h>
#include <stdio.h>

static int valid(const MailMailboxRequest *r)
{
    return r && r->account && r->username && r->secret && r->mailbox && *r->mailbox;
}

int mail_mailbox_sync(const MailMailboxRequest *r, const MailMessage *cached,
    const MailSnapshot *previous, MailMessage *messages, size_t capacity, MailSnapshot *result)
{
    if (!result) return MAIL_SYNC_ERROR;
    *result = (MailSnapshot){.status = MAIL_SYNC_ERROR};
    if (!valid(r) || !previous || (previous->count && !cached)) return result->status;
    result->status = network_imap_sync_checkpoint_modseq(r->account, r->username, r->secret,
        r->oauth2, r->mailbox, cached, previous->count, previous->uidvalidity, messages,
        capacity, &result->count, &result->uidvalidity, result->error, sizeof(result->error),
        r->cancel, previous->uidnext, &result->uidnext, previous->highestmodseq,
        &result->highestmodseq);
    return result->status;
}

int mail_mailbox_search(const MailMailboxRequest *r, const char *query,
    MailMessage *messages, size_t capacity, size_t *count, char *error, size_t error_size)
{
    if (count) *count = 0;
    if (!valid(r) || !query) return -1;
    return network_imap_search_mailbox_cancelable(r->account, r->username, r->secret,
        r->oauth2, r->mailbox, query, messages, capacity, count, error, error_size, r->cancel);
}

int mail_mailbox_read(const MailMailboxRequest *r, unsigned long uid,
    MailMessage *message, char **body, size_t *length, char *error, size_t error_size)
{
    if (body) *body = NULL;
    if (length) *length = 0;
    if (!valid(r)) return -1;
    return network_imap_fetch_message_full_cancelable(r->account, r->username, r->secret,
        r->oauth2, r->mailbox, uid, message, body, length, error, error_size, r->cancel);
}

int mail_mailbox_load(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, MailSnapshot *snapshot)
{
    if (!snapshot) return -1;
    *snapshot = (MailSnapshot){0};
    snapshot->status = storage_messages_load_checkpoint_modseq(db, email, mailbox, messages, capacity,
        &snapshot->count, &snapshot->uidvalidity, &snapshot->uidnext,
        &snapshot->highestmodseq);
    if (snapshot->status == 0 && messages != NULL)
        for (size_t i = 0; i < snapshot->count && i < capacity; ++i)
            network_sanitize_display_text(messages[i].body);
    return snapshot->status;
}

int mail_mailbox_publish(sqlite3 *db, const char *email, const char *mailbox,
    const MailMessage *messages, const MailSnapshot *snapshot)
{
    if (!snapshot || snapshot->status != MAIL_SYNC_COMPLETE || !snapshot->uidvalidity) return -1;
    return storage_messages_save_checkpoint_modseq(db, email, mailbox, snapshot->uidvalidity,
        messages, snapshot->count, snapshot->uidnext, snapshot->highestmodseq);
}

int mail_mailbox_fallback(const MailMessage *cached, const MailSnapshot *previous,
    MailMessage *messages, size_t capacity, MailSnapshot *result)
{
    if (!cached || !previous || !messages || !result || !previous->uidvalidity ||
        previous->status != MAIL_SYNC_COMPLETE || !capacity) return -1;
    *result = *previous;
    if (result->count > capacity) result->count = capacity;
    memcpy(messages, cached, result->count * sizeof(*messages));
    return 0;
}

int mail_mailbox_load_recent(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, size_t *count, unsigned long *uidvalidity)
{
    if (!count || !uidvalidity) return -1;
    MailSnapshot snapshot;
    int result = mail_mailbox_load(db, email, mailbox, messages, capacity, &snapshot);
    *count = snapshot.count;
    *uidvalidity = snapshot.uidvalidity;
    return result;
}
