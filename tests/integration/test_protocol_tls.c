#define _POSIX_C_SOURCE 200809L
#include "network.h"

#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

typedef enum { TEST_IMAP, TEST_SMTP } TestProtocol;

typedef struct {
    int listener;
    int port;
    TestProtocol protocol;
    int reject_auth;
    int disconnect_after_greeting;
    int stall_after_greeting;
    int malformed_reply_after_greeting;
    int malformed_greeting;
    int sync_mode;
    int remote_read;
    int remote_starred;
    int oversized_flags;
    int smtp_send_mode;
    int reject_recipient;
    int reject_data;
    int reject_append;
    int lose_append_reply;
    char append_command[2048];
    char received_message[16384];
    const char *certificate_path;
    const char *key_path;
} TestServer;

static int loopback_unavailable;
static int next_stall_after_greeting;
static int next_malformed_reply_after_greeting;

static int ssl_write_bytes(SSL *ssl, const void *data, size_t length)
{
    const char *bytes = data;
    size_t offset = 0;
    while (offset < length) {
        int chunk = length - offset > 16384U ? 16384 : (int)(length - offset);
        int amount = SSL_write(ssl, bytes + offset, chunk);
        if (amount <= 0) return -1;
        offset += (size_t)amount;
    }
    return 0;
}

static int ssl_write_all(SSL *ssl, const char *text)
{
    return ssl_write_bytes(ssl, text, strlen(text));
}

static int ssl_read_line(SSL *ssl, char *line, size_t capacity)
{
    size_t used = 0;
    if (capacity < 2) return -1;
    while (used + 1 < capacity) {
        char byte;
        int amount = SSL_read(ssl, &byte, 1);
        if (amount <= 0) return -1;
        line[used++] = byte;
        if (byte == '\n') break;
    }
    line[used] = '\0';
    return (int)used;
}

static void imap_serve(SSL *ssl, TestServer *server)
{
    static const char attachment_message[] =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"mailcli-test\"\r\n\r\n"
        "--mailcli-test\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n\r\n"
        "Anexos de teste\r\n"
        "--mailcli-test\r\n"
        "Content-Type: text/plain; name=\"first.txt\"\r\n"
        "Content-Disposition: attachment; filename=\"first.txt\"\r\n"
        "Content-Transfer-Encoding: base64\r\n\r\n"
        "SGVsbG8=\r\n"
        "--mailcli-test\r\n"
        "Content-Type: text/plain; name=\"second.txt\"\r\n"
        "Content-Disposition: attachment; filename=\"second.txt\"\r\n"
        "Content-Transfer-Encoding: 7bit\r\n\r\n"
        "World\r\n"
        "--mailcli-test--\r\n";
    static const unsigned char binary_attachment_message[] =
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"mailcli-test\"\r\n\r\n"
        "--mailcli-test\r\n"
        "Content-Type: application/octet-stream; name=\"binary.bin\"\r\n"
        "Content-Disposition: attachment; filename=\"binary.bin\"\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "A\0B\r\n--mailcli-testX\r\nC\r\n\r\n"
        "--mailcli-test--\r\n";
    char line[2048], tag[32];
    if (server->malformed_greeting) {
        (void)ssl_write_all(ssl, "not an IMAP greeting\r\n");
        return;
    }
    if (ssl_write_all(ssl, "* OK local test server ready\r\n") != 0) return;
    if (server->disconnect_after_greeting) return;
    if (server->stall_after_greeting) { sleep(3); return; }
    while (ssl_read_line(ssl, line, sizeof(line)) > 0) {
        tag[0] = '\0';
        (void)sscanf(line, "%31s", tag);
        if (strstr(line, "CAPABILITY") != NULL) {
            if (server->malformed_reply_after_greeting) {
                (void)ssl_write_all(ssl, "malformed capability response\r\n");
                return;
            }
            if (ssl_write_all(ssl, "* CAPABILITY IMAP4rev1 AUTH=PLAIN LOGIN\r\n") != 0) return;
            char response[96];
            (void)snprintf(response, sizeof(response), "%s OK capability complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (strstr(line, "AUTHENTICATE PLAIN") != NULL) {
            if (strchr(line, ' ') != NULL && strstr(line, "PLAIN ") != NULL &&
                strstr(line, "PLAIN \r") == NULL && strstr(line, "PLAIN \n") == NULL) {
                char response[96];
                (void)snprintf(response, sizeof(response), "%s %s\r\n", tag,
                    server->reject_auth ? "NO authentication rejected" : "OK authenticated");
                if (ssl_write_all(ssl, response) != 0) return;
            } else {
                if (ssl_write_all(ssl, "+ \r\n") != 0 ||
                    ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
                char response[96];
                (void)snprintf(response, sizeof(response), "%s %s\r\n", tag,
                    server->reject_auth ? "NO authentication rejected" : "OK authenticated");
                if (ssl_write_all(ssl, response) != 0) return;
            }
        } else if (strstr(line, " LOGIN ") != NULL) {
            char response[96];
            (void)snprintf(response, sizeof(response), "%s %s\r\n", tag,
                server->reject_auth ? "NO authentication rejected" : "OK authenticated");
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (strstr(line, " APPEND ") != NULL) {
            (void)snprintf(server->append_command, sizeof(server->append_command), "%s", line);
            char response[128];
            if (server->reject_append) {
                (void)snprintf(response, sizeof(response), "%s NO append denied\r\n", tag);
                if (ssl_write_all(ssl, response) != 0) return;
                continue;
            }
            char *literal = strrchr(line, '{');
            size_t amount = 0;
            assert(literal && sscanf(literal, "{%zu}", &amount) == 1);
            assert(amount > 0 && amount < sizeof(server->received_message));
            if (ssl_write_all(ssl, "+ ready for literal\r\n") != 0) return;
            size_t used = 0;
            while (used < amount) {
                int got = SSL_read(ssl, server->received_message + used, (int)(amount - used));
                if (got <= 0) return;
                used += (size_t)got;
            }
            server->received_message[used] = '\0';
            if (server->lose_append_reply) return;
            /* libcurl terminates the APPEND command after the counted literal. */
            if (ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
            (void)snprintf(response, sizeof(response), "%s OK [APPENDUID 4242 42] stored\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, "STATUS ") != NULL) {
            char response[128];
            (void)snprintf(response, sizeof(response),
                "* STATUS \"INBOX\" (UIDVALIDITY 4242)\r\n%s OK status complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, " SELECT ") != NULL) {
            char response[160];
            (void)snprintf(response, sizeof(response),
                "* 1 EXISTS\r\n* OK [UIDVALIDITY 4242] selected\r\n%s OK select complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, "UID SEARCH UNDELETED") != NULL) {
            char response[96];
            (void)snprintf(response, sizeof(response), "* SEARCH 10\r\n%s OK search complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if ((server->sync_mode == 2 || server->sync_mode == 3) && strstr(line, "UID FETCH ") != NULL &&
                   strstr(line, "BODY.PEEK[]") != NULL) {
            char response[128];
            const unsigned char *message = server->sync_mode == 3
                ? binary_attachment_message : (const unsigned char *)attachment_message;
            size_t message_length = server->sync_mode == 3
                ? sizeof(binary_attachment_message) - 1U : sizeof(attachment_message) - 1U;
            (void)snprintf(response, sizeof(response), "* 1 FETCH (UID 10 BODY[] {%zu}\r\n",
                message_length);
            if (ssl_write_all(ssl, response) != 0 ||
                ssl_write_bytes(ssl, message, message_length) != 0) return;
            (void)snprintf(response, sizeof(response), ")\r\n%s OK fetch complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, "UID FETCH ") != NULL &&
                   strstr(line, "(UID FLAGS)") != NULL) {
            if (server->oversized_flags) {
                static const char prefix[] = "* 1 FETCH (UID 10 FLAGS (";
                char *response = malloc(2U * 1024U * 1024U + 256U);
                if (response == NULL) return;
                size_t response_length = 2U * 1024U * 1024U + 128U;
                memcpy(response, prefix, sizeof(prefix) - 1U);
                memset(response + sizeof(prefix) - 1U, 'A',
                    response_length - sizeof(prefix) + 1U);
                response[response_length] = '\0';
                (void)ssl_write_all(ssl, response);
                free(response);
                return;
            }
            char response[192];
            (void)snprintf(response, sizeof(response),
                "* 1 FETCH (UID 10 FLAGS (%s%s))\r\n%s OK flags complete\r\n",
                server->remote_read ? "\\Seen" : "",
                server->remote_starred
                    ? (server->remote_read ? " \\Flagged" : "\\Flagged") : "",
                tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (strstr(line, "NOOP") != NULL) {
            char response[96];
            (void)snprintf(response, sizeof(response), "%s OK noop complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (strstr(line, "LOGOUT") != NULL) {
            char response[96];
            (void)snprintf(response, sizeof(response), "* BYE closing\r\n%s OK logout complete\r\n", tag);
            (void)ssl_write_all(ssl, response);
            return;
        } else {
            char response[96];
            (void)snprintf(response, sizeof(response), "%s BAD unexpected command\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        }
    }
}

static void smtp_serve(SSL *ssl, TestServer *server)
{
    char line[2048];
    if (server->malformed_greeting) {
        (void)ssl_write_all(ssl, "not an SMTP greeting\r\n");
        return;
    }
    if (ssl_write_all(ssl, "220 localhost ESMTP ready\r\n") != 0) return;
    if (server->disconnect_after_greeting) return;
    if (server->stall_after_greeting) { sleep(3); return; }
    while (ssl_read_line(ssl, line, sizeof(line)) > 0) {
        if (strncasecmp(line, "EHLO ", 5) == 0 || strncasecmp(line, "HELO ", 5) == 0) {
            if (server->malformed_reply_after_greeting) {
                (void)ssl_write_all(ssl, "malformed EHLO response\r\n");
                return;
            }
            if (ssl_write_all(ssl, "250-localhost\r\n250 AUTH PLAIN LOGIN\r\n") != 0) return;
        } else if (strncasecmp(line, "AUTH PLAIN", 10) == 0) {
            const char *initial_response = line + 10;
            while (*initial_response == ' ' || *initial_response == '\t') initial_response++;
            if (*initial_response == '\r' || *initial_response == '\n' || *initial_response == '\0') {
                if (ssl_write_all(ssl, "334 \r\n") != 0 ||
                    ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
            }
            if (ssl_write_all(ssl, server->reject_auth
                    ? "535 5.7.8 authentication rejected\r\n"
                    : "235 2.7.0 authentication successful\r\n") != 0) return;
        } else if (strncasecmp(line, "AUTH LOGIN", 10) == 0) {
            if (ssl_write_all(ssl, "334 VXNlcm5hbWU6\r\n") != 0 ||
                ssl_read_line(ssl, line, sizeof(line)) <= 0 ||
                ssl_write_all(ssl, "334 UGFzc3dvcmQ6\r\n") != 0 ||
                ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
            if (ssl_write_all(ssl, server->reject_auth
                    ? "535 5.7.8 authentication rejected\r\n"
                    : "235 2.7.0 authentication successful\r\n") != 0) return;
        } else if (strncasecmp(line, "NOOP", 4) == 0) {
            if (ssl_write_all(ssl, "250 2.0.0 noop complete\r\n") != 0) return;
        } else if (strncasecmp(line, "QUIT", 4) == 0) {
            (void)ssl_write_all(ssl, "221 2.0.0 bye\r\n");
            return;
        } else if (server->smtp_send_mode && strncasecmp(line, "MAIL FROM:", 10) == 0) {
            if (ssl_write_all(ssl, "250 2.1.0 sender accepted\r\n") != 0) return;
        } else if (server->smtp_send_mode && strncasecmp(line, "RCPT TO:", 8) == 0) {
            if (ssl_write_all(ssl, server->reject_recipient
                    ? "550 5.1.1 recipient rejected\r\n"
                    : "250 2.1.5 recipient accepted\r\n") != 0) return;
        } else if (server->smtp_send_mode && strncasecmp(line, "DATA", 4) == 0) {
            if (server->reject_data) {
                if (ssl_write_all(ssl, "554 5.6.0 message rejected\r\n") != 0) return;
                continue;
            }
            if (ssl_write_all(ssl, "354 end with <CRLF>.<CRLF>\r\n") != 0) return;
            size_t used = 0;
            while (ssl_read_line(ssl, line, sizeof(line)) > 0) {
                if (strcmp(line, ".\r\n") == 0 || strcmp(line, ".\n") == 0) break;
                size_t line_length = strlen(line);
                if (line_length >= sizeof(server->received_message) - used) return;
                memcpy(server->received_message + used, line, line_length);
                used += line_length;
                server->received_message[used] = '\0';
            }
            if (ssl_write_all(ssl, "250 2.0.0 message accepted\r\n") != 0) return;
        } else if (ssl_write_all(ssl, "250 2.0.0 accepted\r\n") != 0) return;
    }
}

static void *test_server_run(void *context)
{
    TestServer *server = context;
    SSL_CTX *ssl_context = SSL_CTX_new(TLS_server_method());
    assert(ssl_context != NULL);
    assert(SSL_CTX_use_certificate_file(ssl_context, server->certificate_path, SSL_FILETYPE_PEM) == 1);
    assert(SSL_CTX_use_PrivateKey_file(ssl_context, server->key_path, SSL_FILETYPE_PEM) == 1);
    int client = accept(server->listener, NULL, NULL);
    assert(client >= 0);
    struct timeval timeout = {.tv_sec = 4, .tv_usec = 0};
    (void)setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    (void)setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    SSL *ssl = SSL_new(ssl_context);
    assert(ssl != NULL && SSL_set_fd(ssl, client) == 1);
    if (SSL_accept(ssl) == 1) {
        if (server->protocol == TEST_IMAP) imap_serve(ssl, server);
        else smtp_serve(ssl, server);
    }
    SSL_free(ssl);
    (void)close(client);
    (void)close(server->listener);
    SSL_CTX_free(ssl_context);
    return NULL;
}

static void create_test_certificate(const char *certificate_path, const char *key_path)
{
    EVP_PKEY_CTX *key_context = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, NULL);
    EVP_PKEY *key = NULL;
    X509 *certificate = X509_new();
    assert(key_context != NULL && certificate != NULL);
    assert(EVP_PKEY_keygen_init(key_context) > 0);
    assert(EVP_PKEY_CTX_set_rsa_keygen_bits(key_context, 2048) > 0);
    assert(EVP_PKEY_keygen(key_context, &key) > 0);
    assert(X509_set_version(certificate, 2) == 1);
    assert(ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1) == 1);
    assert(X509_gmtime_adj(X509_get_notBefore(certificate), 0) != NULL);
    assert(X509_gmtime_adj(X509_get_notAfter(certificate), 3600) != NULL);
    assert(X509_set_pubkey(certificate, key) == 1);
    X509_NAME *name = (X509_NAME *)X509_get_subject_name(certificate);
    assert(X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
        (const unsigned char *)"127.0.0.1", -1, -1, 0) == 1);
    assert(X509_set_issuer_name(certificate, name) == 1);
    X509V3_CTX extension_context;
    X509V3_set_ctx(&extension_context, certificate, certificate, NULL, NULL, 0);
    X509_EXTENSION *extension = X509V3_EXT_conf_nid(NULL, &extension_context,
        NID_basic_constraints, "critical,CA:TRUE");
    assert(extension != NULL && X509_add_ext(certificate, extension, -1) == 1);
    X509_EXTENSION_free(extension);
    extension = X509V3_EXT_conf_nid(NULL, &extension_context,
        NID_subject_alt_name, "IP:127.0.0.1");
    assert(extension != NULL && X509_add_ext(certificate, extension, -1) == 1);
    X509_EXTENSION_free(extension);
    assert(X509_sign(certificate, key, EVP_sha256()) > 0);
    FILE *certificate_file = fopen(certificate_path, "wb");
    FILE *key_file = fopen(key_path, "wb");
    assert(certificate_file != NULL && key_file != NULL);
    assert(PEM_write_X509(certificate_file, certificate) == 1);
    assert(PEM_write_PrivateKey(key_file, key, NULL, NULL, 0, NULL, NULL) == 1);
    assert(fclose(certificate_file) == 0 && fclose(key_file) == 0);
    X509_free(certificate);
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(key_context);
}

static int start_server(TestServer *server, TestProtocol protocol, int reject_auth,
                        int disconnect_after_greeting, int malformed_greeting,
                        int sync_mode, int remote_read, int remote_starred,
                        int oversized_flags,
                        const char *certificate_path, const char *key_path,
                        pthread_t *thread)
{
    struct sockaddr_in address = {0};
    socklen_t address_length = sizeof(address);
    server->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listener < 0) {
        loopback_unavailable = 1;
        return -1;
    }
    int reuse = 1;
    (void)setsockopt(server->listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(server->listener, (struct sockaddr *)&address, sizeof(address)) != 0) {
        int bind_error = errno;
        (void)close(server->listener);
        if (bind_error == EPERM || bind_error == EACCES) {
            loopback_unavailable = 1;
            return -1;
        }
        errno = bind_error;
        perror("bind loopback test server");
        abort();
    }
    assert(listen(server->listener, 1) == 0);
    assert(getsockname(server->listener, (struct sockaddr *)&address, &address_length) == 0);
    server->port = ntohs(address.sin_port);
    server->protocol = protocol;
    server->reject_auth = reject_auth;
    server->disconnect_after_greeting = disconnect_after_greeting;
    server->stall_after_greeting = next_stall_after_greeting;
    next_stall_after_greeting = 0;
    server->malformed_reply_after_greeting = next_malformed_reply_after_greeting;
    next_malformed_reply_after_greeting = 0;
    server->malformed_greeting = malformed_greeting;
    server->sync_mode = sync_mode;
    server->remote_read = remote_read;
    server->remote_starred = remote_starred;
    server->oversized_flags = oversized_flags;
    server->certificate_path = certificate_path;
    server->key_path = key_path;
    assert(pthread_create(thread, NULL, test_server_run, server) == 0);
    return 0;
}

static void run_auth_case(TestProtocol protocol, int reject_auth, int trust_certificate,
                          const char *certificate_path, const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, protocol, reject_auth, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        trust_certificate ? certificate_path : "", ""};
    char error[256] = {0};
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error))
        : network_smtp_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    if (trust_certificate && !reject_auth && result != 0)
        fprintf(stderr, "%s trusted-certificate auth failed: %s\n",
            protocol == TEST_IMAP ? "IMAP" : "SMTP", error);
    if (!trust_certificate || reject_auth) assert(result != 0);
    else assert(result == 0);
    if (reject_auth) assert(error[0] != '\0');
}

static void run_disconnect_case(TestProtocol protocol, const char *certificate_path,
                                const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, protocol, 0, 1, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0)
        return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char error[256] = {0};
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error))
        : network_smtp_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result != 0);
}

static void run_malformed_greeting_case(TestProtocol protocol,
                                        const char *certificate_path,
                                        const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, protocol, 0, 0, 1, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char error[256] = {0};
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error))
        : network_smtp_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result != 0);
}

static void run_timeout_case(TestProtocol protocol, const char *certificate_path,
                             const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    next_stall_after_greeting = 1;
    if (start_server(&server, protocol, 0, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char error[256] = {0};
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error))
        : network_smtp_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result != 0 && error[0] != '\0');
}

static void run_malformed_reply_case(TestProtocol protocol, const char *certificate_path,
                                     const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    next_malformed_reply_after_greeting = 1;
    if (start_server(&server, protocol, 0, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char error[256] = {0};
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error))
        : network_smtp_authenticate(&account, "test-user", "test-password", 0, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result != 0 && error[0] != '\0');
}

static void run_sync_flags_case(int remote_read, int remote_starred,
                                const char *certificate_path, const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 1, remote_read, remote_starred, 0,
            certificate_path, key_path, &thread) != 0) return;

    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    MailMessage cached[1] = {{0}}, messages[1] = {{0}};
    cached[0].uid = 10;
    cached[0].is_read = !remote_read;
    cached[0].is_starred = !remote_starred;
    (void)snprintf(cached[0].subject, sizeof(cached[0].subject), "Cached message");
    size_t count = 0;
    unsigned long uidvalidity = 0;
    char error[256] = {0};
    int result = network_imap_fetch_mailbox_cached(&account, "test-user", "test-password",
        0, "INBOX", cached, 1, 4242, messages, 1, &count, &uidvalidity,
        error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    if (result != 0)
        fprintf(stderr, "IMAP flag sync failed: %s\n", error);
    assert(result == 0 && count == 1 && uidvalidity == 4242);
    assert(messages[0].uid == 10);
    assert(messages[0].is_read == remote_read && messages[0].is_starred == remote_starred);
}

static void run_oversized_flags_response_case(const char *certificate_path,
                                               const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 1, 0, 0, 1,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    MailMessage cached[1] = {{0}}, messages[1] = {{0}};
    cached[0].uid = 10;
    size_t count = 42;
    unsigned long uidvalidity = 42;
    char error[256] = {0};
    int result = network_imap_fetch_mailbox_cached(&account, "test-user", "test-password",
        0, "INBOX", cached, 1, 4242, messages, 1, &count, &uidvalidity,
        error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result != 0 && count == 0 && uidvalidity == 0);
    assert(strstr(error, "FETCH FLAGS") != NULL);
}

static void run_attachment_download_case(const char *certificate_path,
                                         const char *key_path,
                                         const char *directory,
                                         int create_collision)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 2, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char first_path[512], second_path[512];
    (void)snprintf(first_path, sizeof(first_path), "%s/10-1-first.txt", directory);
    (void)snprintf(second_path, sizeof(second_path), "%s/10-2-second.txt", directory);
    if (create_collision) {
        FILE *existing = fopen(second_path, "wb");
        assert(existing != NULL);
        assert(fputs("keep", existing) >= 0);
        assert(fclose(existing) == 0);
    }

    char filenames[4][256] = {{0}};
    size_t count = 0;
    char error[256] = {0};
    int result = network_imap_download_attachments(&account, "test-user", "test-password",
        0, "INBOX", 10, directory, filenames, 4, &count, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    if (create_collision) {
        assert(result != 0 && count == 0 && error[0] != '\0');
        assert(access(first_path, F_OK) != 0);
        FILE *existing = fopen(second_path, "rb");
        assert(existing != NULL);
        char content[8] = {0};
        assert(fread(content, 1, 4, existing) == 4);
        assert(fclose(existing) == 0);
        assert(strcmp(content, "keep") == 0);
        assert(unlink(second_path) == 0);
    } else {
        assert(result == 0 && count == 2);
        assert(strcmp(filenames[0], "first.txt") == 0);
        assert(strcmp(filenames[1], "second.txt") == 0);
        FILE *first = fopen(first_path, "rb");
        FILE *second = fopen(second_path, "rb");
        assert(first != NULL && second != NULL);
        char first_content[16] = {0}, second_content[16] = {0};
        assert(fread(first_content, 1, sizeof(first_content) - 1, first) == 5);
        assert(fread(second_content, 1, sizeof(second_content) - 1, second) == 5);
        assert(fclose(first) == 0 && fclose(second) == 0);
        assert(strcmp(first_content, "Hello") == 0);
        assert(strcmp(second_content, "World") == 0);
        assert(unlink(first_path) == 0 && unlink(second_path) == 0);
    }
}

static void run_binary_attachment_download_case(const char *certificate_path,
                                               const char *key_path,
                                               const char *directory)
{
    static const unsigned char expected[] = {
        'A', 0, 'B', '\r', '\n', '-', '-', 'm', 'a', 'i', 'l', 'c', 'l', 'i', '-',
        't', 'e', 's', 't', 'X', '\r', '\n', 'C', '\r', '\n'
    };
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 3, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char path[1024], filenames[2][256] = {{0}}, error[256] = {0};
    size_t count = 0;
    (void)snprintf(path, sizeof(path), "%s/10-1-binary.bin", directory);
    int result = network_imap_download_attachments(&account, "test-user", "test-password",
        0, "INBOX", 10, directory, filenames, 2, &count, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(result == 0 && count == 1 && strcmp(filenames[0], "binary.bin") == 0);
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    unsigned char actual[sizeof(expected) + 1U];
    size_t actual_length = fread(actual, 1, sizeof(actual), file);
    assert(fclose(file) == 0);
    assert(actual_length == sizeof(expected));
    assert(memcmp(actual, expected, sizeof(expected)) == 0);
    assert(unlink(path) == 0);
}

static void run_smtp_send_case(const char *certificate_path, const char *key_path,
                               const char *attachment_path,
                               int reject_recipient, int reject_data)
{
    TestServer server = {.smtp_send_mode = 1,
        .reject_recipient = reject_recipient, .reject_data = reject_data};
    pthread_t thread;
    if (start_server(&server, TEST_SMTP, 0, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"sender@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char error[256] = {0};
    int result = network_smtp_send_full(&account, "test-user", "test-password", 0,
        "recipient@example.invalid", "SMTP integration test",
        "First line\nSecond line", NULL, attachment_path, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    if (reject_recipient || reject_data) {
        assert(result != 0 && error[0] != '\0');
        if (reject_recipient) assert(server.received_message[0] == '\0');
    } else {
        assert(result == 0);
        assert(strstr(server.received_message, "From: <sender@example.invalid>\r\n") != NULL);
        assert(strstr(server.received_message, "To: <recipient@example.invalid>\r\n") != NULL);
        assert(strstr(server.received_message, "Subject: SMTP integration test\r\n") != NULL);
        assert(strstr(server.received_message, "First line\r\nSecond line\r\n") != NULL);
        if (attachment_path != NULL) {
            assert(strstr(server.received_message, "Content-Type: multipart/mixed;") != NULL);
            assert(strstr(server.received_message,
                "Content-Disposition: attachment; filename=\"smtp-test.txt\"") != NULL);
            assert(strstr(server.received_message, "SGVsbG8gYXR0YWNobWVudA==") != NULL);
        }
    }
}

static void run_sent_copy_case(const char *certificate, const char *key,
                                const char *attachment, int reject, int lose_reply,
                                int trust_imap)
{
    TestServer smtp = {.smtp_send_mode = 1}, imap = {
        .reject_append = reject, .lose_append_reply = lose_reply};
    pthread_t smtp_thread, imap_thread;
    if (start_server(&smtp, TEST_SMTP, 0, 0, 0, 0, 0, 0, 0,
            certificate, key, &smtp_thread) != 0) return;
    assert(start_server(&imap, TEST_IMAP, 0, 0, 0, 0, 0, 0, 0,
        certificate, key, &imap_thread) == 0);
    Account account = {"sender@example.invalid", "test", "127.0.0.1", imap.port,
        "127.0.0.1", smtp.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, certificate, ""};
    /* A different hostname is not in the synthetic certificate's IP SAN. */
    if (!trust_imap) account.imap_host = "localhost";
    char error[256];
    int result = network_smtp_send_with_copy(&account, "test-user", "test-password", 0,
        "recipient@example.invalid", "Sent copy test", "Body\nSecond line", NULL,
        attachment, error, sizeof(error), NULL, "test-user", "Sent Items");
    assert(pthread_join(smtp_thread, NULL) == 0);
    assert(pthread_join(imap_thread, NULL) == 0);
    assert(smtp.received_message[0]);
    if (reject || lose_reply || !trust_imap) {
        assert(result == 1);
        assert(strstr(error, "SMTP accepted") && strstr(error, "Do not resend"));
    } else assert(result == 0);
    if (trust_imap) assert(strstr(imap.append_command, "APPEND \"Sent Items\"") != NULL);
    if (!reject && trust_imap) assert(strcmp(smtp.received_message, imap.received_message) == 0);
}

int main(void)
{
    (void)signal(SIGPIPE, SIG_IGN);
    char directory[] = "/tmp/mailcli-protocol-test-XXXXXX";
    assert(mkdtemp(directory) != NULL);
    char certificate_path[512], key_path[512];
    (void)snprintf(certificate_path, sizeof(certificate_path), "%s/cert.pem", directory);
    (void)snprintf(key_path, sizeof(key_path), "%s/key.pem", directory);
    char attachment_directory[512];
    (void)snprintf(attachment_directory, sizeof(attachment_directory), "%s/attachments", directory);
    assert(mkdir(attachment_directory, S_IRWXU) == 0);
    char smtp_attachment_path[512];
    (void)snprintf(smtp_attachment_path, sizeof(smtp_attachment_path), "%s/smtp-test.txt", directory);
    FILE *smtp_attachment = fopen(smtp_attachment_path, "wb");
    assert(smtp_attachment != NULL);
    assert(fputs("Hello attachment", smtp_attachment) >= 0);
    assert(fclose(smtp_attachment) == 0);
    create_test_certificate(certificate_path, key_path);
    run_auth_case(TEST_IMAP, 0, 1, certificate_path, key_path);
    run_auth_case(TEST_IMAP, 1, 1, certificate_path, key_path);
    run_auth_case(TEST_IMAP, 0, 0, certificate_path, key_path);
    run_auth_case(TEST_SMTP, 0, 1, certificate_path, key_path);
    run_auth_case(TEST_SMTP, 1, 1, certificate_path, key_path);
    run_auth_case(TEST_SMTP, 0, 0, certificate_path, key_path);
    run_disconnect_case(TEST_IMAP, certificate_path, key_path);
    run_disconnect_case(TEST_SMTP, certificate_path, key_path);
    run_malformed_greeting_case(TEST_IMAP, certificate_path, key_path);
    run_malformed_greeting_case(TEST_SMTP, certificate_path, key_path);
    run_timeout_case(TEST_IMAP, certificate_path, key_path);
    run_timeout_case(TEST_SMTP, certificate_path, key_path);
    run_malformed_reply_case(TEST_IMAP, certificate_path, key_path);
    run_malformed_reply_case(TEST_SMTP, certificate_path, key_path);
    run_sync_flags_case(1, 1, certificate_path, key_path);
    run_sync_flags_case(0, 0, certificate_path, key_path);
    run_sync_flags_case(1, 0, certificate_path, key_path);
    run_oversized_flags_response_case(certificate_path, key_path);
    run_attachment_download_case(certificate_path, key_path, attachment_directory, 0);
    run_attachment_download_case(certificate_path, key_path, attachment_directory, 1);
    run_binary_attachment_download_case(certificate_path, key_path, attachment_directory);
    run_smtp_send_case(certificate_path, key_path, NULL, 0, 0);
    run_smtp_send_case(certificate_path, key_path, NULL, 1, 0);
    run_smtp_send_case(certificate_path, key_path, NULL, 0, 1);
    run_smtp_send_case(certificate_path, key_path, smtp_attachment_path, 0, 0);
    run_sent_copy_case(certificate_path, key_path, NULL, 0, 0, 1);
    run_sent_copy_case(certificate_path, key_path, smtp_attachment_path, 0, 0, 1);
    run_sent_copy_case(certificate_path, key_path, NULL, 1, 0, 1);
    run_sent_copy_case(certificate_path, key_path, NULL, 0, 1, 1);
    run_sent_copy_case(certificate_path, key_path, NULL, 0, 0, 0);
    if (loopback_unavailable) {
        assert(unlink(smtp_attachment_path) == 0);
        assert(rmdir(attachment_directory) == 0);
        (void)unlink(certificate_path);
        (void)unlink(key_path);
        (void)rmdir(directory);
        puts("IMAP/SMTP integration tests skipped: loopback sockets are unavailable in this environment");
        return 77;
    }
    assert(unlink(certificate_path) == 0);
    assert(unlink(key_path) == 0);
    assert(unlink(smtp_attachment_path) == 0);
    assert(rmdir(attachment_directory) == 0);
    assert(rmdir(directory) == 0);
    puts("IMAP/SMTP TLS protocol integration tests passed");
    return 0;
}
