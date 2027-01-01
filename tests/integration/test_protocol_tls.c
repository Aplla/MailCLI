#define _POSIX_C_SOURCE 200809L
#include "network.h"
#include "oauth.h"

#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

typedef enum { TEST_IMAP, TEST_SMTP, TEST_HTTP } TestProtocol;
int oauth_test_post(const char *url, const char *ca, GCancellable *cancel, long timeout_seconds);

typedef struct {
    int starttls, oauth2, oauth_scenario;
    unsigned long uidnext, validity, missing_uid;
    atomic_int discoveries, headers;
    atomic_int condstore_fetches, ordinary_flag_fetches;
    int listener;
    int port;
    TestProtocol protocol;
    int reject_auth;
    int disconnect_after_greeting;
    int stall_after_greeting;
    atomic_bool stalled;
    int malformed_reply_after_greeting;
    int malformed_greeting;
    int sync_mode;
    int remote_read;
    int remote_starred;
    int oversized_flags;
    int batch_mode;
    unsigned int search_total;
    unsigned long fail_uid;
    int disconnect_fetch;
    unsigned long large_uid;
    size_t header_size;
    size_t large_size;
    int malformed_search;
    atomic_bool stop;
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
static int next_batch_mode;

void network_test_buffer_configure(size_t budget, size_t allocations_left);
void network_test_buffer_metrics(size_t *live, size_t *peak);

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

#include "oauth_mock.h"

static void check_xoauth2(const char *encoded)
{
    unsigned char decoded[2048];
    size_t length = strcspn(encoded, "\r\n");
    assert(length < sizeof(decoded) && length % 4 == 0);
    int n = EVP_DecodeBlock(decoded, (const unsigned char *)encoded, (int)length);
    assert(n > 0 && (size_t)n < sizeof(decoded));
    decoded[n] = 0;
    assert(strstr((char *)decoded, "user=user@example.invalid\1auth=Bearer synthetic-token\1\1"));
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
    if (!server->starttls && ssl_write_all(ssl, "* OK local test server ready\r\n") != 0) return;
    if (server->disconnect_after_greeting) return;
    if (server->stall_after_greeting) { atomic_store(&server->stalled, 1); sleep(3); return; }
    while (ssl_read_line(ssl, line, sizeof(line)) > 0) {
        tag[0] = '\0';
        (void)sscanf(line, "%31s", tag);
        if (strstr(line, "CAPABILITY") != NULL) {
            if (server->malformed_reply_after_greeting) {
                (void)ssl_write_all(ssl, "malformed capability response\r\n");
                return;
            }
            const char *capabilities = (server->sync_mode >= 6 && server->sync_mode <= 8)
                ? "* CAPABILITY IMAP4rev1 CONDSTORE AUTH=PLAIN AUTH=XOAUTH2 LOGIN\r\n"
                : "* CAPABILITY IMAP4rev1 AUTH=PLAIN AUTH=XOAUTH2 LOGIN\r\n";
            if (ssl_write_all(ssl, capabilities) != 0) return;
            char response[96];
            (void)snprintf(response, sizeof(response), "%s OK capability complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (strstr(line, "AUTHENTICATE XOAUTH2") != NULL) {
            assert(server->oauth2);
            char *encoded = strstr(line, "AUTHENTICATE XOAUTH2") + strlen("AUTHENTICATE XOAUTH2");
            while (*encoded == ' ') encoded++;
            if (*encoded == '\r' || *encoded == '\n') {
                if (ssl_write_all(ssl, "+ \r\n") != 0 || ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
                encoded = line;
            }
            check_xoauth2(encoded);
            char response[96];
            snprintf(response, sizeof(response), "%s %s\r\n", tag,
                server->reject_auth ? "NO authentication rejected" : "OK authenticated");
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
        } else if (server->sync_mode >= 6 && server->sync_mode <= 8 &&
                   strstr(line, "STATUS ") != NULL && strstr(line, "HIGHESTMODSEQ") != NULL) {
            char response[128];
            if (server->sync_mode == 7)
                (void)snprintf(response, sizeof(response), "%s BAD HIGHESTMODSEQ unsupported\r\n", tag);
            else
                (void)snprintf(response, sizeof(response),
                    "* STATUS \"INBOX\" (UIDVALIDITY 4242 UIDNEXT 11 HIGHESTMODSEQ 20)\r\n%s OK status complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode == 8 && strstr(line, "UID FETCH ") != NULL &&
                   strstr(line, "CHANGEDSINCE") != NULL) {
            atomic_fetch_add(&server->condstore_fetches, 1);
            char response[96];
            (void)snprintf(response, sizeof(response), "%s NO CHANGEDSINCE unsupported\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if ((server->sync_mode >= 6 && server->sync_mode <= 8) &&
                   strstr(line, "UID FETCH ") != NULL && strstr(line, "CHANGEDSINCE") != NULL) {
            atomic_fetch_add(&server->condstore_fetches, 1);
            char response[160];
            (void)snprintf(response, sizeof(response),
                "* 1 FETCH (UID 10 FLAGS (\\Seen \\Flagged) MODSEQ (22))\r\n%s OK changed flags complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if ((server->sync_mode >= 6 && server->sync_mode <= 8) &&
                   strstr(line, "UID FETCH ") != NULL && strstr(line, "(UID FLAGS") != NULL) {
            atomic_fetch_add(&server->ordinary_flag_fetches, 1);
            char response[160];
            (void)snprintf(response, sizeof(response),
                "* 1 FETCH (UID 10 FLAGS (\\Seen \\Flagged))\r\n%s OK flags complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode == 4 && strstr(line, "LIST (SPECIAL-USE)") != NULL) {
            char response[192];
            (void)snprintf(response, sizeof(response),
                "* LIST (\\HasNoChildren \\Sent) \"/\" \"Archive/&U,BTFw-\"\r\n"
                "%s OK special-use list complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode == 5 && strstr(line, "LIST (SPECIAL-USE)") != NULL) {
            char response[96];
            (void)snprintf(response, sizeof(response), "%s BAD SPECIAL-USE unsupported\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode == 5 && strstr(line, "LIST \"\" \"*\"") != NULL) {
            char response[160];
            (void)snprintf(response, sizeof(response),
                "* LIST (\\HasNoChildren) \"/\" \"INBOX\"\r\n"
                "%s OK basic list complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, "STATUS ") != NULL) {
            char response[256];
            if (server->uidnext)
                snprintf(response, sizeof(response), "* STATUS \"INBOX\" (UIDVALIDITY %lu UIDNEXT %lu)\r\n%s OK status complete\r\n",
                    server->validity ? server->validity : 4242UL, server->uidnext, tag);
            else snprintf(response, sizeof(response), "* STATUS \"INBOX\" (UIDVALIDITY 4242)\r\n%s OK status complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, " SELECT ") != NULL) {
            char response[160];
            (void)snprintf(response, sizeof(response),
                "* 1 EXISTS\r\n* OK [UIDVALIDITY 4242] selected\r\n%s OK select complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->batch_mode && strstr(line, "UID SEARCH ") != NULL) {
            if (server->malformed_search) {
                char response[128];
                (void)snprintf(response, sizeof(response), "%s%s OK search complete\r\n",
                    server->malformed_search == 1 ? "" : "* SEARCH 1 2 invalid\r\n", tag);
                if (ssl_write_all(ssl, response) != 0) return;
                continue;
            }
            if (ssl_write_all(ssl, "* SEARCH") != 0) return;
            unsigned long lower = 1, upper = 4294967295UL;
            const char *range = strstr(line, "UID SEARCH UID ");
            if (range) {
                assert(sscanf(range, "UID SEARCH UID %lu:%lu", &lower, &upper) == 2);
                if (lower > 1) atomic_fetch_add(&server->discoveries, 1);
            }
            for (unsigned int uid = 1; uid <= server->search_total; ++uid) {
                if (uid < lower || uid > upper || uid == server->missing_uid) continue;
                char item[32];
                (void)snprintf(item, sizeof(item), " %u", uid);
                if (ssl_write_all(ssl, item) != 0) return;
            }
            char response[96];
            (void)snprintf(response, sizeof(response), "\r\n%s OK search complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->batch_mode && strstr(line, "UID FETCH ") != NULL &&
                   strstr(line, "BODY.PEEK[HEADER]") != NULL) {
            atomic_fetch_add(&server->headers, 1);
            unsigned long uid = 0;
            assert(sscanf(strstr(line, "UID FETCH "), "UID FETCH %lu", &uid) == 1);
            char response[160];
            if (uid == server->fail_uid) {
                if (server->disconnect_fetch) return;
                (void)snprintf(response, sizeof(response), "%s NO fetch rejected\r\n", tag);
                if (ssl_write_all(ssl, response) != 0) return;
                continue;
            }
            size_t length = uid == server->large_uid ? server->large_size : server->header_size;
            char prefix[256];
            int prefix_length = snprintf(prefix, sizeof(prefix),
                "From: sender@example.invalid\r\nSubject: Message %lu\r\nX-Padding: ", uid);
            assert(prefix_length > 0 && (size_t)prefix_length < sizeof(prefix));
            assert(length >= (size_t)prefix_length + 4);
            (void)snprintf(response, sizeof(response),
                "* %lu FETCH (UID %lu FLAGS (\\Seen) BODY[HEADER] {%zu}\r\n", uid, uid, length);
            if (ssl_write_all(ssl, response) != 0 || ssl_write_all(ssl, prefix) != 0) return;
            size_t padding = length - (size_t)prefix_length - 4;
            char chunk[16384];
            memset(chunk, 'x', sizeof(chunk));
            while (padding > 0) {
                size_t amount = padding < sizeof(chunk) ? padding : sizeof(chunk);
                if (ssl_write_bytes(ssl, chunk, amount) != 0) return;
                padding -= amount;
            }
            (void)snprintf(response, sizeof(response), "\r\n\r\n)\r\n%s OK fetch complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->batch_mode && strstr(line, "UID FETCH ") != NULL &&
                   strstr(line, "(UID FLAGS)") != NULL) {
            char *cursor = strstr(line, "UID FETCH ") + strlen("UID FETCH ");
            char response[128];
            do {
                char *end = NULL;
                unsigned long uid = strtoul(cursor, &end, 10);
                assert(end != cursor && uid > 0);
                (void)snprintf(response, sizeof(response),
                    "* 1 FETCH (UID %lu FLAGS (\\Seen))\r\n", uid);
                if (ssl_write_all(ssl, response) != 0) return;
                cursor = end;
                if (*cursor != ',') break;
                cursor++;
            } while (*cursor);
            (void)snprintf(response, sizeof(response), "%s OK flags complete\r\n", tag);
            if (ssl_write_all(ssl, response) != 0) return;
        } else if (server->sync_mode && strstr(line, "UID SEARCH") != NULL) {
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
    if (!server->starttls && ssl_write_all(ssl, "220 localhost ESMTP ready\r\n") != 0) return;
    if (server->disconnect_after_greeting) return;
    if (server->stall_after_greeting) { sleep(3); return; }
    while (ssl_read_line(ssl, line, sizeof(line)) > 0) {
        if (strncasecmp(line, "EHLO ", 5) == 0 || strncasecmp(line, "HELO ", 5) == 0) {
            if (server->malformed_reply_after_greeting) {
                (void)ssl_write_all(ssl, "malformed EHLO response\r\n");
                return;
            }
            if (ssl_write_all(ssl, "250-localhost\r\n250 AUTH PLAIN LOGIN XOAUTH2\r\n") != 0) return;
        } else if (strncasecmp(line, "AUTH XOAUTH2", 12) == 0) {
            assert(server->oauth2);
            const char *encoded = line + 12;
            while (*encoded == ' ') encoded++;
            if (*encoded == '\r' || *encoded == '\n') {
                if (ssl_write_all(ssl, "334 \r\n") != 0 || ssl_read_line(ssl, line, sizeof(line)) <= 0) return;
                encoded = line;
            }
            check_xoauth2(encoded);
            if (ssl_write_all(ssl, server->reject_auth ? "535 rejected\r\n" : "235 authenticated\r\n") != 0) return;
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

typedef struct {
    TestServer *server;
    SSL_CTX *ssl_context;
    int client;
} TestConnection;

static void *serve_connection(void *context)
{
    TestConnection *connection = context;
    struct timeval timeout = {.tv_sec = 4, .tv_usec = 0};
    (void)setsockopt(connection->client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    (void)setsockopt(connection->client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    SSL *ssl = SSL_new(connection->ssl_context);
    assert(ssl != NULL && SSL_set_fd(ssl, connection->client) == 1);
    if (SSL_accept(ssl) == 1) imap_serve(ssl, connection->server);
    SSL_free(ssl);
    (void)close(connection->client);
    return NULL;
}

static int upgrade_tls(int fd, TestProtocol protocol)
{
    const char *greeting = protocol == TEST_IMAP ? "* OK ready\r\n" : "220 ready\r\n";
    if (send(fd, greeting, strlen(greeting), 0) < 0) return -1;
    char line[2048], response[256], tag[32];
    for (;;) {
        size_t n = 0;
        while (n + 1 < sizeof(line)) {
            if (recv(fd, line + n, 1, 0) != 1) return -1;
            if (line[n++] == '\n') break;
        }
        line[n] = 0;
        assert(!strstr(line, "AUTH") && !strstr(line, "LOGIN"));
        if (protocol == TEST_IMAP) {
            assert(sscanf(line, "%31s", tag) == 1);
            if (strstr(line, "STARTTLS")) {
                snprintf(response, sizeof(response), "%s OK begin TLS\r\n", tag);
                return send(fd, response, strlen(response), 0) > 0 ? 0 : -1;
            }
            assert(strstr(line, "CAPABILITY"));
            snprintf(response, sizeof(response), "* CAPABILITY IMAP4rev1 STARTTLS LOGINDISABLED\r\n%s OK capabilities\r\n", tag);
        } else {
            if (strstr(line, "STARTTLS"))
                return send(fd, "220 begin TLS\r\n", 15, 0) > 0 ? 0 : -1;
            assert(strstr(line, "EHLO"));
            snprintf(response, sizeof(response), "250-localhost\r\n250 STARTTLS\r\n");
        }
        if (send(fd, response, strlen(response), 0) < 0) return -1;
    }
}

static void *test_server_run(void *context)
{
    TestServer *server = context;
    SSL_CTX *ssl_context = SSL_CTX_new(TLS_server_method());
    assert(ssl_context != NULL);
    assert(SSL_CTX_use_certificate_file(ssl_context, server->certificate_path, SSL_FILETYPE_PEM) == 1);
    assert(SSL_CTX_use_PrivateKey_file(ssl_context, server->key_path, SSL_FILETYPE_PEM) == 1);
    if (server->oauth_scenario) {
        int count = server->oauth_scenario == 3 ? 3 : 1;
        for (int i = 0; i < count; ++i) {
            struct pollfd descriptor = {.fd = server->listener, .events = POLLIN};
            assert(poll(&descriptor, 1, 6000) > 0);
            int client = accept(server->listener, NULL, NULL); assert(client >= 0);
            struct timeval timeout = {.tv_sec = 4};
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            SSL *ssl = SSL_new(ssl_context); assert(ssl && SSL_set_fd(ssl, client) == 1);
            assert(SSL_accept(ssl) == 1);
            serve_oauth_http(ssl, server->oauth_scenario, i);
            SSL_free(ssl); close(client);
        }
        close(server->listener); SSL_CTX_free(ssl_context); return NULL;
    }
    if (server->batch_mode) {
        TestConnection connections[32];
        pthread_t threads[32];
        size_t count = 0;
        while (!atomic_load(&server->stop)) {
            struct pollfd listener = {.fd = server->listener, .events = POLLIN};
            int ready = poll(&listener, 1, 50);
            if (ready < 0 && errno == EINTR) continue;
            assert(ready >= 0);
            if (ready == 0) continue;
            assert(count < sizeof(connections) / sizeof(connections[0]));
            int client = accept(server->listener, NULL, NULL);
            assert(client >= 0);
            connections[count] = (TestConnection){server, ssl_context, client};
            assert(pthread_create(&threads[count], NULL, serve_connection, &connections[count]) == 0);
            count++;
        }
        for (size_t i = 0; i < count; ++i) assert(pthread_join(threads[i], NULL) == 0);
        (void)close(server->listener);
        SSL_CTX_free(ssl_context);
        return NULL;
    }
    int client = accept(server->listener, NULL, NULL);
    assert(client >= 0);
    struct timeval timeout = {.tv_sec = 4, .tv_usec = 0};
    (void)setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    (void)setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    SSL *ssl = SSL_new(ssl_context);
    assert(ssl != NULL && SSL_set_fd(ssl, client) == 1);
    if ((!server->starttls || upgrade_tls(client, server->protocol) == 0) && SSL_accept(ssl) == 1) {
        if (server->protocol == TEST_HTTP) { atomic_store(&server->stalled, 1); sleep(3); }
        else if (server->protocol == TEST_IMAP) imap_serve(ssl, server);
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
    assert(listen(server->listener, 16) == 0);
    assert(getsockname(server->listener, (struct sockaddr *)&address, &address_length) == 0);
    server->port = ntohs(address.sin_port);
    server->protocol = protocol;
    server->reject_auth = reject_auth;
    server->disconnect_after_greeting = disconnect_after_greeting;
    server->stall_after_greeting = next_stall_after_greeting;
    atomic_init(&server->stalled, 0);
    next_stall_after_greeting = 0;
    server->malformed_reply_after_greeting = next_malformed_reply_after_greeting;
    next_malformed_reply_after_greeting = 0;
    server->malformed_greeting = malformed_greeting;
    server->sync_mode = sync_mode;
    server->batch_mode = server->batch_mode || next_batch_mode;
    next_batch_mode = 0;
    atomic_init(&server->stop, 0);
    server->remote_read = remote_read;
    server->remote_starred = remote_starred;
    server->oversized_flags = oversized_flags;
    server->certificate_path = certificate_path;
    server->key_path = key_path;
    assert(pthread_create(thread, NULL, test_server_run, server) == 0);
    return 0;
}

static void run_oauth_flow(int scenario, const char *certificate_path, const char *key_path)
{
    TestServer server = {.oauth_scenario = scenario};
    pthread_t thread;
    if (start_server(&server, TEST_HTTP, 0, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    oauth_clear_session_cache();
    vault_refresh[0] = 0; vault_rotations = 0; vault_unavailable = scenario == 6;
    if (scenario == 1 || scenario == 2) strcpy(vault_refresh, "old-refresh");
    char base[128]; snprintf(base, sizeof(base), "https://127.0.0.1:%d", server.port);
    oauth_test_services(base, certificate_path, mock_browser);
    Account account = {.email = "user@example.invalid", .oauth_client_id = "synthetic-client",
        .provider = scenario == 3 ? MAIL_PROVIDER_OUTLOOK : scenario >= 5 ? MAIL_PROVIDER_YANDEX : MAIL_PROVIDER_GMAIL};
    OAuthOptions options = {.refresh_only = scenario <= 2, .notify = mock_notice, .read_code = mock_code};
    char access[4096], error[256];
    time_t before = time(NULL);
    int result = oauth_authorize_ex(&account, "synthetic-secret", access, sizeof(access), error, sizeof(error), &options);
    assert(pthread_join(thread, NULL) == 0);
    if (browser_started) { assert(pthread_join(browser_thread, NULL) == 0); browser_started = 0; }
    oauth_test_services(NULL, NULL, NULL);
    if (scenario == 2) assert(result != 0 && !access[0] && vault_rotations == 0);
    else {
        assert(result == 0 && strcmp(access, "synthetic-access") == 0);
        assert(options.expires_in == 120 && options.valid_until >= before + 108);
        if (vault_unavailable) {
            char retained[4096];
            assert(error[0] && oauth_credential_export(account.email, "refresh", retained, sizeof(retained)) == 0);
            assert(strcmp(retained, "rotated-refresh") == 0);
        } else assert(vault_rotations == 1 && strcmp(vault_refresh, "rotated-refresh") == 0);
    }
    oauth_clear_session_cache();
    vault_unavailable = 0; vault_refresh[0] = 0;
}

static void run_extended_auth(TestProtocol protocol, int starttls, int oauth2, int reject,
    const char *certificate_path, const char *key_path)
{
    TestServer server = {.starttls = starttls, .oauth2 = oauth2};
    pthread_t thread;
    if (start_server(&server, protocol, reject, 0, 0, 0, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        starttls ? MAIL_SECURITY_STARTTLS : MAIL_SECURITY_IMPLICIT_TLS,
        starttls ? MAIL_SECURITY_STARTTLS : MAIL_SECURITY_IMPLICIT_TLS, certificate_path, ""};
    char error[256];
    int result = protocol == TEST_IMAP
        ? network_imap_authenticate(&account, account.email, oauth2 ? "synthetic-token" : "password", oauth2, error, sizeof(error))
        : network_smtp_authenticate(&account, account.email, oauth2 ? "synthetic-token" : "password", oauth2, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    assert(reject ? result != 0 : result == 0);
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

static void run_sent_mailbox_discovery_case(int unsupported,
        const char *certificate_path, const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, unsupported ? 5 : 4, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    char mailbox[256] = {0}, error[256] = {0};
    int result = network_imap_find_sent_mailbox(&account, "test-user", "test-password",
        0, mailbox, error, sizeof(error));
    assert(pthread_join(thread, NULL) == 0);
    if (unsupported) {
        assert(result != 0 && mailbox[0] == '\0');
        assert(strstr(error, "SPECIAL-USE") != NULL);
    } else {
        assert(result == 0);
        assert(strcmp(mailbox, "Archive/台北") == 0);
    }
}

static void run_condstore_sync_case(int scenario,
        const char *certificate_path, const char *key_path)
{
    TestServer server = {0};
    pthread_t thread;
    next_batch_mode = 1;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, scenario == 1 ? 7 : scenario == 2 ? 8 : 6,
            0, 0, 0, certificate_path, key_path, &thread) != 0) return;
    server.uidnext = 11;
    server.search_total = 10;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS,
        certificate_path, ""};
    MailMessage cached[1] = {{0}}, messages[1] = {{0}};
    cached[0].uid = 10;
    size_t count = 0;
    unsigned long validity = 0, uidnext = 0, highestmodseq = 0;
    char error[256] = {0};
    int result = network_imap_sync_checkpoint_modseq(&account, "test-user", "test-password",
        0, "INBOX", cached, 1, 4242, messages, 1, &count, &validity,
        error, sizeof(error), NULL, 11, &uidnext, 18, &highestmodseq);
    atomic_store(&server.stop, 1);
    assert(pthread_join(thread, NULL) == 0);
    if (result != 0 || count != 1 || validity != 4242 || uidnext != 11)
        fprintf(stderr, "CONDSTORE sync scenario=%d result=%d count=%zu validity=%lu uidnext=%lu modseq=%lu error=%s\n",
            scenario, result, count, validity, uidnext, highestmodseq, error);
    assert(result == 0 && count == 1 && validity == 4242 && uidnext == 11);
    assert(messages[0].is_read && messages[0].is_starred);
    if (scenario == 1) {
        assert(highestmodseq == 0);
        assert(atomic_load(&server.condstore_fetches) == 0);
        assert(atomic_load(&server.ordinary_flag_fetches) == 1);
    } else if (scenario == 0) {
        assert(highestmodseq == 22);
        assert(atomic_load(&server.condstore_fetches) == 1);
        assert(atomic_load(&server.ordinary_flag_fetches) == 0);
    } else {
        assert(highestmodseq == 20);
        assert(atomic_load(&server.condstore_fetches) == 1);
        assert(atomic_load(&server.ordinary_flag_fetches) == 1);
    }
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
        assert(strstr(server.received_message, "Content-Transfer-Encoding: base64\r\n") != NULL);
        assert(strstr(server.received_message, "Rmlyc3QgbGluZQ0KU2Vjb25kIGxpbmUNCg==\r\n") != NULL);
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

/* Fail UID 5 after the first complete batch (UIDs 9..6). */
typedef enum {
    BATCH_OK, BATCH_OVERSIZED, BATCH_REJECTED, BATCH_DISCONNECTED,
    BATCH_BUDGET_EXHAUSTED, BATCH_ALLOCATION_FAILED,
    BATCH_MISSING_SEARCH, BATCH_MALFORMED_SEARCH
} BatchScenario;

static void run_batch_case(int search, BatchScenario scenario, unsigned int total,
                           size_t capacity, unsigned long cached_validity,
                           const char *certificate_path, const char *key_path)
{
    unsigned long failing_uid = total > 4 ? total - 4 : 1;
    TestServer server = {.batch_mode = 1, .search_total = total,
        .header_size = scenario == BATCH_OK ? 640U * 1024U : 256U};
    if (scenario == BATCH_MISSING_SEARCH || scenario == BATCH_MALFORMED_SEARCH)
        server.malformed_search = scenario == BATCH_MISSING_SEARCH ? 1 : 2;
    if (scenario == BATCH_REJECTED || scenario == BATCH_DISCONNECTED)
        server.fail_uid = failing_uid;
    server.disconnect_fetch = scenario == BATCH_DISCONNECTED;
    if (scenario == BATCH_OVERSIZED || scenario == BATCH_BUDGET_EXHAUSTED) {
        server.large_uid = failing_uid;
        server.large_size = scenario == BATCH_OVERSIZED ? 2U * 1024U * 1024U + 4096U : 32768U;
    }
    atomic_init(&server.stop, 0);
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 1, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, certificate_path, ""};
    MailMessage cached = {.uid = 9, .is_read = 0, .is_starred = 1};
    (void)snprintf(cached.subject, sizeof(cached.subject), "Original cached subject");
    (void)snprintf(cached.body, sizeof(cached.body), "Original cached body");
    MailMessage original = cached;
    MailMessage *messages = calloc(capacity, sizeof(*messages));
    assert(messages != NULL);
    size_t count = 99;
    unsigned long uidvalidity = 99;
    char error[256] = {0};
    size_t budget = scenario == BATCH_BUDGET_EXHAUSTED ? 16384U : 16U * 1024U * 1024U;
    network_test_buffer_configure(budget, scenario == BATCH_ALLOCATION_FAILED ? 4 : SIZE_MAX);
    int result = search
        ? network_imap_search_mailbox(&account, "test-user", "test-password", 0,
            "INBOX", "test", messages, capacity, &count, error, sizeof(error))
        : network_imap_fetch_mailbox_cached(&account, "test-user", "test-password", 0,
            "INBOX", &cached, 1, cached_validity, messages, capacity, &count,
            &uidvalidity, error, sizeof(error));
    atomic_store(&server.stop, 1);
    assert(pthread_join(thread, NULL) == 0);
    size_t live, peak;
    network_test_buffer_metrics(&live, &peak);
    assert(live == 0 && peak <= budget);
    assert(memcmp(&cached, &original, sizeof(cached)) == 0);
    if (scenario == BATCH_OK) {
        if (result != 0) fprintf(stderr, "Batch case failed: %s\n", error);
        assert(result == 0 && count == (total < capacity ? total : capacity));
        /* Nine 640 KiB responses would retain >=9 MiB without batch release. */
        assert(peak <= 4U * 1024U * 1024U);
        if (total > 0) assert(peak >= 1024U * 1024U);
        else assert(peak == 0);
        if (!search) assert(uidvalidity == 4242);
        for (size_t i = 0; i < count; ++i) {
            assert(messages[i].uid == total - i);
            if (!search && cached_validity == 4242 && messages[i].uid == cached.uid) {
                assert(strcmp(messages[i].subject, cached.subject) == 0);
                assert(strcmp(messages[i].body, cached.body) == 0);
                assert(messages[i].is_read && !messages[i].is_starred);
            } else {
                char subject[64];
                (void)snprintf(subject, sizeof(subject), "Message %lu", messages[i].uid);
                assert(strcmp(messages[i].subject, subject) == 0);
            }
        }
    } else {
        assert(result == (search || server.malformed_search ? -1 : MAIL_SYNC_INCOMPLETE));
        assert(count == 0 && error[0] != '\0');
        if (!search) assert(uidvalidity == 0);
    }
    network_test_buffer_configure(0, SIZE_MAX);
    free(messages);
}

typedef struct {
    Account account;
    atomic_bool cancel;
    GCancellable *cancellable;
    int operation, result;
    const char *directory;
} CancelCase;

static void *cancel_transfer(void *context)
{
    CancelCase *test = context;
    MailMessage message = {0};
    char *body = NULL, error[256] = {0}, filenames[2][256];
    size_t length = 0, count = 0;
    switch (test->operation) {
    case 6:
    case 7: {
        char url[128];
        (void)snprintf(url, sizeof(url), "https://127.0.0.1:%d/token", test->account.imap_port);
        test->result = oauth_test_post(url, test->account.tls_ca_file, test->cancellable,
            test->operation == 7 ? 2 : 30);
        break;
    }
    case 0:
        test->result = network_imap_authenticate_cancelable(&test->account,
            "test-user", "synthetic-password", 0, error, sizeof(error), &test->cancel);
        break;
    case 1:
        test->result = network_imap_fetch_message_full_cancelable(&test->account,
            "test-user", "synthetic-password", 0, "INBOX", 10, &message, &body,
            &length, error, sizeof(error), &test->cancel);
        assert(body == NULL && length == 0);
        break;
    case 2:
        test->result = network_imap_search_mailbox_cancelable(&test->account,
            "test-user", "synthetic-password", 0, "INBOX", "test", &message,
            1, &count, error, sizeof(error), &test->cancel);
        assert(count == 0);
        break;
    case 3:
        test->result = network_imap_download_attachments_cancelable(&test->account,
            "test-user", "synthetic-password", 0, "INBOX", 10, test->directory,
            filenames, 2, &count, error, sizeof(error), &test->cancel);
        assert(count == 0);
        break;
    case 4:
        test->result = network_imap_export_message_eml_cancelable(&test->account,
            "test-user", "synthetic-password", 0, "INBOX", 10, test->directory,
            filenames[0], sizeof(filenames[0]), error, sizeof(error), &test->cancel);
        assert(filenames[0][0] == '\0');
        break;
    case 5:
        test->result = network_imap_message_action_mailbox_cancelable(&test->account,
            "test-user", "synthetic-password", 0, "INBOX", 10, MAIL_ACTION_MARK_READ,
            error, sizeof(error), &test->cancel);
        break;
    default: assert(0);
    }
    assert(test->result != 0);
    if (test->operation == 0)
        assert(strstr(error, "abort") != NULL || strstr(error, "cancel") != NULL);
    return NULL;
}

static void run_cancel_transfer_case(int operation, const char *directory,
                                     const char *certificate_path, const char *key_path)
{
    TestServer server = {0};
    pthread_t server_thread, transfer_thread;
    next_stall_after_greeting = 1;
    if (start_server(&server, operation >= 6 ? TEST_HTTP : TEST_IMAP, 0, 0, 0, 1, 0, 0, 0,
            certificate_path, key_path, &server_thread) != 0) return;
    CancelCase test = {.account = {"test@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, certificate_path, ""}, .operation = operation, .directory = directory};
    atomic_init(&test.cancel, 0);
    test.cancellable = g_cancellable_new();
    assert(pthread_create(&transfer_thread, NULL, cancel_transfer, &test) == 0);
    for (int i = 0; i < 2000 && !atomic_load(&server.stalled); ++i) {
        struct timespec delay = {.tv_nsec = 1000000};
        (void)nanosleep(&delay, NULL);
    }
    assert(atomic_load(&server.stalled)); /* TLS connected: cancellation is in flight. */
    struct timespec before, after;
    assert(clock_gettime(CLOCK_MONOTONIC, &before) == 0);
    if (operation != 7) {
        atomic_store(&test.cancel, 1);
        g_cancellable_cancel(test.cancellable);
    }
    assert(pthread_join(transfer_thread, NULL) == 0);
    assert(clock_gettime(CLOCK_MONOTONIC, &after) == 0);
    double elapsed = (double)(after.tv_sec - before.tv_sec) + (double)(after.tv_nsec - before.tv_nsec) / 1e9;
    assert(elapsed < 2.5);
    if (operation == 7) assert(elapsed >= 0.5);
    assert(pthread_join(server_thread, NULL) == 0);
    g_object_unref(test.cancellable);
}

static void run_checkpoint_case(unsigned long previous_validity, unsigned long previous_next,
    unsigned int total, unsigned long next, unsigned long missing, unsigned long fail,
    const char *certificate_path, const char *key_path)
{
    TestServer server = {.batch_mode = 1, .search_total = total, .uidnext = next,
        .missing_uid = missing, .fail_uid = fail, .header_size = 256};
    pthread_t thread;
    if (start_server(&server, TEST_IMAP, 0, 0, 0, 1, 0, 0, 0,
            certificate_path, key_path, &thread) != 0) return;
    Account account = {"user@example.invalid", "test", "127.0.0.1", server.port,
        "127.0.0.1", server.port, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, certificate_path, ""};
    MailMessage cached[9] = {{0}}, messages[32] = {{0}};
    for (size_t i = 0; i < 9; ++i) { cached[i].uid = i + 1; cached[i].category = MAIL_CATEGORY_PRIMARY; }
    unsigned long validity = 0, checkpoint = 0;
    size_t count = 0;
    char error[256];
    int result = network_imap_sync_checkpoint(&account, account.email, "password", 0, "INBOX",
        cached, previous_next ? 9 : 0, previous_validity, messages, 32, &count, &validity,
        error, sizeof(error), NULL, previous_next, &checkpoint);
    atomic_store(&server.stop, 1);
    assert(pthread_join(thread, NULL) == 0);
    if (fail) assert(result != 0 && count == 0 && checkpoint == 0 && validity == 0);
    else {
        if (result != 0 || validity != 4242 || checkpoint != next)
            fprintf(stderr, "checkpoint previous=%lu/%lu next=%lu total=%u: result=%d validity=%lu checkpoint=%lu error=%s\n",
                previous_validity, previous_next, next, total, result, validity, checkpoint, error);
        assert(result == 0 && validity == 4242 && checkpoint == next);
        assert(count == total - (missing > 0 && missing <= total ? 1U : 0U));
        for (size_t i = 0; i < count; ++i) assert(messages[i].is_read && messages[i].uid != missing);
        int reused = previous_validity == 4242 && previous_next != 0;
        unsigned int old_count = reused ? 9U - (missing > 0 && missing <= 9 ? 1U : 0U) : 0;
        assert((unsigned int)atomic_load(&server.headers) == count - old_count);
        assert(atomic_load(&server.discoveries) == (reused && next > previous_next ? 1 : 0));
    }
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
    for (int flow = 1; flow <= 6; ++flow) run_oauth_flow(flow, certificate_path, key_path);
    for (int protocol = TEST_IMAP; protocol <= TEST_SMTP; ++protocol)
        for (int rejected = 0; rejected <= 1; ++rejected) {
            run_extended_auth((TestProtocol)protocol, 1, 0, rejected, certificate_path, key_path);
            run_extended_auth((TestProtocol)protocol, 1, 1, rejected, certificate_path, key_path);
            run_extended_auth((TestProtocol)protocol, 0, 1, rejected, certificate_path, key_path);
        }
    run_checkpoint_case(0, 0, 9, 10, 0, 0, certificate_path, key_path);
    run_checkpoint_case(4242, 10, 9, 10, 3, 0, certificate_path, key_path);
    run_checkpoint_case(4242, 10, 19, 20, 11, 0, certificate_path, key_path);
    run_checkpoint_case(4241, 10, 9, 10, 0, 0, certificate_path, key_path);
    run_checkpoint_case(4242, 10, 19, 20, 11, 14, certificate_path, key_path);
    run_checkpoint_case(4242, 10, 19, 20, 11, 0, certificate_path, key_path);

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
    run_sent_mailbox_discovery_case(0, certificate_path, key_path);
    run_sent_mailbox_discovery_case(1, certificate_path, key_path);
    run_condstore_sync_case(0, certificate_path, key_path);
    run_condstore_sync_case(1, certificate_path, key_path);
    run_condstore_sync_case(2, certificate_path, key_path);
    run_oversized_flags_response_case(certificate_path, key_path);
    run_batch_case(1, BATCH_OK, 0, 9, 0, certificate_path, key_path);
    run_batch_case(1, BATCH_OK, 9, 3, 0, certificate_path, key_path);
    run_batch_case(1, BATCH_OK, 9, 9, 0, certificate_path, key_path);
    for (int scenario = BATCH_OVERSIZED; scenario <= BATCH_MALFORMED_SEARCH; ++scenario) {
        run_batch_case(1, (BatchScenario)scenario, 9, 9, 0, certificate_path, key_path);
        run_batch_case(0, (BatchScenario)scenario, 9, 9, 4242, certificate_path, key_path);
        run_batch_case(0, (BatchScenario)scenario, 9, 9, 4241, certificate_path, key_path);
    }
    run_batch_case(0, BATCH_OK, 9, 9, 4242, certificate_path, key_path);
    run_batch_case(0, BATCH_OK, 9, 9, 4241, certificate_path, key_path);
    for (int operation = 0; operation < 8; ++operation)
        run_cancel_transfer_case(operation, attachment_directory, certificate_path, key_path);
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
