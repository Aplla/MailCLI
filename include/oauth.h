#ifndef MAILCLI_OAUTH_H
#define MAILCLI_OAUTH_H
#include "storage.h"
#include <stddef.h>
int oauth_authorize(sqlite3 *db, const Account *account, char *access_token,
                    size_t token_capacity, char *error, size_t error_capacity);
int oauth_authorize_with_client_secret(sqlite3 *db, const Account *account,
                    const char *client_secret_override, char *access_token,
                    size_t token_capacity, char *error, size_t error_capacity);
void oauth_forget(const char *email);
int oauth_set_client_secret(const char *email, const char *secret);
int oauth_password_load(const char *email, char *password, size_t capacity);
int oauth_password_store(const char *email, const char *password);
int oauth_login_mode_load(const char *email, char *mode, size_t capacity);
int oauth_login_mode_store(const char *email, const char *mode);
int oauth_has_refresh_token(const char *email);
int oauth_has_client_secret(const char *email);
int oauth_client_secret_configured(const char *email);
int oauth_credential_export(const char *email, const char *kind, char *value, size_t capacity);
int oauth_credential_import(const char *email, const char *kind, const char *value);
const char *oauth_last_secret_store_error(void);
void oauth_clear_session_cache(void);
#endif
