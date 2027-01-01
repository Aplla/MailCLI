#define _POSIX_C_SOURCE 200809L
#include "oauth.h"
#include "i18n.h"
#include "network.h"
#include <errno.h>
#include <time.h>

#include <curl/curl.h>
#include <ctype.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <json-c/json.h>
#include <libsecret/secret.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <termios.h>
#include <netinet/in.h>
#include <unistd.h>

static const SecretSchema token_schema = {
    .name = "org.termail.mailcli",
    .flags = SECRET_SCHEMA_NONE,
    .attributes = {
        { "account", SECRET_SCHEMA_ATTRIBUTE_STRING },
        { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING },
        { NULL, 0 }
    },
    .reserved = 0, .reserved1 = NULL, .reserved2 = NULL, .reserved3 = NULL,
    .reserved4 = NULL, .reserved5 = NULL, .reserved6 = NULL, .reserved7 = NULL
};

static _Thread_local OAuthOptions *operation;
#ifdef MAILCLI_OAUTH_TESTING
static _Thread_local const char *test_ca_file;
static _Thread_local long test_http_timeout = 30;
static _Thread_local const char *test_http_base;
static _Thread_local int (*test_open_browser)(const char *);
#endif

static GCancellable *operation_cancellable(void)
{ return operation ? operation->cancellable : NULL; }

static int oauth_cancelled(void)
{ GCancellable *cancel = operation_cancellable(); return cancel && g_cancellable_is_cancelled(cancel); }

static int oauth_transfer_progress(void *ctx, curl_off_t a, curl_off_t b,
                                   curl_off_t c, curl_off_t d)
{
    (void)ctx; (void)a; (void)b; (void)c; (void)d;
    return oauth_cancelled();
}

/* A cancellable wait shared by browser callbacks and device-code polling. */
static int oauth_wait(int fd, int milliseconds)
{
    struct timespec start, now;
    (void)clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        if (oauth_cancelled()) return -1;
        (void)clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
        if (elapsed >= milliseconds) return 0;
        int remaining = milliseconds - (int)elapsed;
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int result = poll(&pfd, fd >= 0 ? 1 : 0, remaining < 100 ? remaining : 100);
        if (result > 0) return 1;
        if (result < 0 && errno != EINTR) return -1;
    }
}

static void oauth_notify(const char *message)
{
    if (operation && operation->notify) operation->notify(operation->context, _(message));
    else fprintf(stderr, "%s\n", _(message));
}

time_t oauth_access_deadline(time_t now, long expires_in)
{
    long lifetime = expires_in > 0 ? expires_in : 300;
    if (lifetime > 86400) lifetime = 86400;
    long margin = lifetime / 10;
    if (margin > 60) margin = 60;
    return now + (time_t)(lifetime - margin);
}

static char secret_store_error[192];
static char session_cache_email[512];
static char session_refresh_token[4096];
static char session_client_secret[4096];
static void wipe_memory(void *data, size_t size);

typedef struct { char *data; size_t size; long status; } HttpBuffer;
static void wipe_memory(void *data, size_t size)
{ volatile unsigned char *p = data; while (size--) *p++ = 0; }
static void clear_http(HttpBuffer *b)
{ if (b->data) { wipe_memory(b->data, b->size); free(b->data); b->data = NULL; b->size = 0; } }
static size_t collect(char *ptr, size_t size, size_t count, void *userdata)
{
    HttpBuffer *b = userdata; size_t n;
    if (size && count > SIZE_MAX / size) return 0;
    n = size * count;
    if (n > 1024 * 1024 - b->size - 1) return 0;
    char *p = realloc(b->data, b->size + n + 1); if (!p) return 0;
    b->data = p; memcpy(p + b->size, ptr, n); b->size += n; b->data[b->size] = '\0'; return n;
}
static int http_post(const char *url, const char *body, HttpBuffer *out)
{
    CURL *c = curl_easy_init(); CURLcode rc; struct curl_slist *headers = NULL;
    int result = -1;
    if (!c || !url || !body || !out) { if (c) curl_easy_cleanup(c); return -1; }
    headers = curl_slist_append(headers, "Content-Type: application/x-www-form-urlencoded");
    if (!headers) goto done;
#define HTTP_SETOPT(option, value) do { \
    rc = curl_easy_setopt(c, option, value); \
    if (rc != CURLE_OK) goto done; \
} while (0)
    if (oauth_cancelled()) goto done;
    HTTP_SETOPT(CURLOPT_NOPROGRESS, 0L);
    HTTP_SETOPT(CURLOPT_XFERINFOFUNCTION, oauth_transfer_progress);
#ifdef MAILCLI_OAUTH_TESTING
    char test_url[1024];
    if (test_http_base) {
        int n = snprintf(test_url, sizeof(test_url), "%s/%s", test_http_base,
            strstr(url, "/devicecode") ? "devicecode" : "token");
        if (n < 0 || (size_t)n >= sizeof(test_url)) goto done;
        url = test_url;
    }
#endif
    HTTP_SETOPT(CURLOPT_URL, url);
    HTTP_SETOPT(CURLOPT_POST, 1L);
    HTTP_SETOPT(CURLOPT_POSTFIELDS, body);
    HTTP_SETOPT(CURLOPT_HTTPHEADER, headers);
    HTTP_SETOPT(CURLOPT_WRITEFUNCTION, collect);
    HTTP_SETOPT(CURLOPT_WRITEDATA, out);
    HTTP_SETOPT(CURLOPT_CONNECTTIMEOUT, 20L);
    HTTP_SETOPT(CURLOPT_TIMEOUT, 30L);
#ifdef MAILCLI_OAUTH_TESTING
    HTTP_SETOPT(CURLOPT_TIMEOUT, test_http_timeout);
    if (test_ca_file) HTTP_SETOPT(CURLOPT_CAINFO, test_ca_file);
#endif
    HTTP_SETOPT(CURLOPT_NOSIGNAL, 1L);
    HTTP_SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
    HTTP_SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
#undef HTTP_SETOPT
    rc = curl_easy_perform(c);
    if (rc == CURLE_OK && curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out->status) == CURLE_OK &&
        out->status >= 200 && out->status < 300) result = 0;
done:
    curl_slist_free_all(headers);
    curl_easy_cleanup(c);
    return result;
}
static const char *jstr(struct json_object *obj, const char *key)
{
    struct json_object *v = NULL;
    return json_object_object_get_ex(obj, key, &v) && json_object_is_type(v, json_type_string) ? json_object_get_string(v) : NULL;
}
static int token_response(const char *json, char *access, size_t cap, char *refresh, size_t rcap)
{
    struct json_object *o = json_tokener_parse(json); const char *a, *r;
    if (!o) return -1;
    a = jstr(o, "access_token"); r = jstr(o, "refresh_token");
    if (!a || !a[0] || strlen(a) >= cap || (r && strlen(r) >= rcap)) { json_object_put(o); return -1; }
    struct json_object *expires = NULL;
    long lifetime = 300;
    if (json_object_object_get_ex(o, "expires_in", &expires)) {
        if (!json_object_is_type(expires, json_type_int) || json_object_get_int64(expires) <= 0) {
            json_object_put(o); return -1;
        }
        int64_t value = json_object_get_int64(expires);
        lifetime = value > 86400 ? 86400 : (long)value;
    }
    if (operation) {
        operation->expires_in = lifetime;
        operation->valid_until = oauth_access_deadline(time(NULL), lifetime);
    }
    strcpy(access, a); if (r) strcpy(refresh, r); json_object_put(o); return 0;
}
static void oauth_error_code(const char *json, char *output, size_t capacity)
{
    struct json_object *o = json_tokener_parse(json ? json : "");
    const char *code = o ? jstr(o, "error") : NULL;
    if (capacity && output != NULL) {
        const char *source = code ? code : "resposta inválida";
        size_t used = 0;
        while (source[used] && used + 1 < capacity) {
            unsigned char ch = (unsigned char)source[used];
            output[used] = (ch >= 0x20 && ch <= 0x7e) ? (char)ch : ' ';
            used++;
        }
        output[used] = '\0';
    }
    if (o) json_object_put(o);
}
static void oauth_error_description(const char *json, char *output, size_t capacity)
{
    struct json_object *o = json_tokener_parse(json ? json : "");
    const char *description = o ? jstr(o, "error_description") : NULL;
    size_t used = 0;
    if (capacity) output[0] = '\0';
    if (description && capacity) {
        for (const unsigned char *p = (const unsigned char *)description;
             *p && used + 1 < capacity; ++p) {
            /* Provider text is diagnostic input: keep it single-line and inert. */
            output[used++] = (*p >= 0x20 && *p <= 0x7e) ? (char)*p : ' ';
        }
        output[used] = '\0';
    }
    if (o) json_object_put(o);
}
static char *form(CURL *c, const char *s)
{
    return curl_easy_escape(c, s, 0);
}
static void set_error(char *e, size_t n, const char *s)
{ if (e && n) (void)snprintf(e, n, "%s", _(s)); }
static void account_key(const char *email, char key[512])
{
    size_t i = 0;
    if (!email) { key[0] = '\0'; return; }
    while (email[i] && i < 511) { key[i] = (char)tolower((unsigned char)email[i]); i++; }
    key[i] = '\0';
}
static char *secret_get(const char *email, const char *kind)
{ char key[512]; account_key(email,key); return secret_password_lookup_sync(&token_schema, operation_cancellable(), NULL, "account", key, "kind", kind, NULL); }
static int secret_put(const char *email, const char *kind, const char *value)
{
    char key[512];
    GError *error = NULL;
    account_key(email, key);
    if (secret_password_store_sync(&token_schema, SECRET_COLLECTION_DEFAULT,
            "Credencial mailcli", value, operation_cancellable(), &error,
            "account", key, "kind", kind, NULL)) {
        secret_store_error[0] = '\0';
        if (error) g_error_free(error);
        return 0;
    }
    if (error && g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED))
        (void)snprintf(secret_store_error, sizeof(secret_store_error), "%s", _("O cofre de credenciais está bloqueado. Desbloqueie-o e tente novamente."));
    else if (error && error->domain == G_DBUS_ERROR &&
             (error->code == G_DBUS_ERROR_SERVICE_UNKNOWN || error->code == G_DBUS_ERROR_NAME_HAS_NO_OWNER))
        (void)snprintf(secret_store_error, sizeof(secret_store_error), "%s", _("O serviço do cofre de credenciais não está disponível nesta sessão."));
    else if (error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
        (void)snprintf(secret_store_error, sizeof(secret_store_error), "%s", _("O aplicativo não tem permissão para acessar o cofre de credenciais."));
    else
        (void)snprintf(secret_store_error, sizeof(secret_store_error), "%s", _("Não foi possível gravar no cofre. Verifique se ele está instalado e desbloqueado."));
    if (error) g_error_free(error);
    return -1;
}

const char *oauth_last_secret_store_error(void)
{
    return secret_store_error[0] ? secret_store_error : "Não foi possível acessar o cofre de credenciais.";
}

static void cache_session_secret(const char *email, const char *kind, const char *value)
{
    if (email == NULL || value == NULL || strlen(email) >= sizeof(session_cache_email)) return;
    (void)snprintf(session_cache_email, sizeof(session_cache_email), "%s", email);
    if (strcmp(kind, "refresh") == 0)
        (void)snprintf(session_refresh_token, sizeof(session_refresh_token), "%s", value);
    else if (strcmp(kind, "client-secret") == 0)
        (void)snprintf(session_client_secret, sizeof(session_client_secret), "%s", value);
}

static void clear_cached_secret(const char *email, const char *kind)
{
    if (email == NULL || strcmp(email, session_cache_email) != 0) return;
    if (strcmp(kind, "refresh") == 0) wipe_memory(session_refresh_token, sizeof(session_refresh_token));
    else if (strcmp(kind, "client-secret") == 0) wipe_memory(session_client_secret, sizeof(session_client_secret));
    if (session_refresh_token[0] == '\0' && session_client_secret[0] == '\0')
        wipe_memory(session_cache_email, sizeof(session_cache_email));
}

static char *secret_get_session(const char *email, const char *kind)
{
    if (email != NULL && strcmp(email, session_cache_email) == 0) {
        const char *value = strcmp(kind, "refresh") == 0 ? session_refresh_token :
            strcmp(kind, "client-secret") == 0 ? session_client_secret : "";
        if (value[0]) return g_strdup(value);
    }
    return secret_get(email, kind);
}

void oauth_clear_session_cache(void)
{
    wipe_memory(session_cache_email, sizeof(session_cache_email));
    wipe_memory(session_refresh_token, sizeof(session_refresh_token));
    wipe_memory(session_client_secret, sizeof(session_client_secret));
}

int oauth_password_load(const char *email, char *password, size_t capacity)
{
    char *stored = secret_get(email, "password");
    if (password == NULL || capacity == 0) { if (stored) secret_password_free(stored); return -1; }
    password[0] = '\0';
    if (stored == NULL) return 1;
    size_t length = strlen(stored);
    if (length >= capacity) { secret_password_free(stored); return -1; }
    memcpy(password, stored, length + 1);
    secret_password_free(stored);
    return 0;
}

int oauth_password_store(const char *email, const char *password)
{
    return email == NULL || password == NULL || password[0] == '\0' ? -1 : secret_put(email, "password", password);
}

int oauth_login_mode_load(const char *email, char *mode, size_t capacity)
{
    char *stored = secret_get(email, "login-mode");
    if (mode == NULL || capacity == 0) { if (stored) secret_password_free(stored); return -1; }
    mode[0] = '\0';
    if (stored == NULL) return 1;
    size_t length = strlen(stored);
    if (length >= capacity) { secret_password_free(stored); return -1; }
    memcpy(mode, stored, length + 1);
    secret_password_free(stored);
    return 0;
}

int oauth_login_mode_store(const char *email, const char *mode)
{
    if (email == NULL || mode == NULL ||
        (strcmp(mode, "password") != 0 && strcmp(mode, "oauth") != 0)) return -1;
    return secret_put(email, "login-mode", mode);
}

int oauth_has_refresh_token(const char *email)
{
    char *stored = secret_get_session(email, "refresh");
    if (stored == NULL) return 0;
    secret_password_free(stored);
    return 1;
}

int oauth_has_client_secret(const char *email)
{
    char *stored = secret_get_session(email, "client-secret");
    if (stored == NULL) return 0;
    secret_password_free(stored);
    return 1;
}

int oauth_client_secret_configured(const char *email)
{
    char *stored = secret_get_session(email, "client-secret");
    if (stored != NULL) { secret_password_free(stored); return 1; }
    stored = secret_get(email, "client-secret-configured");
    if (stored == NULL) return 0;
    secret_password_free(stored);
    return 1;
}

void oauth_forget(const char *email)
{
    char key[512]; account_key(email,key);
    if (email != NULL && strcmp(email, session_cache_email) == 0) oauth_clear_session_cache();
    (void)secret_password_clear_sync(&token_schema, NULL, NULL, "account", key, "kind", "refresh", NULL);
    (void)secret_password_clear_sync(&token_schema, NULL, NULL, "account", key, "kind", "client-secret", NULL);
    (void)secret_password_clear_sync(&token_schema, NULL, NULL, "account", key, "kind", "password", NULL);
    (void)secret_password_clear_sync(&token_schema, NULL, NULL, "account", key, "kind", "login-mode", NULL);
    (void)secret_password_clear_sync(&token_schema, NULL, NULL, "account", key, "kind", "client-secret-configured", NULL);
}
int oauth_set_client_secret(const char *email, const char *secret)
{ return secret == NULL || secret[0] == '\0' ? 0 : secret_put(email, "client-secret", secret); }

static int credential_kind_valid(const char *kind)
{
    static const char *const kinds[] = {
        "password", "refresh", "client-secret", "login-mode", "client-secret-configured"
    };
    if (kind == NULL) return 0;
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i)
        if (strcmp(kind, kinds[i]) == 0) return 1;
    return 0;
}

int oauth_credential_export(const char *email, const char *kind, char *value, size_t capacity)
{
    if (!credential_kind_valid(kind) || email == NULL || value == NULL || capacity == 0) return -1;
    char *stored = NULL;
    GError *lookup_error = NULL;
    value[0] = '\0';
    if (strcmp(email, session_cache_email) == 0 &&
        (strcmp(kind, "refresh") == 0 || strcmp(kind, "client-secret") == 0)) {
        const char *cached = strcmp(kind, "refresh") == 0
            ? session_refresh_token : session_client_secret;
        if (cached[0] != '\0') stored = g_strdup(cached);
    }
    if (stored == NULL) {
        char key[512];
        account_key(email, key);
        stored = secret_password_lookup_sync(&token_schema, operation_cancellable(),
            &lookup_error, "account", key, "kind", kind, NULL);
    }
    if (stored == NULL) {
        if (lookup_error != NULL) {
            g_error_free(lookup_error);
            return -2;
        }
        return 1;
    }
    if (lookup_error != NULL) g_error_free(lookup_error);
    size_t length = strlen(stored);
    int result = length < capacity ? 0 : -1;
    if (result == 0) memcpy(value, stored, length + 1);
    secret_password_free(stored);
    return result;
}

int oauth_credential_import(const char *email, const char *kind, const char *value)
{
    if (!credential_kind_valid(kind) || email == NULL || value == NULL || value[0] == '\0') return -1;
    if (secret_put(email, kind, value) != 0) return -1;
    if (strcmp(kind, "refresh") == 0 || strcmp(kind, "client-secret") == 0)
        cache_session_secret(email, kind, value);
    return 0;
}

static int refresh_token(const Account *a, const char *refresh, const char *client_secret,
                         char *access, size_t cap, char *new_refresh, size_t refresh_cap,
                         char *error, size_t ecap)
{
    CURL *c = curl_easy_init(); HttpBuffer out = {0}; char body[4096];
    const char *endpoint = a->provider == MAIL_PROVIDER_GMAIL ? "https://oauth2.googleapis.com/token" :
        a->provider == MAIL_PROVIDER_YANDEX ? "https://oauth.yandex.com/token" :
        "https://login.microsoftonline.com/consumers/oauth2/v2.0/token";
    const char *scope = "https://mail.google.com/";
    if (a->provider == MAIL_PROVIDER_OUTLOOK) scope = "https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access";
    if (!c) return -1;
    char *id = form(c, a->oauth_client_id), *rt = form(c, refresh), *sc = form(c, scope),
        *cs = a->provider != MAIL_PROVIDER_OUTLOOK && client_secret && *client_secret
            ? form(c, client_secret) : NULL;
    if (!id || !rt || !sc || (client_secret && *client_secret && !cs)) { curl_free(id);curl_free(rt);curl_free(sc);curl_free(cs);curl_easy_cleanup(c);return -1; }
    if (a->provider == MAIL_PROVIDER_YANDEX)
        (void)snprintf(body, sizeof(body), "client_id=%s&refresh_token=%s&grant_type=refresh_token%s%s", id, rt, cs ? "&client_secret=" : "", cs ? cs : "");
    else
        (void)snprintf(body, sizeof(body), "client_id=%s&refresh_token=%s&scope=%s&grant_type=refresh_token%s%s", id, rt, sc, cs ? "&client_secret=" : "", cs ? cs : "");
    curl_free(id);curl_free(rt);curl_free(sc);curl_free(cs);curl_easy_cleanup(c);
    int rc = http_post(endpoint, body, &out);
    wipe_memory(body, sizeof(body));
    if (rc || !out.data || token_response(out.data, access, cap, new_refresh, refresh_cap) != 0) {
        set_error(error, ecap, "Renovação OAuth falhou; será necessário autorizar novamente.");
        rc = -1;
    }
    clear_http(&out);
    return rc;
}

static int read_confirmation_code(char *code, size_t capacity)
{
    if (operation && operation->read_code)
        return operation->read_code(operation->context, code, capacity);
    struct termios old, hidden;
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &old) != 0) return -1;
    hidden = old; hidden.c_lflag &= (tcflag_t)~ECHO;
    fputs(_("Código de confirmação Yandex: "), stderr); fflush(stderr);
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0) return -1;
    int ok = fgets(code, (int)capacity, stdin) != NULL;
    (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &old); fputc('\n', stderr);
    if (!ok) return -1;
    code[strcspn(code, "\r\n")] = '\0';
    if (!code[0] || strpbrk(code, " \t") != NULL) return -1;
    return 0;
}

static pid_t open_authorization_browser(const char *url)
{
#ifdef MAILCLI_OAUTH_TESTING
    if (test_open_browser) return test_open_browser(url) == 0 ? 0 : -1;
#endif
    pid_t child = fork();
    if (child == 0) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) { (void)dup2(nullfd, STDOUT_FILENO); (void)dup2(nullfd, STDERR_FILENO); close(nullfd); }
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
    return child;
}

static int yandex_code(const Account *a, const char *client_secret, char *access, size_t cap,
                       char *refresh, size_t rcap, char *error, size_t ecap)
{
    CURL *c = curl_easy_init(); HttpBuffer out = {0}; char code[1024] = {0}, body[4096], auth[2048];
    int rc = -1; pid_t child;
    if (!c || !client_secret || !client_secret[0]) { if (c) curl_easy_cleanup(c); set_error(error,ecap,"Yandex exige o identificador e o segredo do aplicativo OAuth."); return -1; }
    char *id = form(c,a->oauth_client_id), *scope = form(c,"mail:imap_full mail:smtp");
    if (!id || !scope) {curl_free(id);curl_free(scope);curl_easy_cleanup(c);return -1;}
    (void)snprintf(auth,sizeof(auth),"https://oauth.yandex.com/authorize?response_type=code&client_id=%s&scope=%s",id,scope);
    curl_free(id);curl_free(scope);
    child = open_authorization_browser(auth);
    if (child<0 || read_confirmation_code(code,sizeof(code))!=0) {set_error(error,ecap,"Não foi possível ler o código de confirmação Yandex.");goto done;}
    char *cid=form(c,a->oauth_client_id), *cd=form(c,code), *cs=form(c,client_secret);
    if (!cid||!cd||!cs) {curl_free(cid);curl_free(cd);curl_free(cs);goto done;}
    (void)snprintf(body,sizeof(body),"grant_type=authorization_code&client_id=%s&client_secret=%s&code=%s",cid,cs,cd);
    curl_free(cid);curl_free(cd);curl_free(cs); wipe_memory(code,sizeof(code));
    if (http_post("https://oauth.yandex.com/token",body,&out)==0 && out.data && token_response(out.data,access,cap,refresh,rcap)==0) rc=0;
    else {
        char oauth_code[96] = {0};
        oauth_error_code(out.data, oauth_code, sizeof(oauth_code));
        if (strcmp(oauth_code, "resposta inválida") != 0 && oauth_code[0] != '\0')
            (void)snprintf(error, ecap, _("Yandex recusou a autorização (%s)."), oauth_code);
        else set_error(error,ecap,"Yandex recusou o código ou as permissões do aplicativo.");
    }
    wipe_memory(body,sizeof(body));
done:
    if (child>0) (void)waitpid(child,NULL,WNOHANG);
    wipe_memory(code,sizeof(code));
    curl_easy_cleanup(c); clear_http(&out); return rc;
}

static int browser_code(const Account *a, const char *client_secret, char *access, size_t cap,
                        char *refresh, size_t rcap, char *error, size_t ecap)
{
    int fd = -1, client = -1, rc = -1; pid_t child = -1; struct sockaddr_in addr; socklen_t alen = sizeof(addr);
    char verifier[96], state[48], challenge[64], redirect[80], request[2048], auth[4096];
    unsigned char rnd[32], digest[EVP_MAX_MD_SIZE]; unsigned int dlen = 0; HttpBuffer out = {0};
    CURL *c = curl_easy_init();
    if (!c) {
        set_error(error, ecap, "Não foi possível inicializar o cliente HTTP do OAuth (libcurl).");
        return -1;
    }
    if (RAND_bytes(rnd, sizeof(rnd)) != 1) { set_error(error, ecap, "Não foi possível gerar o verificador seguro do Gmail OAuth."); goto done; }
    EVP_EncodeBlock((unsigned char *)verifier, rnd, 32);
    for (char *p = verifier; *p; ++p) { if (*p == '+') *p = '-'; else if (*p == '/') *p = '_'; }
    verifier[strcspn(verifier, "=")] = '\0';
    if (RAND_bytes(rnd, 24) != 1) { set_error(error, ecap, "Não foi possível gerar o estado seguro do Gmail OAuth."); goto done; }
    EVP_EncodeBlock((unsigned char *)state, rnd, 24); state[32] = '\0';
    if (EVP_Digest(verifier, strlen(verifier), digest, &dlen, EVP_sha256(), NULL) != 1) { set_error(error, ecap, "Não foi possível calcular o desafio PKCE do Gmail OAuth."); goto done; }
    EVP_EncodeBlock((unsigned char *)challenge, digest, (int)dlen);
    for (char *p = challenge; *p; ++p) { if (*p == '+') *p = '-'; else if (*p == '/') *p = '_'; }
    challenge[strcspn(challenge, "=")] = '\0';
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { set_error(error, ecap, "Não foi possível abrir o callback local do Gmail OAuth."); goto done; }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        set_error(error, ecap, "Não foi possível proteger o callback local do Gmail OAuth.");
        goto done;
    }
    memset(&addr, 0, sizeof(addr)); addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &alen) != 0) {
        set_error(error, ecap, "Não foi possível preparar o callback local 127.0.0.1 do Gmail OAuth.");
        goto done;
    }
    (void)snprintf(redirect, sizeof(redirect), "http://127.0.0.1:%u", (unsigned)ntohs(addr.sin_port));
    char *id = form(c, a->oauth_client_id), *red = form(c, redirect), *st = form(c, state), *ch = form(c, challenge), *scope = form(c, "https://mail.google.com/");
    if (!id || !red || !st || !ch || !scope) {
        curl_free(id);curl_free(red);curl_free(st);curl_free(ch);curl_free(scope);
        set_error(error, ecap, "Não foi possível montar a solicitação OAuth do Gmail.");
        goto done;
    }
    (void)snprintf(auth, sizeof(auth), "https://accounts.google.com/o/oauth2/v2/auth?client_id=%s&redirect_uri=%s&response_type=code&scope=%s&access_type=offline&prompt=consent&state=%s&code_challenge=%s&code_challenge_method=S256", id, red, scope, st, ch);
    curl_free(id);curl_free(red);curl_free(st);curl_free(ch);curl_free(scope);
    child = open_authorization_browser(auth);
    if (child < 0) { set_error(error, ecap, "Não foi possível abrir o navegador (xdg-open)."); goto done; }
    oauth_notify("Aguardando autorização no navegador; Esc cancela.");
    if (oauth_wait(fd, 300000) <= 0) { set_error(error, ecap, "Tempo esgotado aguardando autorização OAuth."); goto done; }
    client = accept(fd, NULL, NULL); if (client < 0) { set_error(error, ecap, "Não foi possível aceitar o retorno do navegador no callback local."); goto done; }
    if (oauth_wait(client, 30000) <= 0) { set_error(error, ecap, "Callback OAuth cancelado ou sem resposta."); goto done; }
    ssize_t nr = recv(client, request, sizeof(request)-1, MSG_DONTWAIT);
    if (nr <= 0) { set_error(error, ecap, "O navegador abriu o callback local sem enviar a resposta OAuth."); goto done; }
    request[nr] = '\0';
    char *query = strchr(request, '?'), *end = query ? strchr(query, ' ') : NULL;
    if (!query || !end) { set_error(error, ecap, "A resposta do navegador não tem o formato de callback esperado."); goto done; }
    *end = '\0'; ++query;
    char *oauth_error = strstr(query, "error=");
    if (oauth_error) { set_error(error, ecap, "O Google recusou ou cancelou o consentimento OAuth."); goto done; }
    char *codepos = strstr(query, "code="), *statepos = strstr(query, "state=");
    if (!codepos || !statepos) { set_error(error, ecap, "O callback do Google não trouxe o código OAuth e o state esperados."); goto done; }
    codepos += 5; char *amp = strchr(codepos, '&'); if (amp) *amp = '\0'; statepos += 6; amp = strchr(statepos, '&'); if (amp) *amp = '\0';
    char *decoded_code = curl_easy_unescape(c, codepos, 0, NULL), *decoded_state = curl_easy_unescape(c, statepos, 0, NULL);
    if (!decoded_code || !decoded_state || strcmp(decoded_state, state) != 0) { curl_free(decoded_code);curl_free(decoded_state); set_error(error, ecap, "Resposta OAuth inválida: o state do callback não confere."); goto done; }
    { const char *msg = "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\n\r\nAutorização concluída. Pode voltar ao mailcli.\n";
      (void)send(client, msg, strlen(msg), MSG_NOSIGNAL | MSG_DONTWAIT); }
    char *id2 = form(c, a->oauth_client_id), *cod = form(c, decoded_code), *ver = form(c, verifier), *rd = form(c, redirect), *cs = client_secret && *client_secret ? form(c, client_secret) : NULL;
    curl_free(decoded_code);curl_free(decoded_state);
    if (!id2 || !cod || !ver || !rd) {
        curl_free(id2);curl_free(cod);curl_free(ver);curl_free(rd);curl_free(cs);
        set_error(error, ecap, "Não foi possível preparar a troca do código OAuth do Google.");
        goto done;
    }
    char body[4096]; (void)snprintf(body, sizeof(body), "client_id=%s&code=%s&code_verifier=%s&redirect_uri=%s&grant_type=authorization_code%s%s", id2,cod,ver,rd,cs?"&client_secret=":"",cs?cs:"");
    curl_free(id2);curl_free(cod);curl_free(ver);curl_free(rd);curl_free(cs);
    int post_result = http_post("https://oauth2.googleapis.com/token", body, &out);
    if (post_result == 0 && out.data && token_response(out.data, access, cap, refresh, rcap) == 0) {
        rc = 0;
    } else if (post_result != 0) {
        char code[96] = {0}, description[240] = {0};
        oauth_error_code(out.data, code, sizeof(code));
        oauth_error_description(out.data, description, sizeof(description));
        const char *hint = "";
        if (strcmp(code, "invalid_grant") == 0)
            hint = " O código expirou/foi usado ou o PKCE não corresponde; tente uma autorização nova.";
        else if (strcmp(code, "invalid_client") == 0)
            hint = " Confira se o identificador e o segredo (se informado) pertencem ao mesmo aplicativo de computador.";
        else if (strcmp(code, "redirect_uri_mismatch") == 0)
            hint = " O endereço de retorno não corresponde ao aplicativo de computador configurado.";
        if (error && ecap) {
            if (description[0])
                (void)snprintf(error, ecap, _("Google OAuth recusou a troca do código (HTTP %ld, %s): %s.%s"), out.status, code, description, hint);
            else
                (void)snprintf(error, ecap, _("Google OAuth recusou a troca do código (HTTP %ld, %s).%s"), out.status, code, hint);
        }
    } else {
        set_error(error, ecap, "Google respondeu sem access_token válido.");
    }
    wipe_memory(body, sizeof(body));
done:
    if (rc != 0 && error && ecap && !error[0])
        set_error(error, ecap, "O fluxo Gmail OAuth terminou antes de obter tokens; tente novamente.");
    if (child > 0) (void)waitpid(child, NULL, WNOHANG);
    if (client >= 0) close(client);
    if (fd >= 0) close(fd);
    if (c) curl_easy_cleanup(c);
    clear_http(&out);
    return rc;
}

static int device_code(const Account *a, const char *client_secret, char *access, size_t cap,
                       char *refresh, size_t rcap, char *error, size_t ecap)
{
    CURL *c = curl_easy_init(); HttpBuffer out = {0}; char body[2048]; if (!c) return -1;
    /* Device-code flow is a public-client flow for native/desktop applications. */
    (void)client_secret;
    char *id = form(c,a->oauth_client_id), *scope = form(c,"https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access");
    if (!id || !scope) { curl_free(id);curl_free(scope);curl_easy_cleanup(c);return -1; }
    (void)snprintf(body,sizeof(body),"client_id=%s&scope=%s",id,scope); curl_free(id);curl_free(scope);
    if (http_post("https://login.microsoftonline.com/consumers/oauth2/v2.0/devicecode",body,&out) != 0 || !out.data) {
        char code[96] = {0};
        oauth_error_code(out.data, code, sizeof(code));
        if (code[0] && strcmp(code, "resposta inválida") != 0)
            (void)snprintf(error, ecap, _("Microsoft OAuth recusou a solicitação (%s)."), code);
        else set_error(error,ecap,"Microsoft não iniciou o login por código de dispositivo.");
        clear_http(&out);curl_easy_cleanup(c);return -1;
    }
    struct json_object *o=json_tokener_parse(out.data); clear_http(&out); if (!o) {curl_easy_cleanup(c);return -1;}
    const char *dc=jstr(o,"device_code"), *uc=jstr(o,"user_code"), *uri=jstr(o,"verification_uri");
    struct json_object *v=NULL; int interval=5, expires=900;
    if (json_object_object_get_ex(o,"interval",&v) && json_object_is_type(v, json_type_int)) interval=json_object_get_int(v);
    if (json_object_object_get_ex(o,"expires_in",&v) && json_object_is_type(v, json_type_int)) expires=json_object_get_int(v);
    if (!dc || !uc || !uri || interval < 1 || interval > 60 || expires < 60 || expires > 3600 ||
        strncmp(uri, "https://", 8) != 0 || strlen(uri) >= 512 || strlen(uc) >= 64 || strlen(dc) >= 2048) {
        json_object_put(o); curl_easy_cleanup(c);
        set_error(error, ecap, "Microsoft retornou dados inválidos para o login por código.");
        return -1;
    }
    for (const unsigned char *p = (const unsigned char *)uri; *p; ++p)
        if (*p < 0x20 || *p > 0x7e) {
            json_object_put(o); curl_easy_cleanup(c);
            set_error(error, ecap, "Microsoft retornou um endereço de verificação inválido.");
            return -1;
        }
    for (const unsigned char *p = (const unsigned char *)uc; *p; ++p)
        if (*p < 0x21 || *p > 0x7e) {
            json_object_put(o); curl_easy_cleanup(c);
            set_error(error, ecap, "Microsoft retornou um código de verificação inválido.");
            return -1;
        }
    for (const unsigned char *p = (const unsigned char *)dc; *p; ++p)
        if (*p < 0x21 || *p > 0x7e) {
            json_object_put(o); curl_easy_cleanup(c);
            set_error(error, ecap, "Microsoft retornou um código de dispositivo inválido.");
            return -1;
        }
    char device[2048], notice[768];
    (void)snprintf(device,sizeof(device),"%s",dc);
    (void)snprintf(notice, sizeof(notice), _("Abra %s e informe o código %s (limite %d segundos)."), uri, uc, expires);
    oauth_notify(notice);
    json_object_put(o);
    char *clientid=form(c,a->oauth_client_id), *dev=form(c,device);
    if (!clientid||!dev) {curl_free(clientid);curl_free(dev);curl_easy_cleanup(c);return -1;}
    int elapsed=0, rc=-1;
    while (elapsed < expires) {
        if (oauth_wait(-1, interval * 1000) < 0) break;
        elapsed += interval;
        char poll[4096]; (void)snprintf(poll,sizeof(poll),"client_id=%s&device_code=%s&grant_type=urn:ietf:params:oauth:grant-type:device_code",clientid,dev);
        HttpBuffer result={0}; int h=http_post("https://login.microsoftonline.com/consumers/oauth2/v2.0/token",poll,&result);
        wipe_memory(poll,sizeof(poll));
        if (!h && result.data && token_response(result.data,access,cap,refresh,rcap)==0) {rc=0;clear_http(&result);break;}
        struct json_object *err=result.data?json_tokener_parse(result.data):NULL; const char *ename=err?jstr(err,"error"):NULL;
        if (ename && strcmp(ename,"authorization_pending")!=0 && strcmp(ename,"slow_down")!=0) {
            char safe_code[96] = {0};
            oauth_error_code(result.data, safe_code, sizeof(safe_code));
            (void)snprintf(error, ecap, _("Microsoft OAuth recusou a autorização (%s)."), safe_code);
            json_object_put(err);clear_http(&result);break;
        }
        if (ename && strcmp(ename,"slow_down")==0 && interval <= 55) interval += 5;
        if (err) json_object_put(err);
        clear_http(&result);
    }
    curl_free(clientid);curl_free(dev);curl_easy_cleanup(c);
    if (rc != 0 && (!error||!error[0])) set_error(error,ecap,"Tempo esgotado aguardando autorização Microsoft.");
    return rc;
}

static int authorize_impl(const Account *account,
                    const char *client_secret_override, char *access, size_t cap,
                    char *error, size_t ecap)
{
    char *refresh, *stored_client_secret; const char *client_secret;
    char new_refresh[4096]={0}; int rc=-1;
    if (!account||!access||!account->oauth_client_id||!account->oauth_client_id[0]) {set_error(error,ecap,"Configure o identificador do aplicativo com 'mailcli oauth-client EMAIL IDENTIFICADOR'.");return -1;}
    if (error && ecap) error[0] = '\0';
    refresh=secret_get_session(account->email,"refresh");
    stored_client_secret=secret_get_session(account->email,"client-secret");
    client_secret = client_secret_override && client_secret_override[0]
        ? client_secret_override : stored_client_secret;
    if (refresh && refresh_token(account,refresh,client_secret,access,cap,new_refresh,sizeof(new_refresh),error,ecap)==0) {
        if (!new_refresh[0]) (void)snprintf(new_refresh,sizeof(new_refresh),"%s",refresh);
        rc=0;
        if (client_secret_override && client_secret_override[0] &&
            secret_put(account->email, "client-secret", client_secret_override) != 0) {
            cache_session_secret(account->email, "client-secret", client_secret_override);
            set_error(error, ecap, oauth_last_secret_store_error());
        } else if (client_secret_override && client_secret_override[0])
            clear_cached_secret(account->email, "client-secret");
        else if (secret_put(account->email, "client-secret-configured", "yes") != 0)
            set_error(error, ecap, oauth_last_secret_store_error());
        if (secret_put(account->email,"refresh",new_refresh)!=0) {
            cache_session_secret(account->email, "refresh", new_refresh);
            set_error(error, ecap, oauth_last_secret_store_error());
        } else {
            clear_cached_secret(account->email, "refresh");
        }
        goto done;
    }
    if (error && ecap) error[0] = '\0';
    if (oauth_cancelled()) goto done;
    if ((operation && operation->refresh_only) || getenv("MAILCLI_NONINTERACTIVE") != NULL) {
        set_error(error, ecap, "Interactive OAuth login required; run mailcli login without --json first.");
        rc = -1;
        goto done;
    }
    if (account->provider==MAIL_PROVIDER_GMAIL) rc=browser_code(account,client_secret,access,cap,new_refresh,sizeof(new_refresh),error,ecap);
    else if (account->provider==MAIL_PROVIDER_OUTLOOK) rc=device_code(account,client_secret,access,cap,new_refresh,sizeof(new_refresh),error,ecap);
    else if (account->provider==MAIL_PROVIDER_YANDEX) rc=yandex_code(account,client_secret,access,cap,new_refresh,sizeof(new_refresh),error,ecap);
    else set_error(error,ecap,"Fluxo OAuth integrado disponível para Gmail, Outlook pessoal e Yandex nesta versão.");
    if (rc == 0 && new_refresh[0]) {
        if (secret_put(account->email, "refresh", new_refresh) != 0) {
            cache_session_secret(account->email, "refresh", new_refresh);
            set_error(error, ecap, oauth_last_secret_store_error());
        } else {
            clear_cached_secret(account->email, "refresh");
        }
    }
    if (rc == 0 && client_secret_override && client_secret_override[0] &&
        secret_put(account->email, "client-secret", client_secret_override) != 0) {
        cache_session_secret(account->email, "client-secret", client_secret_override);
        set_error(error, ecap, oauth_last_secret_store_error());
    } else if (rc == 0 && client_secret_override && client_secret_override[0]) {
        clear_cached_secret(account->email, "client-secret");
    }
    if (rc == 0 && secret_put(account->email, "client-secret-configured", "yes") != 0)
        set_error(error, ecap, oauth_last_secret_store_error());
done:
    if (refresh) secret_password_free(refresh);
    if (stored_client_secret) secret_password_free(stored_client_secret);
    wipe_memory(new_refresh,sizeof(new_refresh));
    if (rc != 0 && error && ecap && !error[0])
        set_error(error, ecap, "O fluxo OAuth terminou sem fornecer tokens; verifique a configuração do aplicativo e tente novamente.");
    return rc;
}

int oauth_authorize(sqlite3 *db, const Account *account, char *access, size_t cap,
                    char *error, size_t ecap)
{
    return oauth_authorize_with_client_secret(db, account, NULL, access, cap, error, ecap);
}

int oauth_authorize_ex(const Account *account, const char *client_secret,
    char *access, size_t cap, char *error, size_t ecap, OAuthOptions *options)
{
    if (!access || cap == 0) return -1;
    access[0] = '\0';
    if (options) { options->expires_in = 300; options->valid_until = 0; }
    OAuthOptions *previous = operation;
    operation = options;
    int result = -1;
    if (network_initialize() && !oauth_cancelled())
        result = authorize_impl(account, client_secret, access, cap, error, ecap);
    if (oauth_cancelled()) {
        set_error(error, ecap, "Autorização cancelada.");
        result = -1;
    }
    if (result != 0) wipe_memory(access, cap);
    operation = previous;
    return result;
}

int oauth_authorize_with_client_secret(sqlite3 *db, const Account *account,
    const char *client_secret, char *access, size_t cap, char *error, size_t ecap)
{
    if (!db) return -1;
    return oauth_authorize_ex(account, client_secret, access, cap, error, ecap, NULL);
}

#ifdef MAILCLI_OAUTH_TESTING
void oauth_test_services(const char *base, const char *ca, int (*browser)(const char *))
{
    test_http_base = base;
    test_ca_file = ca;
    test_open_browser = browser;
}

int oauth_test_post(const char *url, const char *ca, GCancellable *cancel, long timeout_seconds)
{
    OAuthOptions options = {.cancellable = cancel};
    operation = &options;
    test_ca_file = ca;
    test_http_timeout = timeout_seconds;
    HttpBuffer response = {0};
    int result = network_initialize() ? http_post(url, "grant_type=synthetic", &response) : -1;
    clear_http(&response);
    operation = NULL;
    test_ca_file = NULL;
    test_http_timeout = 30;
    return result;
}
int oauth_test_token(const char *json, OAuthOptions *options)
{
    char access[4096] = {0}, refresh[4096] = {0};
    operation = options;
    int result = token_response(json, access, sizeof(access), refresh, sizeof(refresh));
    wipe_memory(access, sizeof(access)); wipe_memory(refresh, sizeof(refresh));
    operation = NULL;
    return result;
}
int oauth_test_wait(GCancellable *cancel)
{
    OAuthOptions options = {.cancellable = cancel};
    operation = &options;
    int result = oauth_wait(-1, 300000);
    operation = NULL;
    return result;
}
#endif
