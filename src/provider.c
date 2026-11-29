#include "provider.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    const char *domain;
    MailProvider provider;
} DomainProvider;

static const DomainProvider domains[] = {
    {"gmail.com", MAIL_PROVIDER_GMAIL}, {"googlemail.com", MAIL_PROVIDER_GMAIL},
    {"outlook.com", MAIL_PROVIDER_OUTLOOK}, {"hotmail.com", MAIL_PROVIDER_OUTLOOK},
    {"live.com", MAIL_PROVIDER_OUTLOOK}, {"msn.com", MAIL_PROVIDER_OUTLOOK},
    {"icloud.com", MAIL_PROVIDER_ICLOUD}, {"me.com", MAIL_PROVIDER_ICLOUD},
    {"mac.com", MAIL_PROVIDER_ICLOUD},
    {"yahoo.com", MAIL_PROVIDER_YAHOO}, {"yahoo.co.uk", MAIL_PROVIDER_YAHOO},
    {"yahoo.ca", MAIL_PROVIDER_YAHOO}, {"yahoo.com.au", MAIL_PROVIDER_YAHOO},
    {"yahoo.de", MAIL_PROVIDER_YAHOO}, {"yahoo.fr", MAIL_PROVIDER_YAHOO},
    {"yahoo.it", MAIL_PROVIDER_YAHOO}, {"yahoo.es", MAIL_PROVIDER_YAHOO},
    {"ymail.com", MAIL_PROVIDER_YAHOO},
    {"rocketmail.com", MAIL_PROVIDER_YAHOO},
    {"proton.me", MAIL_PROVIDER_PROTON_UNSUPPORTED}, {"protonmail.com", MAIL_PROVIDER_PROTON_UNSUPPORTED},
    {"protonmail.ch", MAIL_PROVIDER_PROTON_UNSUPPORTED}, {"pm.me", MAIL_PROVIDER_PROTON_UNSUPPORTED},
    {"aol.com", MAIL_PROVIDER_AOL},
    {"fastmail.com", MAIL_PROVIDER_FASTMAIL}, {"fastmail.fm", MAIL_PROVIDER_FASTMAIL},
    {"gmx.com", MAIL_PROVIDER_GMX},
    {"yandex.com", MAIL_PROVIDER_YANDEX},
    {"zoho.com", MAIL_PROVIDER_ZOHO}, {"zohomail.com", MAIL_PROVIDER_ZOHO}
};

const char *provider_name(MailProvider provider)
{
    switch (provider) {
    case MAIL_PROVIDER_GMAIL: return "Gmail / Googlemail";
    case MAIL_PROVIDER_OUTLOOK: return "Outlook.com / Hotmail";
    case MAIL_PROVIDER_ICLOUD: return "iCloud Mail";
    case MAIL_PROVIDER_YAHOO: return "Yahoo Mail";
    case MAIL_PROVIDER_PROTON_UNSUPPORTED: return "Proton Mail (sem IMAP direto)";
    case MAIL_PROVIDER_AOL: return "AOL Mail";
    case MAIL_PROVIDER_FASTMAIL: return "Fastmail";
    case MAIL_PROVIDER_GMX: return "GMX";
    case MAIL_PROVIDER_YANDEX: return "Yandex Mail";
    case MAIL_PROVIDER_ZOHO: return "Zoho Mail pessoal";
    default: return "Outro provedor";
    }
}

static int equal_ascii_case(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) return 0;
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

int provider_detect(const char *email, ProviderProfile *profile)
{
    const char *at;
    const char *cursor;
    size_t index;
    if (email == NULL || profile == NULL || (at = strchr(email, '@')) == NULL || at == email || at[1] == '\0' ||
        strchr(at + 1, '@') != NULL) return -1;
    for (cursor = email; *cursor != '\0'; cursor++)
        if (isspace((unsigned char)*cursor) || (unsigned char)*cursor < 0x21) return -1;
    memset(profile, 0, sizeof(*profile));
    for (index = 0; index < sizeof(domains) / sizeof(domains[0]); index++) {
        if (equal_ascii_case(at + 1, domains[index].domain)) {
            profile->provider = domains[index].provider;
            break;
        }
    }
    profile->name = provider_name(profile->provider);
    profile->imap_security = MAIL_SECURITY_IMPLICIT_TLS;
    profile->smtp_security = MAIL_SECURITY_IMPLICIT_TLS;
    profile->imap_username_rule = MAIL_USERNAME_EMAIL;
    profile->smtp_username_rule = MAIL_USERNAME_EMAIL;
    switch (profile->provider) {
    case MAIL_PROVIDER_PROTON_UNSUPPORTED:
        profile->login_note = "Proton Mail não oferece IMAP/SMTP direto com OAuth; mailcli não usa Proton Bridge.";
        return 0;
    case MAIL_PROVIDER_GMAIL:
        profile->imap_host = "imap.gmail.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.gmail.com"; profile->smtp_port = 465;
        profile->login_note = "Pode exigir OAuth2 ou senha de app.";
        break;
    case MAIL_PROVIDER_OUTLOOK:
        profile->imap_host = "outlook.office365.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp-mail.outlook.com"; profile->smtp_port = 587;
        profile->smtp_security = MAIL_SECURITY_STARTTLS;
        profile->login_note = "OAuth2 necessário; talvez precise habilitar IMAP.";
        break;
    case MAIL_PROVIDER_ICLOUD:
        profile->imap_host = "imap.mail.me.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.mail.me.com"; profile->smtp_port = 587;
        profile->smtp_security = MAIL_SECURITY_STARTTLS;
        profile->imap_username_rule = MAIL_USERNAME_LOCAL_PART;
        profile->login_note = "Use uma senha específica de app da Apple.";
        break;
    case MAIL_PROVIDER_YAHOO:
        profile->imap_host = "imap.mail.yahoo.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.mail.yahoo.com"; profile->smtp_port = 465;
        profile->login_note = "Senha de app pode ser necessária.";
        break;
    case MAIL_PROVIDER_AOL:
        profile->imap_host = "imap.aol.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.aol.com"; profile->smtp_port = 465;
        profile->login_note = "Pode exigir uma senha de app.";
        break;
    case MAIL_PROVIDER_FASTMAIL:
        profile->imap_host = "imap.fastmail.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.fastmail.com"; profile->smtp_port = 465;
        profile->login_note = "Requer plano IMAP/SMTP e senha de app.";
        break;
    case MAIL_PROVIDER_GMX:
        profile->imap_host = "imap.gmx.com"; profile->imap_port = 993;
        profile->smtp_host = "mail.gmx.com"; profile->smtp_port = 587;
        profile->smtp_security = MAIL_SECURITY_STARTTLS;
        profile->login_note = "Pode exigir ativar acesso IMAP nas configurações.";
        break;
    case MAIL_PROVIDER_YANDEX:
        profile->imap_host = "imap.yandex.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.yandex.com"; profile->smtp_port = 465;
        profile->imap_username_rule = MAIL_USERNAME_LOCAL_PART;
        profile->smtp_username_rule = MAIL_USERNAME_LOCAL_PART;
        profile->login_note = "Ative IMAP; use uma senha de app.";
        break;
    case MAIL_PROVIDER_ZOHO:
        profile->imap_host = "imap.zoho.com"; profile->imap_port = 993;
        profile->smtp_host = "smtp.zoho.com"; profile->smtp_port = 465;
        profile->login_note = "Perfil pessoal; Zoho corporativo usa outros servidores.";
        break;
    default:
        profile->provider = MAIL_PROVIDER_CUSTOM;
        profile->login_note = "Servidor e modo de autenticação precisam ser informados pelo provedor.";
        return 0;
    }
    return 1;
}

int provider_default_username(MailProvider provider, const char *email, int smtp,
                              char *buffer, size_t buffer_size)
{
    const char *username = email;
    size_t length;
    ProviderProfile profile;
    MailUsernameRule rule = MAIL_USERNAME_EMAIL;
    const char *at;

    if (email == NULL || buffer == NULL || buffer_size == 0) return -1;
    if (provider_detect(email, &profile) > 0 && profile.provider == provider)
        rule = smtp ? profile.smtp_username_rule : profile.imap_username_rule;
    if (rule == MAIL_USERNAME_LOCAL_PART && (at = strchr(email, '@')) != NULL)
        length = (size_t)(at - email);
    else
        length = strlen(username);
    if (length >= buffer_size) return -1;
    memcpy(buffer, username, length);
    buffer[length] = '\0';
    return 0;
}
