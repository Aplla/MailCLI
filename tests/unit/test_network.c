#include "network.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void test_network_input_validation(void)
{
    Account account = {"user@example.org", "user", "imap.example.org/path", 993,
                       "smtp.example.org", 465, MAIL_PROVIDER_CUSTOM,
                       MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    char error[128];
    assert(network_imap_authenticate(&account, account.email, "test-secret", 0, error, sizeof(error)) != 0);
    assert(strstr(error, "inválida") != NULL);
    assert(network_smtp_send(&account, account.email, "test-secret", 0,
        "destino@example.net\r\nBcc: attacker@example.net", "Assunto", "corpo",
        error, sizeof(error)) != 0);
    assert(strstr(error, "inválidos") != NULL);
    assert(network_smtp_send(&account, account.email, "test-secret", 0,
        "destino@example.net", "Assunto\r\nBcc: attacker@example.net", "corpo",
        error, sizeof(error)) != 0);
    assert(strstr(error, "inválidos") != NULL);
    assert(network_smtp_send_full(&account, account.email, "test-secret", 0,
        "destino@example.net", "Assunto", "corpo", NULL,
        "/tmp/mailcli-arquivo-inexistente", error, sizeof(error)) != 0);
    assert(strstr(error, "anexo") != NULL);
    char filenames[2][256] = {{0}};
    size_t downloaded = 0;
    assert(network_imap_download_attachments(&account, account.email, "test-secret", 0,
        "INBOX", 1, "/tmp/mailcli-pasta-inexistente", filenames, 2,
        &downloaded, error, sizeof(error)) != 0);
    assert(strstr(error, "Pasta de destino inválida") != NULL);
}

void test_network_fetch_cache_validation(void)
{
    assert(network_imap_fetch_item_valid(1, 1, 1, 0, 0));
    assert(network_imap_fetch_item_valid(1, 1, 0, 0, 1));
    assert(!network_imap_fetch_item_valid(0, 1, 1, 0, 0));
    assert(!network_imap_fetch_item_valid(1, 0, 1, 0, 0));
    assert(!network_imap_fetch_item_valid(1, 1, 0, 1, 1));
    assert(!network_imap_fetch_item_valid(1, 1, 0, 0, 0));
}

void test_network_remote_search_validation(void)
{
    Account account = {"user@example.org", "user", "imap.example.org", 993,
        "smtp.example.org", 465, MAIL_PROVIDER_CUSTOM,
        MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    MailMessage result[1];
    size_t count = 7;
    char error[128] = {0};
    assert(network_imap_search_mailbox(&account, account.email, "secret", 0,
        "INBOX", "termo\r\nUID STORE 1 +FLAGS (\\Deleted)", result, 1,
        &count, error, sizeof(error)) != 0);
    assert(count == 0);
    assert(strstr(error, "inválido") != NULL);
}

void test_network_message_categories(void)
{
    const char gmail_social[] = "X-GM-LABELS (\\Inbox CATEGORY_SOCIAL)\r\n";
    const char gmail_forums[] = "X-GM-LABELS (CATEGORY_FORUMS)\r\n";
    const char gmail_purchases[] = "X-GM-LABELS (CATEGORY_PURCHASES)\r\n";
    const char mailing_list[] = "List-ID: avisos.exemplo\r\n";
    const char bulk_offer[] = "List-Unsubscribe: <mailto:sair@example.org>\r\n";
    const char plain_headers[] = "From: colega@example.org\r\n";
    assert(network_classify_message_category(gmail_social, sizeof(gmail_social) - 1,
        "notify@example.org", "Aviso", 1) == MAIL_CATEGORY_SOCIAL);
    assert(network_classify_message_category(gmail_forums, sizeof(gmail_forums) - 1,
        "lista@example.org", "Conversa", 1) == MAIL_CATEGORY_FORUMS);
    assert(network_classify_message_category(gmail_purchases, sizeof(gmail_purchases) - 1,
        "loja@example.org", "Seu pedido", 1) == MAIL_CATEGORY_PURCHASES);
    assert(network_classify_message_category(mailing_list, sizeof(mailing_list) - 1,
        "lista@example.org", "Conversa", 0) == MAIL_CATEGORY_FORUMS);
    assert(network_classify_message_category(plain_headers, sizeof(plain_headers) - 1,
        "alerts@facebook.com", "Nova atividade", 0) == MAIL_CATEGORY_SOCIAL);
    assert(network_classify_message_category(bulk_offer, sizeof(bulk_offer) - 1,
        "loja@example.org", "Veja nossas novidades", 0) == MAIL_CATEGORY_PROMOTIONS);
    assert(network_classify_message_category(plain_headers, sizeof(plain_headers) - 1,
        "loja@example.org", "Seu pedido foi enviado", 0) == MAIL_CATEGORY_PURCHASES);
    assert(network_classify_message_category(plain_headers, sizeof(plain_headers) - 1,
        "noreply@example.org", "Sua conta foi verificada", 0) == MAIL_CATEGORY_UPDATES);
    assert(network_classify_message_category(plain_headers, sizeof(plain_headers) - 1,
        "colega@example.org", "Olá", 0) == MAIL_CATEGORY_PRIMARY);
}

void test_network_html_to_text(void)
{
    const char html[] = "<html><head><style>body { color: red; }</style></head>"
        "<body><p>Ol\xc3\xa1&nbsp;mundo &amp; amigos</p>"
        "<div><b>Pedido</b> &#35;42</div><script>alert('x')</script></body></html>";
    char output[256];
    (void)network_html_to_text(html, sizeof(html) - 1, output, sizeof(output));
    assert(strcmp(output, "Ol\xc3\xa1 mundo & amigos\nPedido #42") == 0);
}

void test_network_mime_text_decode(void)
{
    const char message[] =
        "From: aviso@example.org\r\n"
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/alternative; boundary=\"partes\"\r\n\r\n"
        "--partes\r\n"
        "Content-Type: text/plain; charset=ISO-8859-1\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n\r\n"
        "Ol=E1, a=E7=E3o correta.\r\n"
        "--partes\r\n"
        "Content-Type: text/html; charset=UTF-8\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n\r\n"
        "<html><head><style>body { color: red; }</style></head>"
        "<body><p>Ol=C3=A1</p></body></html>\r\n"
        "--partes--\r\n";
    char output[512];
    (void)network_extract_text_body(message, sizeof(message) - 1,
                                    output, sizeof(output));
    assert(strcmp(output, "Ol\xc3\xa1, a\xc3\xa7\xc3\xa3o correta.\r\n") == 0);
}

void test_network_mime_large_body(void)
{
    const char headers[] = "Content-Type: text/plain; charset=UTF-8\r\n\r\n";
    const size_t body_size = 100U * 1024U;
    size_t raw_size = sizeof(headers) - 1 + body_size;
    char *raw = malloc(raw_size + 1);
    char *output = malloc(body_size + 1);
    assert(raw != NULL && output != NULL);
    memcpy(raw, headers, sizeof(headers) - 1);
    memset(raw + sizeof(headers) - 1, 'x', body_size);
    raw[raw_size] = '\0';
    assert(network_extract_text_body(raw, raw_size, output, body_size + 1) == body_size);
    assert(output[0] == 'x' && output[body_size - 1] == 'x');
    free(output);
    free(raw);
}

void test_network_mime_imap_wrapper(void)
{
    const char response[] =
        "* 7 FETCH (UID 42 BODY[] {54}\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n\r\n"
        "Texto da mensagem\r\n)\r\n";
    char output[128];
    (void)network_extract_text_body(response, sizeof(response) - 1,
                                    output, sizeof(output));
    assert(strcmp(output, "Texto da mensagem\r\n") == 0);
}
