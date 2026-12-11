#ifndef MAILCLI_MAIL_SESSION_H
#define MAILCLI_MAIL_SESSION_H
#include "storage.h"
#include <time.h>
/* Value-owned account/credential snapshot; copy only through mail_session_copy. */
typedef struct {
    int active;
    int oauth2;
    int offline;
    Account account;
    char email[256];
    char imap_host[256];
    char smtp_host[256];
    char ca_file[512];
    char oauth_client_id[513];
    char imap_username[256];
    char smtp_username[256];
    char secret[4096];
    time_t oauth_access_valid_until;
} MailSession;
void mail_session_copy(MailSession *destination, const MailSession *source);
int mail_mailbox_equal(const char *left, const char *right);
#endif
