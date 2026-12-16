#ifndef MAILCLI_STORAGE_H
#define MAILCLI_STORAGE_H

#include <sqlite3.h>
#include <stddef.h>
#include "provider.h"

#define MAILCLI_INBOX_LIMIT 300
#define MAILCLI_ACCOUNT_LIMIT 64
#define MAILCLI_MESSAGE_BODY_LIMIT 4096

typedef enum {
    MAIL_CATEGORY_PRIMARY = 0,
    MAIL_CATEGORY_SOCIAL = 1,
    MAIL_CATEGORY_PROMOTIONS = 2,
    MAIL_CATEGORY_UPDATES = 3,
    MAIL_CATEGORY_FORUMS = 4,
    MAIL_CATEGORY_PURCHASES = 5,
    MAIL_CATEGORY_UNKNOWN = -1
} MailCategory;

typedef struct {
    unsigned long uid;
    char from[192];
    char subject[256];
    char date[64];
    char body[MAILCLI_MESSAGE_BODY_LIMIT];
    int is_read;
    int is_starred;
    MailCategory category;
    char message_id[256];
} MailMessage;

typedef struct {
    const char *email;
    const char *display_name;
    const char *imap_host;
    int imap_port;
    const char *smtp_host;
    int smtp_port;
    MailProvider provider;
    MailSecurity imap_security;
    MailSecurity smtp_security;
    const char *tls_ca_file;
    const char *oauth_client_id;
} Account;

int storage_open(sqlite3 **db, const char *path);
const char *storage_last_error(void);
#ifdef MAILCLI_TESTING
void storage_test_apply_key(sqlite3 *db);
void storage_test_cache_flow(const char *passphrase, int stop_migration);
#endif
int storage_account_add(sqlite3 *db, const Account *account);
int storage_account_remove(sqlite3 *db, const char *email);
int storage_account_set_ca_file(sqlite3 *db, const char *email, const char *ca_file);
int storage_account_set_oauth_client(sqlite3 *db, const char *email, const char *client_id);
int storage_account_set_provider(sqlite3 *db, const char *email, MailProvider provider);
int storage_accounts_print(sqlite3 *db);
int storage_account_count(sqlite3 *db, int *count);
int storage_accounts_load(sqlite3 *db, char emails[][256], size_t capacity, size_t *count);
int storage_account_get(sqlite3 *db, const char *email, Account *account,
                        char *email_buf, size_t email_size, char *imap_host_buf, size_t imap_host_size,
                        char *smtp_host_buf, size_t smtp_host_size,
                        char *tls_ca_file_buf, size_t tls_ca_file_size,
                        char *oauth_client_id_buf, size_t oauth_client_id_size);
int storage_messages_save_recent(sqlite3 *db, const char *email, unsigned long uidvalidity,
                                 const MailMessage *messages, size_t message_count);
int storage_messages_save_recent_mailbox(sqlite3 *db, const char *email, const char *mailbox,
                                         unsigned long uidvalidity,
                                         const MailMessage *messages, size_t message_count);
int storage_messages_load_recent(sqlite3 *db, const char *email,
                                 MailMessage *messages, size_t capacity,
                                 size_t *message_count, unsigned long *uidvalidity);
/* Search cached messages with an FTS5 phrase query. Results are scoped to the
 * exact account and mailbox and ordered by relevance, then newest UID. */
int storage_messages_search_local(sqlite3 *db, const char *email, const char *mailbox,
                                  const char *query, MailMessage *messages,
                                  size_t capacity, size_t *message_count);
int storage_messages_load_recent_mailbox(sqlite3 *db, const char *email, const char *mailbox,
                                         MailMessage *messages, size_t capacity,
                                         size_t *message_count, unsigned long *uidvalidity);
int storage_mailboxes_load_cached(sqlite3 *db, const char *email,
                                  char mailboxes[][256], size_t capacity, size_t *count);
int storage_draft_save(sqlite3 *db, const char *email, const char *recipient,
                       const char *subject, const char *body, const char *in_reply_to,
                       const char *attachment_path);
int storage_draft_load(sqlite3 *db, const char *email, char *recipient, size_t recipient_size,
                       char *subject, size_t subject_size, char *body, size_t body_size,
                       char *in_reply_to, size_t in_reply_to_size,
                       char *attachment_path, size_t attachment_path_size);
int storage_draft_delete(sqlite3 *db, const char *email);
int storage_contact_save(sqlite3 *db, const char *account_email, const char *contact_email);
int storage_contacts_recent(sqlite3 *db, const char *account_email,
                            char contacts[][256], size_t capacity, size_t *count);
int storage_feature_save(sqlite3 *db, const char *email, const char *kind, const char *name,
                         const char *value1, const char *value2,
                         const char *value3, const char *value4);
int storage_feature_load(sqlite3 *db, const char *email, const char *kind, const char *name,
                         char *value1, size_t value1_size, char *value2, size_t value2_size,
                         char *value3, size_t value3_size, char *value4, size_t value4_size);
int storage_feature_list(sqlite3 *db, const char *email, const char *kind,
                         char names[][256], size_t capacity, size_t *count);
int storage_feature_delete(sqlite3 *db, const char *email, const char *kind, const char *name);
const char *storage_default_path(void);

/* Checkpoint and snapshot are written in the same transaction. Zero UIDNEXT
 * disables incremental discovery (legacy cache or unsupported server). */
int storage_messages_save_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
    unsigned long uidvalidity, const MailMessage *messages, size_t count, unsigned long uidnext);
int storage_messages_save_checkpoint_modseq(sqlite3 *db, const char *email, const char *mailbox,
    unsigned long uidvalidity, const MailMessage *messages, size_t count,
    unsigned long uidnext, unsigned long highestmodseq);
int storage_messages_load_checkpoint(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, size_t *count, unsigned long *uidvalidity,
    unsigned long *uidnext);
int storage_messages_load_checkpoint_modseq(sqlite3 *db, const char *email, const char *mailbox,
    MailMessage *messages, size_t capacity, size_t *count, unsigned long *uidvalidity,
    unsigned long *uidnext, unsigned long *highestmodseq);
#endif
