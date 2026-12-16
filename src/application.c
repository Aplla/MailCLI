#include "application.h"
#include "i18n.h"

#include <stdio.h>
#include <string.h>

const char *mail_application_body_availability(const MailMessage *message)
{
    if (message == NULL || message->body[0] == '\0') return "empty_or_unavailable";
    return strlen(message->body) >= sizeof(message->body) - 1
        ? "limit_reached" : "preview";
}

int mail_application_sent_mailbox(sqlite3 *db, const char *email, char mailbox[256])
{
    if (db == NULL || email == NULL || mailbox == NULL) return -1;
    char unused[3][2];
    mailbox[0] = '\0';
    int result = storage_feature_load(db, email, "preferences", "sent-mailbox",
        mailbox, 256, unused[0], 2, unused[1], 2, unused[2], 2);
    if (result == 1) return 0; /* No preference: provider-managed copy. */
    if (result != 0 || strpbrk(mailbox, "\r\n") != NULL) return -1;
    return 0;
}

static void set_error(char *error, size_t error_size, const char *message)
{
    if (error != NULL && error_size > 0)
        (void)snprintf(error, error_size, "%s", _(message));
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
    char imap_username[256];
    if (provider_default_username(request->account->provider, request->account->email,
            0, imap_username, sizeof(imap_username)) != 0) {
        set_error(error, error_size, "Invalid IMAP username.");
        return -1;
    }
    return network_smtp_send_with_copy(request->account, request->username, request->secret,
        request->oauth2, request->recipient, request->subject, request->body,
        request->in_reply_to, request->attachment, error, error_size,
        request->cancel_requested, imap_username, request->sent_mailbox);
}

int mail_application_apply_action(const Account *account, const char *username,
                                  const char *secret, int oauth2,
                                  const char *mailbox, unsigned long uid,
                                  MailMessageAction action,
                                  char *error, size_t error_size)
{
    return mail_application_apply_action_cancelable(account, username, secret, oauth2,
        mailbox, uid, action, error, error_size, NULL);
}

int mail_application_apply_action_cancelable(const Account *account, const char *username,
                                  const char *secret, int oauth2,
                                  const char *mailbox, unsigned long uid,
                                  MailMessageAction action,
                                  char *error, size_t error_size, atomic_bool *cancel_requested)
{
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (account == NULL || username == NULL || username[0] == '\0' ||
        secret == NULL || secret[0] == '\0' || mailbox == NULL || mailbox[0] == '\0' ||
        uid == 0 || action < MAIL_ACTION_MARK_READ || action > MAIL_ACTION_ARCHIVE) {
        set_error(error, error_size, "Invalid message action request.");
        return -1;
    }
    return network_imap_message_action_mailbox_cancelable(account, username, secret, oauth2,
        mailbox, uid, action, error, error_size, cancel_requested);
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

int mail_application_discover_sent_mailbox(const Account *account, const char *username,
                                    const char *secret, int oauth2, char mailbox[256],
                                    char *error, size_t error_size)
{
    if (error != NULL && error_size > 0) error[0] = '\0';
    if (mailbox != NULL) mailbox[0] = '\0';
    if (account == NULL || username == NULL || username[0] == '\0' ||
        secret == NULL || secret[0] == '\0' || mailbox == NULL) {
        set_error(error, error_size, "Invalid Sent folder discovery request.");
        return -1;
    }
    return network_imap_find_sent_mailbox(account, username, secret, oauth2,
        mailbox, error, error_size);
}
