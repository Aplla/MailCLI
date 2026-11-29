#include "provider.h"

#include <assert.h>
#include <string.h>

void test_provider_detection(void)
{
    ProviderProfile profile;
    char username[256];
    assert(provider_detect("user@gmail.com", &profile) == 1);
    assert(profile.provider == MAIL_PROVIDER_GMAIL);
    assert(strcmp(profile.imap_host, "imap.gmail.com") == 0);
    assert(profile.imap_port == 993 && profile.smtp_port == 465);
    assert(provider_detect("person@Hotmail.com", &profile) == 1);
    assert(profile.provider == MAIL_PROVIDER_OUTLOOK);
    assert(profile.smtp_port == 587 && profile.smtp_security == MAIL_SECURITY_STARTTLS);
    assert(provider_detect("user@icloud.com", &profile) == 1);
    assert(profile.provider == MAIL_PROVIDER_ICLOUD);
    assert(profile.imap_port == 993 && profile.smtp_port == 587);
    assert(profile.imap_username_rule == MAIL_USERNAME_LOCAL_PART);
    assert(provider_default_username(profile.provider, "person@icloud.com", 0, username, sizeof(username)) == 0);
    assert(strcmp(username, "person") == 0);
    assert(provider_default_username(profile.provider, "person@icloud.com", 1, username, sizeof(username)) == 0);
    assert(strcmp(username, "person@icloud.com") == 0);
    assert(provider_detect("user@pm.me", &profile) == 0);
    assert(profile.provider == MAIL_PROVIDER_PROTON_UNSUPPORTED);
    assert(provider_detect("user@aol.com", &profile) == 1 && profile.provider == MAIL_PROVIDER_AOL);
    assert(strcmp(profile.imap_host, "imap.aol.com") == 0 && profile.smtp_port == 465);
    assert(provider_detect("user@fastmail.fm", &profile) == 1 && profile.provider == MAIL_PROVIDER_FASTMAIL);
    assert(strcmp(profile.imap_host, "imap.fastmail.com") == 0 && profile.imap_port == 993);
    assert(provider_detect("user@gmx.com", &profile) == 1 && profile.provider == MAIL_PROVIDER_GMX);
    assert(profile.smtp_port == 587 && profile.smtp_security == MAIL_SECURITY_STARTTLS);
    assert(provider_detect("person@yandex.com", &profile) == 1 && profile.provider == MAIL_PROVIDER_YANDEX);
    assert(profile.imap_username_rule == MAIL_USERNAME_LOCAL_PART);
    assert(provider_default_username(profile.provider, "person@yandex.com", 1, username, sizeof(username)) == 0);
    assert(strcmp(username, "person") == 0);
    assert(provider_detect("user@zoho.com", &profile) == 1 && profile.provider == MAIL_PROVIDER_ZOHO);
    assert(strcmp(profile.imap_host, "imap.zoho.com") == 0 && profile.smtp_port == 465);
    assert(provider_detect("user@my-school.example", &profile) == 0);
    assert(profile.provider == MAIL_PROVIDER_CUSTOM);
    assert(provider_detect("invalid-address", &profile) < 0);
    assert(provider_detect("a@@gmail.com", &profile) < 0);
}
