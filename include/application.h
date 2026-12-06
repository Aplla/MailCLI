#ifndef MAILCLI_APPLICATION_H
#define MAILCLI_APPLICATION_H

#include "network.h"

typedef struct {
    const Account *account;
    const char *username;
    const char *secret;
    int oauth2;
    const char *recipient;
    const char *subject;
    const char *body;
    const char *in_reply_to;
    const char *attachment;
    atomic_bool *cancel_requested;
} MailSendRequest;

/* Shared application use cases used by the CLI and the TUI. */
int mail_application_send(const MailSendRequest *request,
                          char *error, size_t error_size);
int mail_application_apply_action(const Account *account, const char *username,
                                  const char *secret, int oauth2,
                                  const char *mailbox, unsigned long uid,
                                  MailMessageAction action,
                                  char *error, size_t error_size);
int mail_application_list_mailboxes(const Account *account, const char *username,
                                    const char *secret, int oauth2,
                                    char mailboxes[][256], size_t capacity,
                                    size_t *count, char *error, size_t error_size,
                                    atomic_bool *cancel_requested);

#endif
