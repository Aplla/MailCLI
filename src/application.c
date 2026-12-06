#include "application.h"

#include <stdio.h>

static void set_error(char *error, size_t error_size, const char *message)
{
    if (error != NULL && error_size > 0)
        (void)snprintf(error, error_size, "%s", message);
}

int mail_application_send(const MailSendRequest *request,
                          char *error, size_t error_size)
{
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (request == NULL || request->account == NULL || request->username == NULL ||
        request->username[0] == '\0' || request->secret == NULL || request->secret[0] == '\0' ||
        request->recipient == NULL || request->recipient[0] == '\0' ||
        request->subject == NULL || request->body == NULL) {
        set_error(error, error_size, "Invalid message send request.");
        return -1;
    }
    return network_smtp_send_full_cancelable(request->account, request->username, request->secret,
        request->oauth2, request->recipient, request->subject, request->body,
        request->in_reply_to, request->attachment, error, error_size,
        request->cancel_requested);
}

int mail_application_apply_action(const Account *account, const char *username,
                                  const char *secret, int oauth2,
                                  const char *mailbox, unsigned long uid,
                                  MailMessageAction action,
                                  char *error, size_t error_size)
{
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || username == NULL || username[0] == '\0' ||
        secret == NULL || secret[0] == '\0' || mailbox == NULL || mailbox[0] == '\0' ||
        uid == 0 || action < MAIL_ACTION_MARK_READ || action > MAIL_ACTION_ARCHIVE) {
        set_error(error, error_size, "Invalid message action request.");
        return -1;
    }
    return network_imap_message_action_mailbox(account, username, secret, oauth2,
        mailbox, uid, action, error, error_size);
}

int mail_application_list_mailboxes(const Account *account, const char *username,
                                    const char *secret, int oauth2,
                                    char mailboxes[][256], size_t capacity,
                                    size_t *count, char *error, size_t error_size,
                                    atomic_bool *cancel_requested)
{
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || username == NULL || username[0] == '\0' ||
        secret == NULL || secret[0] == '\0' || mailboxes == NULL ||
        capacity == 0 || count == NULL) {
        set_error(error, error_size, "Invalid mailbox list request.");
        return -1;
    }
    return network_imap_list_mailboxes_cancelable(account, username, secret,
        oauth2, mailboxes, capacity, count, error, error_size, cancel_requested);
}
