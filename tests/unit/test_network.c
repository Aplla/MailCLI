#include "network.h"

#include <assert.h>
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
