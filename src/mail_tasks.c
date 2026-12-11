#include "mail_tasks.h"
#include "mailbox_service.h"
#include <string.h>

void *message_fetch_worker(void *context)
{
    MessageFetchTask *task = context;
    MailMailboxRequest request = {&task->session.account, task->session.imap_username,
        task->session.secret, task->mailbox, task->session.oauth2, &task->cancel_requested};
    task->status = mail_mailbox_read(&request, task->uid, &task->message,
        &task->body, &task->body_length, task->error, sizeof(task->error));
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *attachment_download_worker(void *context)
{
    AttachmentDownloadTask *task = context;
    task->status = network_imap_download_attachments_cancelable(&task->session.account,
        task->session.imap_username, task->session.secret, task->session.oauth2,
        task->mailbox, task->uid, task->directory, task->filenames, 16,
        &task->count, task->error, sizeof(task->error), &task->cancel_requested);
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *eml_export_worker(void *context)
{
    EmlExportTask *task = context;
    task->status = network_imap_export_message_eml_cancelable(&task->session.account,
        task->session.imap_username, task->session.secret, task->session.oauth2,
        task->mailbox, task->uid, task->directory, task->filename,
        sizeof(task->filename), task->error, sizeof(task->error), &task->cancel_requested);
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *smtp_send_worker(void *context)
{
    SmtpSendTask *task = context;
    MailSendRequest request = {.account = &task->session.account,
        .username = task->session.smtp_username, .secret = task->session.secret,
        .oauth2 = task->session.oauth2, .recipient = task->recipient,
        .subject = task->subject, .body = task->body,
        .in_reply_to = task->in_reply_to,
        .attachment = task->attachment[0] != '\0' ? task->attachment : NULL,
        .cancel_requested = &task->cancel_requested, .sent_mailbox = task->sent_mailbox};
    task->status = mail_application_send(&request, task->error, sizeof(task->error));
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *inbox_sync_worker(void *context)
{
    InboxSyncTask *task = context;
    MailMailboxRequest request = {&task->session.account, task->session.imap_username,
        task->session.secret, task->mailbox, task->session.oauth2, &task->cancel_requested};
    MailSnapshot previous = {.count = task->cached_count, .uidvalidity = task->cached_uidvalidity,
        .uidnext = task->cached_uidnext, .highestmodseq = task->cached_highestmodseq}, result;
    task->result.status = mail_mailbox_sync(&request, task->cached_messages, &previous,
        task->result.messages, MAILCLI_INBOX_LIMIT, &result);
    task->result.count = result.count;
    task->result.uidvalidity = result.uidvalidity;
    task->result.uidnext = result.uidnext;
    task->result.highestmodseq = result.highestmodseq;
    memcpy(task->result.error, result.error, sizeof(result.error));
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *inbox_action_worker(void *context)
{
    InboxActionTask *task = context;
    task->changed_count = 0;
    for (size_t i = 0; i < task->uid_count; ++i) {
        if (atomic_load(&task->cancel_requested)) break;
        if (mail_application_apply_action_cancelable(&task->session.account,
                task->session.imap_username, task->session.secret, task->session.oauth2,
                task->mailbox, task->uids[i], task->action,
                task->error, sizeof(task->error), &task->cancel_requested) == 0)
            task->changed_uids[task->changed_count++] = task->uids[i];
    }
    task->status = task->changed_count > 0 ? 0 : -1;
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *mailbox_list_worker(void *context)
{
    MailboxListTask *task = context;
    task->status = mail_application_list_mailboxes(&task->session.account,
        task->session.imap_username, task->session.secret, task->session.oauth2,
        task->mailboxes, 64, &task->count, task->error, sizeof(task->error),
        &task->cancel_requested);
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}

void *inbox_search_worker(void *context)
{
    InboxSearchTask *task = context;
    MailMailboxRequest request = {&task->session.account, task->session.imap_username,
        task->session.secret, task->mailbox, task->session.oauth2, &task->cancel_requested};
    task->status = mail_mailbox_search(&request, task->query, task->messages, MAILCLI_INBOX_LIMIT,
        &task->count, task->error, sizeof(task->error));
    (void)pthread_mutex_lock(&task->mutex);
    task->done = 1;
    (void)pthread_mutex_unlock(&task->mutex);
    return NULL;
}
