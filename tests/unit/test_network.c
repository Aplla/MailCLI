#include "network.h"
#include "i18n.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int network_test_mail_buffer_two_writes(size_t response_limit, size_t budget_limit,
                                        size_t first_size, size_t second_size,
                                        size_t *budget_used, int *failed);

void test_network_imap_fetch_flags_parser(void)
{
    unsigned long uid = 0;
    int is_read = 0, is_starred = 0;
    assert(network_parse_imap_fetch_flags(
        "* 8 FETCH (UID 42 FLAGS (\\Seen \\Flagged))", &uid, &is_read, &is_starred) == 1);
    assert(uid == 42 && is_read && is_starred);
    assert(network_parse_imap_fetch_flags(
        "* 9 FETCH (UID 43 FLAGS (\\Answered))", &uid, &is_read, &is_starred) == 1);
    assert(uid == 43 && !is_read && !is_starred);
    assert(network_parse_imap_fetch_flags("* 9 FETCH (UID 0 FLAGS ())",
        &uid, &is_read, &is_starred) == 0);
    assert(network_parse_imap_fetch_flags("* 9 FETCH (UID 43 FLAGS (\\Seen",
        &uid, &is_read, &is_starred) == 0);
}

void test_network_imap_mailbox_utf7(void)
{
    char encoded[512], decoded[256];
    const char *name = "INBOX/Enviados & São Paulo/東京 📧";
    assert(network_imap_mailbox_encode_utf7(name, encoded, sizeof(encoded)) == 0);
    assert(strstr(encoded, "&-") != NULL);
    assert(network_imap_mailbox_decode_utf7(encoded, decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, name) == 0);
    assert(network_imap_mailbox_decode_utf7("&U,BTFw-", decoded, sizeof(decoded)) == 0);
    assert(strcmp(decoded, "台北") == 0);
    assert(network_imap_mailbox_decode_utf7("&bad?-", decoded, sizeof(decoded)) != 0);
    assert(network_imap_mailbox_encode_utf7(name, encoded, 2) != 0 && encoded[0] == '\0');
}

void test_network_apply_remote_flags(void)
{
    MailMessage message = {.is_read = 0, .is_starred = 1};
    network_apply_remote_flags(&message, 0, 1, 0);
    assert(message.is_read == 0 && message.is_starred == 1);
    network_apply_remote_flags(&message, 1, 1, 0);
    assert(message.is_read == 1 && message.is_starred == 0);
}

void test_network_sync_cancel_before_connect(void)
{
    Account account = {"cancel@example.invalid", "cancel", "127.0.0.1", 993,
        "127.0.0.1", 465, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    atomic_bool cancel_requested = ATOMIC_VAR_INIT(1);
    MailMessage messages[1] = {{0}};
    size_t count = 42;
    unsigned long uidvalidity = 42;
    char error[128] = {0};
    assert(network_imap_fetch_mailbox_cached_cancelable(&account, "user", "secret", 0,
        "INBOX", NULL, 0, 0, messages, 1, &count, &uidvalidity,
        error, sizeof(error), &cancel_requested) == -1);
    assert(count == 0 && uidvalidity == 0);
    assert(strcmp(error, _("Sincronização cancelada.")) == 0);
}

void test_network_smtp_cancel_before_connect(void)
{
    Account account = {"cancel@example.invalid", "cancel", "127.0.0.1", 993,
        "127.0.0.1", 65534, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    atomic_bool cancel_requested = ATOMIC_VAR_INIT(1);
    char error[128] = {0};
    assert(network_smtp_send_full_cancelable(&account, "user", "synthetic-secret", 0,
        "recipient@example.invalid", "cancel test", "body", NULL, NULL,
        error, sizeof(error), &cancel_requested) != 0);
    assert(error[0] != '\0');
}

void test_network_mailbox_list_cancel_before_connect(void)
{
    Account account = {"cancel@example.invalid", "cancel", "127.0.0.1", 993,
        "127.0.0.1", 65534, MAIL_PROVIDER_CUSTOM, MAIL_SECURITY_IMPLICIT_TLS,
        MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    atomic_bool cancel_requested = ATOMIC_VAR_INIT(1);
    char mailboxes[2][256] = {{0}}, error[128] = {0};
    size_t count = 0;
    assert(network_imap_list_mailboxes_cancelable(&account, "user", "synthetic-secret", 0,
        mailboxes, 2, &count, error, sizeof(error), &cancel_requested) != 0);
    assert(count == 0 && error[0] != '\0');
}

void test_network_mail_buffer_limits(void)
{
    size_t budget_used = 0;
    int failed = 0;
    assert(network_test_mail_buffer_two_writes(16, 8192, 12, 8,
        &budget_used, &failed) == 0);
    assert(failed && budget_used == 4096);
    assert(network_test_mail_buffer_two_writes(20000, 8192, 4096, 4096,
        &budget_used, &failed) == 0);
    assert(failed && budget_used == 8192);
}

static size_t read_fixture(const char *path, char **content)
{
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    assert(fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    assert(length >= 0 && (unsigned long)length < 1024UL * 1024UL);
    rewind(file);
    *content = malloc((size_t)length + 1);
    assert(*content != NULL);
    assert(fread(*content, 1, (size_t)length, file) == (size_t)length);
    (*content)[length] = '\0';
    assert(fclose(file) == 0);
    return (size_t)length;
}

void test_network_mime_fixtures(void)
{
    char *raw = NULL;
    char output[256];
    size_t raw_length = read_fixture("tests/fixtures/mime/nested-multipart.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "Hello from nested MIME.") == 0);
    char *bounded_raw = malloc(raw_length);
    assert(bounded_raw != NULL);
    memcpy(bounded_raw, raw, raw_length);
    assert(network_extract_text_body(bounded_raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "Hello from nested MIME.") == 0);
    free(bounded_raw);
    free(raw);

    raw_length = read_fixture("tests/fixtures/mime/malformed-boundary.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) == 0);
    bounded_raw = malloc(raw_length);
    assert(bounded_raw != NULL);
    memcpy(bounded_raw, raw, raw_length);
    assert(network_extract_text_body(bounded_raw, raw_length, output, sizeof(output)) == 0);
    free(bounded_raw);
    free(raw);

    raw_length = read_fixture("tests/fixtures/mime/quoted-printable.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "Primeira linha com espa\xc3\xa7o\nsegunda linha.\n") == 0);
    free(raw);

    raw_length = read_fixture("tests/fixtures/mime/base64-text.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "Base64 fixture body.") == 0);
    free(raw);

    raw_length = read_fixture("tests/fixtures/mime/html-only.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "Ol\xc3\xa1\nA & B") == 0);
    free(raw);

    raw_length = read_fixture("tests/fixtures/mime/multipart-html-fallback.eml", &raw);
    assert(network_extract_text_body(raw, raw_length, output, sizeof(output)) > 0);
    assert(strcmp(output, "HTML fallback body.") == 0);
    free(raw);
}

void test_network_mime_filename_parameters(void)
{
    char filename[256];
    char *fixture = NULL;
    size_t fixture_length = read_fixture("tests/fixtures/mime/rfc2231-attachment.eml", &fixture);
    const char *disposition = strstr(fixture, "Content-Disposition: ");
    assert(disposition != NULL);
    disposition += strlen("Content-Disposition: ");
    const char *disposition_end = strchr(disposition, '\n');
    assert(disposition_end != NULL);
    if (disposition_end > disposition && disposition_end[-1] == '\r') disposition_end--;
    char disposition_value[512];
    size_t disposition_length = (size_t)(disposition_end - disposition);
    assert(disposition_length < sizeof(disposition_value));
    memcpy(disposition_value, disposition, disposition_length);
    disposition_value[disposition_length] = '\0';
    assert(network_decode_mime_filename(disposition_value, NULL,
        filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "relat\xc3\xb3rio anual.pdf") == 0);
    assert(fixture_length > disposition_length);
    free(fixture);

    assert(network_decode_mime_filename(
        "attachment; filename=\"fallback.txt\"; filename*=UTF-8''caf%C3%A9%20rapport.pdf",
        NULL, filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "caf\xc3\xa9 rapport.pdf") == 0);
    assert(network_decode_mime_filename(NULL,
        "application/octet-stream; name*=UTF-8'en'archive%20final.bin",
        filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "archive final.bin") == 0);
    assert(network_decode_mime_filename(
        "attachment; filename*0*=UTF-8''caf%C3; filename*1*=%A9.pdf",
        NULL, filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "caf\xc3\xa9.pdf") == 0);
    assert(network_decode_mime_filename(
        "attachment; filename*0*=UTF-8''first; filename*2*=last.pdf",
        NULL, filename, sizeof(filename)) == 0);
    assert(network_decode_mime_filename(
        "attachment; filename*=ISO-8859-1''caf%E9.txt",
        NULL, filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "caf\xc3\xa9.txt") == 0);
    assert(network_decode_mime_filename(
        "attachment; filename=\"fallback.txt\"; filename*=UTF-8''bad%QZ",
        NULL, filename, sizeof(filename)) == 1);
    assert(strcmp(filename, "fallback.txt") == 0);
    assert(network_decode_mime_filename("attachment; filename*=X-UNKNOWN''file.bin",
        NULL, filename, sizeof(filename)) == 0);
    assert(filename[0] == '\0');
}

void test_network_input_validation(void)
{
    Account account = {"user@example.org", "user", "imap.example.org/path", 993,
                       "smtp.example.org", 465, MAIL_PROVIDER_CUSTOM,
                       MAIL_SECURITY_IMPLICIT_TLS, MAIL_SECURITY_IMPLICIT_TLS, "", ""};
    char error[128];
    assert(network_imap_authenticate(&account, account.email, "test-secret", 0, error, sizeof(error)) != 0);
    assert(strcmp(error, _("Configuração de servidor inválida.")) == 0);
    assert(network_smtp_send(&account, account.email, "test-secret", 0,
        "destino@example.net\r\nBcc: attacker@example.net", "Assunto", "corpo",
        error, sizeof(error)) != 0);
    assert(strcmp(error, _("Destinatário, assunto ou configuração SMTP inválidos.")) == 0);
    assert(network_smtp_send(&account, account.email, "test-secret", 0,
        "destino@example.net", "Assunto\r\nBcc: attacker@example.net", "corpo",
        error, sizeof(error)) != 0);
    assert(strcmp(error, _("Destinatário, assunto ou configuração SMTP inválidos.")) == 0);
    assert(network_smtp_send_full(&account, account.email, "test-secret", 0,
        "destino@example.net", "Assunto", "corpo", NULL,
        "/tmp/mailcli-arquivo-inexistente", error, sizeof(error)) != 0);
    assert(strcmp(error, _("Não foi possível abrir o anexo ou ele ultrapassa 10 MiB.")) == 0);
    char filenames[2][256] = {{0}};
    size_t downloaded = 0;
    assert(network_imap_download_attachments(&account, account.email, "test-secret", 0,
        "INBOX", 1, "/tmp/mailcli-pasta-inexistente", filenames, 2,
        &downloaded, error, sizeof(error)) != 0);
    assert(strcmp(error, _("Pasta de destino inválida.")) == 0);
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
    assert(strcmp(error, _("Termo de busca remoto inválido.")) == 0);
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
    const char formatting_html[] =
        "<p>Antes&zwnj;&zwj;&#8203;depois &bull; fim&hellip;</p>";
    (void)network_html_to_text(formatting_html, sizeof(formatting_html) - 1,
        output, sizeof(output));
    assert(strcmp(output, "Antes\xe2\x80\x8d" "depois \xe2\x80\xa2 fim\xe2\x80\xa6") == 0);
    const char literal_formatting_html[] = "<p>Antes\xe2\x80\x8b depois</p>";
    (void)network_html_to_text(literal_formatting_html, sizeof(literal_formatting_html) - 1,
        output, sizeof(output));
    assert(strcmp(output, "Antes depois") == 0);
    const char conditional_html[] =
        "<html><body><p>Antes</p><!--[if mso]><p>Oculto</p><![endif]-->"
        "<!--[if !mso]><!--><p>Visível</p><!--<![endif]-->"
        "<p>Depois &eacute;</p></body></html>";
    (void)network_html_to_text(conditional_html, sizeof(conditional_html) - 1,
        output, sizeof(output));
    assert(strcmp(output, "Antes\nVisível\nDepois é") == 0);
    const char escaped_comment[] =
        "<p>Primeiro</p><p>&lt;!--[if false]--&gt;</p><p>Último</p>";
    (void)network_html_to_text(escaped_comment, sizeof(escaped_comment) - 1,
        output, sizeof(output));
    assert(strcmp(output, "Primeiro\nÚltimo") == 0);
    const char structured_html[] =
        "<table><tr><td>Produto</td><td>Valor</td></tr><tr><td>Livro</td><td>10</td></tr></table>"
        "<ul><li>Primeiro</li><li>Segundo</li></ul><pre>Linha 1\nLinha 2</pre>";
    (void)network_html_to_text(structured_html, sizeof(structured_html) - 1,
        output, sizeof(output));
    assert(strcmp(output, "Produto Valor\nLivro 10\n• Primeiro\n• Segundo\nLinha 1\nLinha 2") == 0);
}

void test_network_mime_text_decode(void)
{
    const char plain_conditional[] =
        "From: aviso@example.org\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\n"
        "Antes\r\n<!--[if false]><!-->\r\nTexto <div>literal</div>\r\n"
        "<!--<![endif]-->\r\n<!--[if !mso]>Visível<![endif]-->\r\nDepois\r\n";
    char plain_output[512];
    (void)network_extract_text_body(plain_conditional, sizeof(plain_conditional) - 1,
        plain_output, sizeof(plain_output));
    assert(strcmp(plain_output, "Antes\nTexto <div>literal</div>\nVisível\nDepois\n") == 0);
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
    assert(strcmp(output, "Ol\xc3\xa1, a\xc3\xa7\xc3\xa3o correta.\n") == 0);
}

void test_network_mime_rejects_invalid_transfer_encoding(void)
{
    const char *messages[] = {
        "Content-Type: text/plain\r\nContent-Transfer-Encoding: base64\r\n\r\nSGVsbG8?=",
        "Content-Type: text/plain\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\nBad=QZ",
        "Content-Type: text/plain\r\nContent-Transfer-Encoding: x-unknown\r\n\r\ntext"
    };
    char output[128];
    for (size_t i = 0; i < sizeof(messages) / sizeof(messages[0]); ++i)
        assert(network_extract_text_body(messages[i], strlen(messages[i]), output,
            sizeof(output)) == 0);
}

void test_network_mime_boundary_must_start_a_line(void)
{
    const char message[] =
        "Content-Type: multipart/alternative; boundary=real-boundary\r\n\r\n"
        "--real-boundary\r\nContent-Type: text/plain\r\n\r\n"
        "keep --real-boundaryX inside the text\r\n"
        "--real-boundary\r\nContent-Type: text/plain\r\n\r\n"
        "second part\r\n--real-boundary--\r\n";
    char output[256];
    assert(network_extract_text_body(message, sizeof(message) - 1, output,
        sizeof(output)) > 0);
    assert(strstr(output, "keep --real-boundaryX inside the text") != NULL);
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
    assert(strcmp(output, "Texto da mensagem\n") == 0);
}
