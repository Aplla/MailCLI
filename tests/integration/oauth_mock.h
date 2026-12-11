#ifndef MAILCLI_OAUTH_MOCK_H
#define MAILCLI_OAUTH_MOCK_H
#include <libsecret/secret.h>
#include <stdarg.h>
#include <curl/curl.h>

void oauth_test_services(const char *base, const char *ca, int (*browser)(const char *));
static char vault_refresh[4096];
static int vault_unavailable, vault_rotations;
static pthread_t browser_thread;
static int browser_started, browser_bad_state;
static char browser_callback[2048];

static const char *credential_kind(va_list args)
{
    const char *key, *kind = NULL;
    while ((key = va_arg(args, const char *)) != NULL) {
        const char *value = va_arg(args, const char *);
        if (strcmp(key, "kind") == 0) kind = value;
    }
    return kind;
}
char *__wrap_secret_password_lookup_sync(const SecretSchema *schema, GCancellable *cancel,
    GError **error, ...)
{
    (void)schema; (void)cancel; (void)error;
    va_list args; va_start(args, error);
    const char *kind = credential_kind(args); va_end(args);
    if (!vault_unavailable && kind && strcmp(kind, "refresh") == 0 && vault_refresh[0])
        return g_strdup(vault_refresh);
    return NULL;
}
gboolean __wrap_secret_password_store_sync(const SecretSchema *schema, const gchar *collection,
    const gchar *label, const gchar *password, GCancellable *cancel, GError **error, ...)
{
    (void)schema; (void)collection; (void)label; (void)cancel;
    va_list args; va_start(args, error);
    const char *kind = credential_kind(args); va_end(args);
    if (vault_unavailable) {
        if (error) *error = g_error_new_literal(G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN, "Synthetic vault unavailable");
        return FALSE;
    }
    if (kind && strcmp(kind, "refresh") == 0) {
        snprintf(vault_refresh, sizeof(vault_refresh), "%s", password);
        vault_rotations++;
    }
    return TRUE;
}
static void *send_browser_callback(void *unused)
{
    (void)unused;
    CURL *curl = curl_easy_init(); assert(curl);
    curl_easy_setopt(curl, CURLOPT_URL, browser_callback);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    /* Consume synthetic callback response silently. */
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    (void)curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    return NULL;
}
static char *query_value(CURL *curl, const char *url, const char *name)
{
    const char *p = strstr(url, name); assert(p); p += strlen(name);
    size_t n = strcspn(p, "&");
    return curl_easy_unescape(curl, p, (int)n, NULL);
}
static int mock_browser(const char *url)
{
    if (strstr(url, "yandex")) return 0;
    CURL *curl = curl_easy_init(); assert(curl);
    char *redirect = query_value(curl, url, "redirect_uri=");
    char *state = query_value(curl, url, "state=");
    assert(redirect && state && strstr(url, "code_challenge_method=S256"));
    char *escaped = curl_easy_escape(curl, browser_bad_state ? "incorrect" : state, 0); assert(escaped);
    snprintf(browser_callback, sizeof(browser_callback), "%s/?code=synthetic-code&state=%s", redirect, escaped);
    curl_free(redirect); curl_free(state); curl_free(escaped); curl_easy_cleanup(curl);
    assert(pthread_create(&browser_thread, NULL, send_browser_callback, NULL) == 0);
    browser_started = 1;
    return 0;
}
static int mock_code(void *context, char *code, size_t capacity)
{
    (void)context; snprintf(code, capacity, "synthetic-code"); return 0;
}
static void mock_notice(void *context, const char *notice)
{ (void)context; assert(notice && *notice); }

/* The HTTP server sees only generated credentials and returns fixed JSON. */
static void serve_oauth_http(SSL *ssl, int scenario, int request_index)
{
    char line[4096], body[8192] = {0};
    assert(ssl_read_line(ssl, line, sizeof(line)) > 0);
    int device = strstr(line, "POST /devicecode ") != NULL;
    assert(device || strstr(line, "POST /token "));
    size_t length = 0;
    while (ssl_read_line(ssl, line, sizeof(line)) > 0 && strcmp(line, "\r\n") != 0)
        if (strncasecmp(line, "Content-Length:", 15) == 0) length = strtoul(line + 15, NULL, 10);
    assert(length > 0 && length < sizeof(body));
    size_t used = 0;
    while (used < length) {
        int n = SSL_read(ssl, body + used, (int)(length - used)); assert(n > 0); used += (size_t)n;
    }
    assert(strstr(body, "client_id=synthetic-client"));
    const char *json = "{\"access_token\":\"synthetic-access\",\"refresh_token\":\"rotated-refresh\",\"expires_in\":120}";
    int status = 200;
    if (device) {
        assert(scenario == 3 && strstr(body, "offline_access"));
        json = "{\"device_code\":\"synthetic-device\",\"user_code\":\"TEST-CODE\",\"verification_uri\":\"https://example.invalid/verify\",\"interval\":1,\"expires_in\":60}";
    } else if (scenario == 3 && request_index == 1) {
        assert(strstr(body, "device_code=synthetic-device"));
        status = 400; json = "{\"error\":\"authorization_pending\"}";
    } else if (scenario == 2) {
        assert(strstr(body, "grant_type=refresh_token"));
        status = 400; json = "{\"error\":\"invalid_grant\"}";
    } else if (scenario == 1) {
        assert(strstr(body, "grant_type=refresh_token") && strstr(body, "refresh_token=old-refresh"));
    } else if (scenario == 4) {
        assert(strstr(body, "grant_type=authorization_code") && strstr(body, "code_verifier="));
    } else if (scenario == 5 || scenario == 6) {
        assert(strstr(body, "grant_type=authorization_code") && strstr(body, "client_secret=synthetic-secret"));
    }
    char response[1024];
    snprintf(response, sizeof(response), "HTTP/1.1 %d Test\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", status, strlen(json), json);
    assert(ssl_write_all(ssl, response) == 0);
}
#endif
