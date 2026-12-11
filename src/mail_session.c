#include "mail_session.h"
#include <string.h>
#include <strings.h>
void mail_session_copy(MailSession *destination, const MailSession *source)
{
    *destination = *source;
    destination->account.email = destination->email;
    destination->account.display_name = destination->email;
    destination->account.imap_host = destination->imap_host;
    destination->account.smtp_host = destination->smtp_host;
    destination->account.tls_ca_file = destination->ca_file;
    destination->account.oauth_client_id = destination->oauth_client_id;
}
int mail_mailbox_equal(const char *left, const char *right)
{
    if (!left || !right) return 0;
    return strcmp(left, right) == 0 ||
        (strcasecmp(left, "INBOX") == 0 && strcasecmp(right, "INBOX") == 0);
}
