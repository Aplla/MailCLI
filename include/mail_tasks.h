#ifndef MAILCLI_MAIL_TASKS_H
#define MAILCLI_MAIL_TASKS_H
#include "mail_session.h"
#include "task_queue.h"
#include "application.h"
#include <pthread.h>
/* Interface-owned payloads. Worker publishes done under mutex. Owner joins
 * before inspecting results or wiping secrets; each payload carries its own
 * account and mailbox. No callback calls ncurses or SQLite. */


typedef struct {
    int status;
    size_t count;
    unsigned long uidvalidity;
    unsigned long uidnext;
    unsigned long highestmodseq;
    char error[256];
    MailMessage messages[MAILCLI_INBOX_LIMIT];
} InboxSyncResult;

typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    int active;
    int done;
    int discard_result;
    atomic_bool cancel_requested;
    char owner_email[256];
    char mailbox[256];
    MailSession session;
    MailMessage cached_messages[MAILCLI_INBOX_LIMIT];
    size_t cached_count;
    unsigned long cached_uidvalidity;
    unsigned long cached_uidnext;
    unsigned long cached_highestmodseq;
    InboxSyncResult result;
} InboxSyncTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int discard_result;
    char owner_email[256];
    char mailbox[256];
    char query[128];
    MailSession session;
    int status;
    size_t count;
    char error[256];
    MailMessage messages[MAILCLI_INBOX_LIMIT];
} InboxSearchTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int status;
    unsigned long uid;
    char mailbox[256];
    MailSession session;
    MailMessage message;
    char *body;
    size_t body_length;
    char error[256];
} MessageFetchTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int discard_result;
    MailSession session;
    char owner_email[256];
    char mailbox[256];
    unsigned long uids[MAILCLI_INBOX_LIMIT];
    size_t uid_count;
    unsigned long changed_uids[MAILCLI_INBOX_LIMIT];
    size_t changed_count;
    MailMessageAction action;
    int remove_items;
    int status;
    char error[256];
} InboxActionTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int status;
    MailSession session;
    char mailbox[256];
    char directory[512];
    unsigned long uid;
    char filenames[16][256];
    size_t count;
    char error[256];
} AttachmentDownloadTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int status;
    MailSession session;
    char recipient[256];
    char subject[513];
    char body[8193];
    char in_reply_to[256];
    char attachment[512];
    char schedule_id[256];
    char sent_mailbox[256];
    char error[256];
} SmtpSendTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int status;
    MailSession session;
    char mailbox[256];
    char directory[512];
    unsigned long uid;
    char filename[128];
    char error[256];
} EmlExportTask;


typedef struct {
    MailTask *thread;
    pthread_mutex_t mutex;
    atomic_bool cancel_requested;
    int active;
    int done;
    int discard_result;
    char owner_email[256];
    MailSession session;
    char mailboxes[64][256];
    size_t count;
    int status;
    char error[256];
} MailboxListTask;



void *message_fetch_worker(void *context);
void *attachment_download_worker(void *context);
void *eml_export_worker(void *context);
void *smtp_send_worker(void *context);
void *inbox_sync_worker(void *context);
void *inbox_action_worker(void *context);
void *mailbox_list_worker(void *context);
void *inbox_search_worker(void *context);
#endif
