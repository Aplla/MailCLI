#include "application.h"

#include <assert.h>
#include <string.h>

void test_application_use_case_validation(void)
{
    char error[128] = {0};
    MailSendRequest invalid_send = {0};
    assert(mail_application_send(&invalid_send, error, sizeof(error)) != 0);
    assert(strstr(error, "Invalid message send request") != NULL);

    error[0] = '\0';
    assert(mail_application_apply_action(NULL, "user", "secret", 0,
        "INBOX", 1, MAIL_ACTION_MARK_READ, error, sizeof(error)) != 0);
    assert(strstr(error, "Invalid message action request") != NULL);

    Account account = {0};
    error[0] = '\0';
    assert(mail_application_apply_action(&account, "user", "secret", 0,
        "INBOX", 0, MAIL_ACTION_MARK_READ, error, sizeof(error)) != 0);
    assert(strstr(error, "Invalid message action request") != NULL);

    error[0] = '\0';
    size_t count = 0;
    assert(mail_application_list_mailboxes(&account, "user", "secret", 0,
        NULL, 0, &count, error, sizeof(error), NULL) != 0);
    assert(strstr(error, "Invalid mailbox list request") != NULL);
}
