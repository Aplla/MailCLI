#ifndef MAILCLI_PROVIDER_H
#define MAILCLI_PROVIDER_H

#include <stddef.h>

typedef enum {
    MAIL_SECURITY_IMPLICIT_TLS = 1,
    MAIL_SECURITY_STARTTLS = 2,
    MAIL_SECURITY_RESERVED = 3
} MailSecurity;

typedef enum {
    MAIL_PROVIDER_CUSTOM = 0,
    MAIL_PROVIDER_GMAIL,
    MAIL_PROVIDER_OUTLOOK,
    MAIL_PROVIDER_ICLOUD,
    MAIL_PROVIDER_YAHOO,
    MAIL_PROVIDER_PROTON_UNSUPPORTED,
    MAIL_PROVIDER_AOL,
    MAIL_PROVIDER_FASTMAIL,
    MAIL_PROVIDER_GMX,
    MAIL_PROVIDER_YANDEX,
    MAIL_PROVIDER_ZOHO
} MailProvider;

typedef enum {
    MAIL_USERNAME_EMAIL = 0,
    MAIL_USERNAME_LOCAL_PART
} MailUsernameRule;

typedef struct {
    MailProvider provider;
    const char *name;
    const char *imap_host;
    int imap_port;
    MailSecurity imap_security;
    const char *smtp_host;
    int smtp_port;
    MailSecurity smtp_security;
    MailUsernameRule imap_username_rule;
    MailUsernameRule smtp_username_rule;
    const char *login_note;
} ProviderProfile;

int provider_detect(const char *email, ProviderProfile *profile);
int provider_valid_email(const char *email);
int provider_valid_host(const char *host);
const char *provider_name(MailProvider provider);
int provider_default_username(MailProvider provider, const char *email, int smtp,
                              char *buffer, size_t buffer_size);

#endif
