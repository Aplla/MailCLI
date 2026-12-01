#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdarg.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <locale.h>
#include <unistd.h>
#include <glib.h>

#include "network.h"
#include "cli.h"
#include "oauth.h"
#include "storage.h"
#include "i18n.h"

/* Keep command output localized, including less common error paths. */
static int cli_printf(const char *format, ...)
    __attribute__((format(printf, 1, 2)));
static int cli_fprintf(FILE *stream, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
static int cli_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vprintf(_(format), args);
    va_end(args);
    return result;
}
static int cli_fprintf(FILE *stream, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = vfprintf(stream, _(format), args);
    va_end(args);
    return result;
}
#define puts(text) puts(_(text))
#define fputs(text, stream) fputs(_(text), (stream))
#define printf(...) cli_printf(__VA_ARGS__)
#define fprintf(...) cli_fprintf(__VA_ARGS__)

#define MAILCLI_VERSION "1.1"
#define MAILCLI_BOX_INNER_WIDTH 77

static int choose_oauth_login(void);
static void print_imap_auth_error(const Account *account, const char *email, const char *error);
static void format_localized_date(const char *source, char output[64]);
static int unicode_ui_enabled(void);
static int print_accounts(sqlite3 *db);
static void print_notice(const char *title, const char *message);
static void print_error_message(const char *message);
static void print_text_lines(const char *title, const char *const *lines, size_t count);
static void box_open(const char *title);
static void box_line(const char *text);
static void box_wrapped_text(const char *text, const char *continuation_prefix);
static void box_section(const char *title);
static void box_close(void);


static void print_help(const char *program)
{
    if (unicode_ui_enabled()) {
        box_open(_("MAILCLI — CORREIO NO TERMINAL"));
        box_line("");
        box_section(_("INÍCIO"));
        box_line(_("mailcli                                      Mostra esta ajuda."));
        box_line(_("mailcli --tui                                Abre a interface interativa."));
        box_line("");
        box_section(_("CONTAS"));
        box_line(_("mailcli accounts                             Lista as contas cadastradas."));
        box_line(_("mailcli account-add EMAIL                    Cadastra uma conta."));
        box_line(_("mailcli account-remove EMAIL                 Remove uma conta cadastrada."));
        box_line(_("mailcli oauth-client EMAIL CLIENT_ID         Configura o aplicativo OAuth."));
        box_line(_("mailcli login EMAIL [--oauth2]               Testa IMAP e SMTP."));
        box_line("");
        box_section(_("CORREIO"));
        box_line(_("mailcli folders EMAIL                       Lista pastas remotas."));
        box_line(_("mailcli contacts EMAIL                       Lista contatos recentes."));
        box_line(_("mailcli inbox EMAIL [opções]                 Lista e filtra mensagens."));
        box_line(_("mailcli search EMAIL TERMO                   Pesquisa no servidor IMAP."));
        box_line(_("mailcli read EMAIL UID                       Mostra uma mensagem completa."));
        box_line(_("mailcli act EMAIL UID AÇÃO                   Altera o estado de uma mensagem."));
        box_line(_("mailcli attachments EMAIL UID                Baixa os anexos da mensagem."));
        box_line(_("mailcli send EMAIL --to ENDEREÇO             Envia uma mensagem."));
        box_line(_("mailcli reply EMAIL UID --body TEXTO         Responde ao remetente."));
        box_line(_("mailcli forward EMAIL UID PARA --body TEXTO  Encaminha uma mensagem."));
        box_line(_("mailcli draft EMAIL show|send|clear|save     Gerencia o rascunho local."));
        box_line("");
        box_section(_("OPÇÕES"));
        box_line(_("mailcli -h ou --help                         Mostra esta ajuda."));
        box_line(_("mailcli --version                            Mostra a versão instalada."));
        box_line(_("mailcli -l LOCALE                            Altera o idioma (en_US, pt_BR, es_ES)."));
        box_line(_("MAILCLI_UI=plain desativa as molduras."));
        box_line(_("MAILCLI_UI=unicode força as molduras Unicode."));
        box_line(_("Senhas são digitadas sem eco; tokens OAuth ficam no cofre do sistema."));
        box_line("");
        box_close();
        return;
    }
    printf(_("MailCLI %s — e-mail no terminal"), MAILCLI_VERSION);
    putchar('\n'); putchar('\n');
    puts(_("COMO COMEÇAR"));
    printf("  %-40s %s\n", program, _("Abre esta ajuda."));
    printf("  %-40s %s\n", "mailcli --tui", _("Abre a interface interativa."));
    putchar('\n'); puts(_("CONTAS"));
    printf("  %-40s %s\n", "mailcli accounts", _("Lista as contas cadastradas."));
    printf("  %-40s %s\n", "mailcli account-add ...", _("Cadastra servidores de uma conta."));
    printf("  %-40s %s\n", "mailcli account-remove EMAIL", _("Remove uma conta cadastrada."));
    printf("  %-40s %s\n", "mailcli oauth-client EMAIL CLIENT_ID", _("Configura o aplicativo OAuth da conta."));
    printf("  %-40s %s\n", "mailcli login EMAIL", _("Testa o acesso IMAP e SMTP."));
    putchar('\n'); puts(_("CORREIO"));
    printf("  %-40s %s\n", "mailcli folders EMAIL", _("Lista pastas remotas."));
    printf("  %-40s %s\n", "mailcli contacts EMAIL", _("Lista contatos recentes."));
    printf("  %-40s %s\n", "mailcli inbox EMAIL [options]", _("Lista e filtra mensagens."));
    printf("  %-40s %s\n", "mailcli search EMAIL TERM [options]", _("Pesquisa no servidor IMAP."));
    printf("  %-40s %s\n", "mailcli read EMAIL UID [options]", _("Mostra uma mensagem completa."));
    printf("  %-40s %s\n", "mailcli act EMAIL UID ACTION [options]", _("Altera o estado de uma mensagem."));
    printf("  %-40s %s\n", "mailcli attachments EMAIL UID [options]", _("Baixa os anexos da mensagem."));
    printf("  %-40s %s\n", "mailcli send EMAIL --to ADDRESS ...", _("Envia uma mensagem."));
    printf("  %-40s %s\n", "mailcli reply EMAIL UID --body TEXT", _("Responde ao remetente."));
    printf("  %-40s %s\n", "mailcli forward EMAIL UID TO --body TEXT", _("Encaminha uma mensagem."));
    printf("  %-40s %s\n", "mailcli draft EMAIL show|send|clear|save", _("Gerencia o rascunho local."));
    putchar('\n'); puts(_("OPÇÕES"));
    printf("  %-40s %s\n", "-h, --help", _("Mostra esta ajuda."));
    printf("  %-40s %s\n", "--version", _("Mostra a versão instalada."));
    printf("  %-40s %s\n", "-l LOCALE", _("Altera o idioma (en_US, pt_BR, es_ES)."));
    putchar('\n'); puts(_("Use --tui para abrir a interface interativa."));
    puts(_("No terminal UTF-8, as listas e os resultados usam molduras Unicode."));
    puts(_("MAILCLI_UI=plain desativa as molduras; MAILCLI_UI=unicode força esse visual."));
    puts(_("Senhas não são exibidas; tokens OAuth ficam no cofre de credenciais do sistema."));
}

static void print_login_help(const char *program)
{
    char usage[128];
    (void)snprintf(usage, sizeof(usage), _("Uso: %s login EMAIL [--oauth2]"), program);
    const char *lines[] = {
        usage,
        _("Testa autenticação IMAP e SMTP de uma conta cadastrada."),
        _("Sem --oauth2, solicita senha ou senha específica de aplicativo."),
        _("Com --oauth2, inicia a autorização no navegador."),
        _("Pode solicitar o segredo do aplicativo sem exibi-lo ou gravá-lo."),
        _("Configure o ID com: mailcli oauth-client EMAIL CLIENT_ID."),
        _("OAuth integrado: Gmail, Outlook pessoal e Yandex.")
    };
    print_text_lines(_("LOGIN"), lines, sizeof(lines) / sizeof(lines[0]));
}

static int read_secret(const char *prompt, char *buffer, size_t capacity)
{
    struct termios original;
    struct termios hidden;
    int result = -1;
    if (!isatty(STDIN_FILENO) || capacity < 2 || capacity > (size_t)INT_MAX ||
        tcgetattr(STDIN_FILENO, &original) != 0) return -1;
    hidden = original;
    hidden.c_lflag &= (tcflag_t)~ECHO;
    fputs(prompt, stderr);
    (void)fflush(stderr);
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0) return -1;
    if (fgets(buffer, (int)capacity, stdin) != NULL) {
        if (strchr(buffer, '\n') == NULL) {
            int ch = getchar();
            if (ch != '\n' && ch != EOF) {
                while (ch != '\n' && ch != EOF) ch = getchar();
                buffer[0] = '\0';
            }
        }
        buffer[strcspn(buffer, "\r\n")] = '\0';
        result = buffer[0] == '\0' ? -1 : 0;
    }
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &original) != 0) result = -1;
    fputc('\n', stderr);
    if (result != 0) memset(buffer, 0, capacity);
    return result;
}

static int read_optional_secret(const char *prompt, char *buffer, size_t capacity)
{
    struct termios original, hidden;
    if (!isatty(STDIN_FILENO) || capacity < 2 || capacity > (size_t)INT_MAX ||
        tcgetattr(STDIN_FILENO, &original) != 0) return -1;
    hidden = original;
    hidden.c_lflag &= (tcflag_t)~ECHO;
    fputs(prompt, stderr);
    (void)fflush(stderr);
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0) return -1;
    int ok = fgets(buffer, (int)capacity, stdin) != NULL;
    if (ok && strchr(buffer, '\n') == NULL) {
        int ch = getchar();
        if (ch != '\n' && ch != EOF) {
            while (ch != '\n' && ch != EOF) ch = getchar();
            ok = 0;
        }
    }
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &original) != 0) ok = 0;
    fputc('\n', stderr);
    if (!ok) {
        memset(buffer, 0, capacity);
        return -1;
    }
    buffer[strcspn(buffer, "\r\n")] = '\0';
    return 0;
}

static int read_login_username(const char *label, const char *default_name, char *buffer, size_t capacity)
{
    if (!isatty(STDIN_FILENO) || capacity < 2 || capacity > (size_t)INT_MAX) return -1;
    if (default_name[0] != '\0') fprintf(stderr, "%s [tecla Enter usa %s]: ", label, default_name);
    else fprintf(stderr, "%s (use o valor do provedor): ", label);
    (void)fflush(stderr);
    if (fgets(buffer, (int)capacity, stdin) == NULL) return -1;
    if (strchr(buffer, '\n') == NULL) {
        int ch = getchar();
        if (ch != '\n' && ch != EOF) {
            while (ch != '\n' && ch != EOF) ch = getchar();
            buffer[0] = '\0';
            return -1;
        }
    }
    buffer[strcspn(buffer, "\r\n")] = '\0';
    if (buffer[0] == '\0') (void)snprintf(buffer, capacity, "%s", default_name);
    return buffer[0] == '\0' ? -1 : 0;
}

static void wipe_secret(char *secret, size_t capacity)
{
    volatile char *p = (volatile char *)secret;
    while (capacity-- > 0) *p++ = '\0';
}

static int login_command(int argc, char **argv)
{
    const char *db_path;
    sqlite3 *db = NULL;
    Account account = {0};
    char email[256] = {0};
    char imap_host[256] = {0};
    char smtp_host[256] = {0};
    char tls_ca_file[512] = {0};
    char oauth_client_id[513] = {0};
    char secret[4096] = {0};
    char oauth_client_secret[4096] = {0};
    char imap_username[256] = {0};
    char smtp_username[256] = {0};
    char imap_default[256] = {0};
    char smtp_default[256] = {0};
    char error[256] = {0};
    char smtp_error[256] = {0};
    int oauth2 = argc == 4;
    int saved_password = 1;
    int result = 1;
    if (argc == 3 && strcmp(argv[2], "--help") == 0) {
        print_login_help(argv[0]);
        return 0;
    }
    if ((argc != 3 && argc != 4) || (argc == 4 && strcmp(argv[3], "--oauth2") != 0)) {
        fprintf(stderr, "Uso: %s login EMAIL [--oauth2]\n", argv[0]);
        return 2;
    }
    (void)umask(0077);
    db_path = storage_default_path();
    if (db_path == NULL || storage_open(&db, db_path) != 0) return 1;
    if (storage_account_get(db, argv[2], &account, email, sizeof(email), imap_host, sizeof(imap_host),
                            smtp_host, sizeof(smtp_host), tls_ca_file, sizeof(tls_ca_file), oauth_client_id, sizeof(oauth_client_id)) != 0) {
        fprintf(stderr, "Conta não cadastrada.\n");
        goto done;
    }
    if (account.provider == MAIL_PROVIDER_CUSTOM) {
        ProviderProfile detected_profile;
        if (provider_detect(account.email, &detected_profile) == 1) {
            account.provider = detected_profile.provider;
            (void)storage_account_set_provider(db, account.email, account.provider);
        }
    }
    if (account.provider == MAIL_PROVIDER_OUTLOOK && !oauth2) {
        oauth2 = 1;
    }
    if (!oauth2 && argc == 3 && oauth_client_id[0] != '\0') {
        saved_password = oauth_password_load(account.email, secret, sizeof(secret));
        if (saved_password != 0) {
            int choice = choose_oauth_login();
            if (choice < 0) {
                fputs("Não foi possível ler a forma de autenticação.\n", stderr);
                goto done;
            }
            oauth2 = choice != 0;
        }
    }
    if (provider_default_username(account.provider, email, 0, imap_default, sizeof(imap_default)) != 0 ||
        provider_default_username(account.provider, email, 1, smtp_default, sizeof(smtp_default)) != 0 ||
        read_login_username(_("Usuário IMAP"), imap_default, imap_username, sizeof(imap_username)) != 0 ||
        read_login_username(_("Usuário SMTP"), smtp_default, smtp_username, sizeof(smtp_username)) != 0) {
        fprintf(stderr, "Nome de usuário inválido.\n");
        goto done;
    }
    if (oauth2) {
        if ((!oauth_client_secret_configured(account.email) ||
             (account.provider == MAIL_PROVIDER_YANDEX && !oauth_has_client_secret(account.email))) &&
            isatty(STDIN_FILENO) && read_optional_secret(
                _("Segredo do aplicativo OAuth (Enter se o aplicativo for público): "),
                oauth_client_secret, sizeof(oauth_client_secret)) != 0) {
            fprintf(stderr, "Não foi possível ler o segredo do aplicativo no terminal.\n");
            goto done;
        }
        if (oauth_authorize_with_client_secret(db, &account,
                oauth_client_secret[0] ? oauth_client_secret : NULL,
                secret, sizeof(secret), error, sizeof(error)) != 0) {
            fprintf(stderr, "Não foi possível concluir a autorização. Confira a configuração do aplicativo OAuth e tente novamente.\n");
            goto done;
        }
    } else {
        if (saved_password != 0)
            saved_password = oauth_password_load(account.email, secret, sizeof(secret));
        if (saved_password != 0 && read_secret(
                _("Senha do serviço de e-mail (ou senha específica de aplicativo): "),
                secret, sizeof(secret)) != 0) {
            fprintf(stderr, "Não foi possível ler o segredo do terminal.\n");
            goto done;
        }
    }
    if (network_imap_authenticate(&account, imap_username, secret, oauth2, error, sizeof(error)) != 0) {
        print_imap_auth_error(&account, email, error);
    } else if (network_smtp_authenticate(&account, smtp_username, secret, oauth2, smtp_error, sizeof(smtp_error)) != 0) {
        fprintf(stderr, "A entrada funcionou, mas o envio não foi autenticado. Confira as configurações SMTP.\n");
    } else {
        print_notice("SUCESSO", "Acesso de entrada e de envio confirmado.");
        if (oauth2) (void)oauth_login_mode_store(account.email, "oauth");
        else {
            (void)oauth_login_mode_store(account.email, "password");
            if (oauth_password_store(account.email, secret) != 0)
                fputs("Aviso: a senha não foi guardada no cofre do sistema.\n", stderr);
        }
        result = 0;
    }
done:
    wipe_secret(secret, sizeof(secret));
    wipe_secret(oauth_client_secret, sizeof(oauth_client_secret));
    wipe_secret(imap_username, sizeof(imap_username));
    wipe_secret(smtp_username, sizeof(smtp_username));
    if (db != NULL) sqlite3_close(db);
    return result;
}

static void print_account_help(const char *program, const char *command)
{
    char usage[256];
    if (strcmp(command, "accounts") == 0) {
        (void)snprintf(usage, sizeof(usage), _("Uso: %s accounts"), program);
        const char *lines[] = {usage, _("Mostra contas e servidores configurados neste computador.")};
        print_text_lines(_("CONTAS"), lines, sizeof(lines) / sizeof(lines[0]));
    } else if (strcmp(command, "account-add") == 0) {
        (void)snprintf(usage, sizeof(usage), _("Uso: %s account-add EMAIL [SERVER SETTINGS]"), program);
        const char *lines[] = {usage,
            _("Com apenas o e-mail, tenta preencher servidores conhecidos."),
            _("Provedores desconhecidos pedem configuração manual."),
            _("Não conecta aos servidores nem solicita senhas."),
            _("Na TUI, pressione A para preencher e revisar os dados.")};
        print_text_lines(_("CADASTRAR CONTA"), lines, sizeof(lines) / sizeof(lines[0]));
    } else if (strcmp(command, "oauth-client") == 0) {
        (void)snprintf(usage, sizeof(usage), _("Uso: %s oauth-client EMAIL CLIENT_ID"), program);
        const char *lines[] = {usage, _("Guarda o identificador público do aplicativo OAuth.")};
        print_text_lines(_("OAUTH"), lines, sizeof(lines) / sizeof(lines[0]));
    } else {
        (void)snprintf(usage, sizeof(usage), _("Uso: %s account-remove EMAIL"), program);
        const char *lines[] = {usage, _("Remove do banco local a conta com este endereço.")};
        print_text_lines(_("REMOVER CONTA"), lines, sizeof(lines) / sizeof(lines[0]));
    }
}

static int parse_port(const char *text, int *port)
{
    char *end = NULL;
    long value;
    if (text == NULL || text[0] == '\0') return -1;
    value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 1 || value > 65535) return -1;
    *port = (int)value;
    return 0;
}

static int account_command(int argc, char **argv)
{
    const char *path;
    sqlite3 *db = NULL;
    int result = 1;
    if (argc >= 3 && strcmp(argv[argc - 1], "--help") == 0) {
        print_account_help(argv[0], argv[1]);
        return 0;
    }
    if ((strcmp(argv[1], "accounts") == 0 && argc != 2) ||
        (strcmp(argv[1], "account-remove") == 0 && argc != 3) ||
        (strcmp(argv[1], "oauth-client") == 0 && argc != 4) ||
        (strcmp(argv[1], "account-add") == 0 && argc != 3 && argc != 7)) {
        fprintf(stderr, "Argumentos inválidos para '%s'. Consulte '%s %s --help'.\n", argv[1], argv[0], argv[1]);
        return 2;
    }
    (void)umask(0077);
    path = storage_default_path();
    if (path == NULL || storage_open(&db, path) != 0) return 1;
    if (strcmp(argv[1], "accounts") == 0) {
        result = print_accounts(db) == 0 ? 0 : 1;
    } else if (strcmp(argv[1], "account-remove") == 0) {
        if (storage_account_remove(db, argv[2]) == 0) {
            oauth_forget(argv[2]);
            print_notice("SUCESSO", "Conta removida.");
            result = 0;
        } else {
            fprintf(stderr, "Conta não encontrada ou falha ao remover.\n");
        }
    } else if (strcmp(argv[1], "oauth-client") == 0) {
        char app_secret[4096] = {0};
        if (storage_account_set_oauth_client(db, argv[2], argv[3]) == 0) {
            print_notice("SUCESSO", "Identificador do aplicativo OAuth configurado para a conta.");
            if (isatty(STDIN_FILENO) && read_secret(_("Segredo do aplicativo (Enter se o aplicativo for público): "), app_secret, sizeof(app_secret)) == 0 &&
                oauth_set_client_secret(argv[2], app_secret) != 0) {
                fprintf(stderr, "Identificador salvo; o segredo não foi guardado no cofre do sistema. Informe-o no próximo acesso ou desbloqueie o cofre.\n");
            }
            wipe_secret(app_secret, sizeof(app_secret));
            result = 0;
        }
    } else if (strcmp(argv[1], "account-add") == 0) {
        Account account = {0};
        ProviderProfile profile;
        if (argc == 3) {
            int detected = provider_detect(argv[2], &profile);
            if (detected == 0 && profile.provider == MAIL_PROVIDER_PROTON_UNSUPPORTED) {
                fprintf(stderr, "%s\n", _(profile.login_note));
            } else if (detected != 1) {
                fprintf(stderr, "Provedor não reconhecido. Informe os cinco parâmetros de servidor manualmente.\n");
            } else {
                account.email = argv[2]; account.display_name = argv[2];
                account.imap_host = profile.imap_host; account.imap_port = profile.imap_port;
                account.smtp_host = profile.smtp_host; account.smtp_port = profile.smtp_port;
                account.provider = profile.provider;
                account.imap_security = profile.imap_security; account.smtp_security = profile.smtp_security;
                account.tls_ca_file = ""; account.oauth_client_id = "";
                if (storage_account_add(db, &account) == 0) {
                    char notice[512];
                    (void)snprintf(notice, sizeof(notice), "Conta cadastrada como %s.", profile.name);
                    print_notice("SUCESSO", notice);
                    print_notice("AUTENTICAÇÃO", _(profile.login_note));
                    result = 0;
                }
            }
        } else {
            account.email = argv[2]; account.display_name = argv[2];
            account.imap_host = argv[3]; account.smtp_host = argv[5];
            if (parse_port(argv[4], &account.imap_port) != 0 || parse_port(argv[6], &account.smtp_port) != 0 ||
                strchr(account.email, '@') == NULL || account.imap_host[0] == '\0' || account.smtp_host[0] == '\0') {
                fprintf(stderr, "Dados inválidos. Portas devem estar entre 1 e 65535.\n");
            } else {
                if (provider_detect(account.email, &profile) == 1) {
                    account.provider = profile.provider;
                    account.imap_security = profile.imap_security;
                    account.smtp_security = profile.smtp_security;
                } else {
                    account.provider = MAIL_PROVIDER_CUSTOM;
                    account.imap_security = MAIL_SECURITY_IMPLICIT_TLS;
                    account.smtp_security = MAIL_SECURITY_IMPLICIT_TLS;
                }
                account.tls_ca_file = ""; account.oauth_client_id = "";
                if (storage_account_add(db, &account) == 0) {
                    print_notice("SUCESSO", "Conta cadastrada. Nenhuma conexão foi iniciada.");
                    result = 0;
                }
            }
        }
    }
    sqlite3_close(db);
    return result;
}

typedef struct {
    sqlite3 *db;
    Account account;
    char email[256], imap_host[256], smtp_host[256], ca_file[512], client_id[513];
    char imap_user[256], smtp_user[256], secret[4096];
    int oauth2;
} CliSession;

static void wipe_buffer(void *memory, size_t size)
{
    volatile unsigned char *p = memory;
    while (size-- > 0) *p++ = 0;
}

static void write_terminal_safe(FILE *stream, const char *text, size_t length)
{
    size_t offset = 0;
    while (offset < length && text[offset] != '\0') {
        gunichar character = g_utf8_get_char_validated(text + offset,
            (gssize)(length - offset));
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            unsigned char byte = (unsigned char)text[offset++];
            if (byte == '\n' || byte == '\t') fputc((int)byte, stream);
            else if (byte == '\r') continue;
            else if (byte < 0x20 || byte == 0x7f || byte >= 0x80) fputc(' ', stream);
            else fputc((int)byte, stream);
            continue;
        }
        size_t bytes = (size_t)(g_utf8_next_char(text + offset) - (text + offset));
        if (character == '\r') { offset += bytes; continue; }
        if (character == '\n' || character == '\t')
            (void)fwrite(text + offset, 1, bytes, stream);
        else if (g_unichar_iscntrl(character)) fputc(' ', stream);
        else (void)fwrite(text + offset, 1, bytes, stream);
        offset += bytes;
    }
}

static void print_terminal_safe(const char *text, size_t length)
{
    write_terminal_safe(stdout, text, length);
}

static int terminal_columns(void)
{
    struct winsize size = {0};
    if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0)
        return size.ws_col;
    return 80;
}

static int unicode_ui_enabled(void)
{
    const char *choice = getenv("MAILCLI_UI");
    if (choice != NULL && strcmp(choice, "plain") == 0) return 0;
    if (choice != NULL && (strcmp(choice, "unicode") == 0 || strcmp(choice, "nerd") == 0)) return 1;
    if (!isatty(STDOUT_FILENO)) return 0;
    const char *locale = setlocale(LC_CTYPE, NULL);
    return locale != NULL && (strstr(locale, "UTF-8") != NULL ||
        strstr(locale, "utf8") != NULL || strstr(locale, "UTF8") != NULL);
}

static int terminal_colors_enabled(void)
{
    const char *term = getenv("TERM");
    const char *ui = getenv("MAILCLI_UI");
    return isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL &&
        (ui == NULL || strcmp(ui, "plain") != 0) &&
        term != NULL && strcmp(term, "dumb") != 0;
}

static int unicode_cell_width(gunichar character)
{
    if (g_unichar_iscntrl(character) || g_unichar_iszerowidth(character)) return 0;
    return g_unichar_iswide(character) ? 2 : 1;
}

static int text_cell_width(const char *text)
{
    int columns = 0;
    size_t length = strlen(text), offset = 0;
    while (offset < length) {
        gunichar character = g_utf8_get_char_validated(text + offset,
            (gssize)(length - offset));
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            offset++;
            columns++;
        } else {
            columns += unicode_cell_width(character);
            offset = (size_t)(g_utf8_next_char(text + offset) - text);
        }
    }
    return columns;
}

static int print_safe_clipped_to(FILE *stream, const char *text, int max_columns)
{
    size_t length = text != NULL ? strlen(text) : 0;
    size_t offset = 0;
    int columns = 0;
    int truncated = 0;
    while (offset < length && columns < max_columns) {
        gunichar character = g_utf8_get_char_validated(text + offset,
            (gssize)(length - offset));
        size_t bytes;
        int cells;
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            character = ' ';
            bytes = 1;
        } else {
            bytes = (size_t)(g_utf8_next_char(text + offset) - (text + offset));
        }
        if (character == '\r' || character == '\n' || character == '\t' ||
            g_unichar_iscntrl(character)) character = ' ';
        cells = unicode_cell_width(character);
        if (columns + cells > max_columns) {
            truncated = 1;
            break;
        }
        if (character == ' ') fputc(' ', stream);
        else (void)fwrite(text + offset, 1, bytes, stream);
        columns += cells;
        offset += bytes;
    }
    if (offset < length) truncated = 1;
    if (truncated && columns < max_columns) fputs("…", stream);
    if (truncated && columns < max_columns) columns++;
    return columns;
}

static int print_safe_clipped(const char *text, int max_columns)
{
    return print_safe_clipped_to(stdout, text, max_columns);
}

static void box_repeat_to(FILE *stream, const char *character, size_t count)
{
    while (count-- > 0) fputs(character, stream);
}

static void box_open_to(FILE *stream, const char *title)
{
    title = _(title);
    int title_width = text_cell_width(title);
    if (title_width > MAILCLI_BOX_INNER_WIDTH - 2)
        title_width = MAILCLI_BOX_INNER_WIDTH - 2;
    size_t remaining = (size_t)(MAILCLI_BOX_INNER_WIDTH - title_width - 2);
    fputs("╭", stream);
    box_repeat_to(stream, "─", remaining / 2);
    fprintf(stream, " %s ", title);
    box_repeat_to(stream, "─", remaining - remaining / 2);
    fputs("╮\n", stream);
}

static void box_section(const char *title)
{
    title = _(title);
    int title_width = text_cell_width(title);
    int remaining = MAILCLI_BOX_INNER_WIDTH - title_width - 2;
    if (remaining < 0) remaining = 0;
    fputs("├", stdout);
    box_repeat_to(stdout, "─", (size_t)(remaining / 2));
    printf(" %s ", title);
    box_repeat_to(stdout, "─", (size_t)(remaining - remaining / 2));
    puts("┤");
}

static void box_line_to(FILE *stream, const char *text)
{
    fputs("│  ", stream);
    int used = print_safe_clipped_to(stream, text, MAILCLI_BOX_INNER_WIDTH - 2);
    box_repeat_to(stream, " ", (size_t)(MAILCLI_BOX_INNER_WIDTH - 2 - used));
    fputs("│\n", stream);
}

static void box_close_to(FILE *stream)
{
    fputs("╰", stream);
    box_repeat_to(stream, "─", MAILCLI_BOX_INNER_WIDTH);
    fputs("╯\n", stream);
}

static void box_open(const char *title) { box_open_to(stdout, title); }
static void box_line(const char *text) { box_line_to(stdout, text); }
static void box_close(void) { box_close_to(stdout); }

static void box_wrapped_text(const char *text, const char *continuation_prefix)
{
    const char *start = text != NULL ? text : "";
    int continuation = 0;
    int prefix_width = text_cell_width(continuation_prefix != NULL ? continuation_prefix : "");
    const int line_width = MAILCLI_BOX_INNER_WIDTH - 2;

    while (*start != '\0') {
        while (*start == ' ') start++;
        if (*start == '\0') break;
        int available = line_width - (continuation ? prefix_width : 0);
        const char *cursor = start;
        const char *last_space = NULL;
        int used = 0;
        while (*cursor != '\0') {
            gunichar character = g_utf8_get_char_validated(cursor, -1);
            size_t bytes = character == (gunichar)-1 || character == (gunichar)-2
                ? 1U : (size_t)(g_utf8_next_char(cursor) - cursor);
            if (character == (gunichar)-1 || character == (gunichar)-2) character = ' ';
            if (character == '\r' || character == '\n' || character == '\t' ||
                g_unichar_iscntrl(character)) character = ' ';
            int cells = unicode_cell_width(character);
            if (used + cells > available) break;
            if (character == ' ') last_space = cursor;
            used += cells;
            cursor += bytes;
        }

        const char *end = cursor;
        const char *next = cursor;
        if (*cursor != '\0' && last_space != NULL && last_space > start) {
            end = last_space;
            next = last_space + 1;
        } else if (cursor == start) {
            gunichar character = g_utf8_get_char_validated(cursor, -1);
            next = character == (gunichar)-1 || character == (gunichar)-2
                ? cursor + 1 : g_utf8_next_char(cursor);
            end = next;
        }

        char *fragment = g_strndup(start, (gsize)(end - start));
        if (continuation && continuation_prefix != NULL) {
            char *line = g_strconcat(continuation_prefix, fragment, NULL);
            box_line(line);
            g_free(line);
        } else box_line(fragment);
        g_free(fragment);
        start = next;
        continuation = 1;
    }
}

static void print_error_message(const char *message)
{
    if (unicode_ui_enabled()) {
        box_open_to(stderr, _("ERRO"));
        box_wrapped_text(_(message), "    ");
        box_close_to(stderr);
    } else fprintf(stderr, "%s\n", _(message));
}

static void print_notice(const char *title, const char *message)
{
    if (unicode_ui_enabled()) {
        box_open(title);
        box_wrapped_text(_(message), "    ");
        box_close();
    } else puts(_(message));
}

static void print_text_lines(const char *title, const char *const *lines, size_t count)
{
    if (!unicode_ui_enabled()) {
        for (size_t i = 0; i < count; ++i) puts(_(lines[i]));
        return;
    }
    box_open(title);
    for (size_t i = 0; i < count; ++i) box_wrapped_text(_(lines[i]), "    ");
    box_close();
}

static void print_error_value(const char *prefix, const char *value)
{
    prefix = _(prefix);
    value = _(value);
    if (unicode_ui_enabled()) {
        char message[1024];
        (void)snprintf(message, sizeof(message), "%s%.*s", prefix,
            (int)(sizeof(message) - strlen(prefix) - 1), value != NULL ? value : "");
        print_error_message(message);
        return;
    }
    fputs(_(prefix), stderr);
    write_terminal_safe(stderr, value != NULL ? value : "", value != NULL ? strlen(value) : 0);
    fputc('\n', stderr);
}

static int print_accounts(sqlite3 *db)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(db,
        "SELECT email,imap_host,imap_port,smtp_host,smtp_port FROM accounts ORDER BY email",
        -1, &statement, NULL);
    int found = 0;
    int framed = unicode_ui_enabled();
    if (result != SQLITE_OK) return -1;
    if (framed) {
        box_open("CONTAS CADASTRADAS");
        box_line(_("E-mail                         IMAP                    SMTP"));
        box_line("─────────────────────────────────────────────────────────────────────────");
    } else puts("E-mail                         IMAP                    SMTP");
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        const char *email = (const char *)sqlite3_column_text(statement, 0);
        const char *imap = (const char *)sqlite3_column_text(statement, 1);
        const char *smtp = (const char *)sqlite3_column_text(statement, 3);
        char imap_address[96], smtp_address[96], row[256];
        (void)snprintf(imap_address, sizeof(imap_address), "%s:%d", imap ? imap : "",
            sqlite3_column_int(statement, 2));
        (void)snprintf(smtp_address, sizeof(smtp_address), "%s:%d", smtp ? smtp : "",
            sqlite3_column_int(statement, 4));
        (void)snprintf(row, sizeof(row), "%-30.30s %-23.23s %-23.23s",
            email ? email : "", imap_address, smtp_address);
        if (framed) box_line(row);
        else puts(row);
        found++;
    }
    if (result == SQLITE_DONE && found == 0) {
        if (framed) box_line(_("Nenhuma conta cadastrada."));
        else puts("(nenhuma conta cadastrada)");
    }
    if (result != SQLITE_DONE) fprintf(stderr, _("Erro ao listar contas: %s\n"), sqlite3_errmsg(db));
    if (framed) box_close();
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static void print_imap_auth_error(const Account *account, const char *email, const char *error)
{
    if (account != NULL && account->provider == MAIL_PROVIDER_GMAIL && error != NULL &&
        (strstr(error, "Login denied") != NULL || strstr(error, "AUTHENTICATIONFAILED") != NULL)) {
        fputs("O Gmail recusou a autenticação IMAP por senha. Use OAuth ou uma senha de app do Google; a senha normal da conta não é aceita nesse acesso.\n",
              stderr);
        fprintf(stderr, _("Para OAuth: mailcli oauth-client %s IDENTIFICADOR; depois mailcli login %s --oauth2.\n"),
                email != NULL ? email : "EMAIL", email != NULL ? email : "EMAIL");
        return;
    }
    print_error_value("Falha na autenticação IMAP: ", error != NULL ? error : "erro desconhecido");
}

static int choose_oauth_login(void)
{
    char choice[16];
    if (!isatty(STDIN_FILENO)) return 1;
    for (;;) {
        fputs(_("Esta conta ainda não tem credencial salva.\n"
              "1: senha do serviço de e-mail (ou senha específica de aplicativo)\n"
              "2: autorização OAuth no navegador\n"
              "Escolha 1 ou 2: "), stderr);
        (void)fflush(stderr);
        if (fgets(choice, sizeof(choice), stdin) == NULL) return -1;
        if (choice[0] == '1' && (choice[1] == '\n' || choice[1] == '\0')) return 0;
        if (choice[0] == '2' && (choice[1] == '\n' || choice[1] == '\0')) return 1;
        fputs("Digite 1 ou 2.\n", stderr);
    }
}

static int cli_session_open(const char *email, CliSession *session, int imap_required)
{
    char mode[32] = {0}, error[256] = {0}, client_secret[4096] = {0};
    int saved_password;
    const char *database_path = storage_default_path();
    memset(session, 0, sizeof(*session));
    (void)umask(0077);
    if (database_path == NULL || storage_open(&session->db, database_path) != 0) return -1;
    if (storage_account_get(session->db, email, &session->account,
            session->email, sizeof(session->email), session->imap_host, sizeof(session->imap_host),
            session->smtp_host, sizeof(session->smtp_host), session->ca_file, sizeof(session->ca_file),
            session->client_id, sizeof(session->client_id)) != 0) {
        fprintf(stderr, "Conta não cadastrada: %s\n", email);
        return -1;
    }
    if (session->account.provider == MAIL_PROVIDER_CUSTOM) {
        ProviderProfile profile;
        if (provider_detect(session->email, &profile) == 1) {
            session->account.provider = profile.provider;
            (void)storage_account_set_provider(session->db, session->email, profile.provider);
        }
    }
    if (provider_default_username(session->account.provider, session->email, 0,
            session->imap_user, sizeof(session->imap_user)) != 0 ||
        provider_default_username(session->account.provider, session->email, 1,
            session->smtp_user, sizeof(session->smtp_user)) != 0) {
        fputs("Não foi possível determinar os nomes de usuário da conta.\n", stderr);
        return -1;
    }
    (void)oauth_login_mode_load(session->email, mode, sizeof(mode));
    saved_password = oauth_password_load(session->email, session->secret,
                                         sizeof(session->secret));
    session->oauth2 = strcmp(mode, "oauth") == 0 ||
        (strcmp(mode, "password") != 0 && oauth_has_refresh_token(session->email));
    if (session->account.provider == MAIL_PROVIDER_OUTLOOK) session->oauth2 = 1;
    if (!session->oauth2 && mode[0] == '\0' && saved_password != 0 &&
        session->client_id[0] != '\0') {
        int choice = choose_oauth_login();
        if (choice < 0) {
            fputs("Não foi possível ler a forma de autenticação.\n", stderr);
            return -1;
        }
        session->oauth2 = choice != 0;
    }
    if (session->oauth2) {
        if (session->client_id[0] == '\0') {
            fputs("Configure o identificador do aplicativo OAuth antes de entrar.\n", stderr);
            return -1;
        }
        if ((!oauth_client_secret_configured(session->email) ||
             (session->account.provider == MAIL_PROVIDER_YANDEX &&
              !oauth_has_client_secret(session->email))) && isatty(STDIN_FILENO)) {
            if (read_optional_secret(_("Segredo do aplicativo OAuth (Enter se não houver): "),
                    client_secret, sizeof(client_secret)) != 0) {
                fputs("Não foi possível ler o segredo OAuth.\n", stderr);
                return -1;
            }
        }
        if (oauth_authorize_with_client_secret(session->db, &session->account,
                client_secret[0] ? client_secret : NULL, session->secret,
                sizeof(session->secret), error, sizeof(error)) != 0) {
        print_error_value("Falha na autorização: ", error[0] ? error : "confira a configuração OAuth");
            wipe_buffer(client_secret, sizeof(client_secret));
            return -1;
        }
        (void)oauth_login_mode_store(session->email, "oauth");
    } else {
        if (saved_password != 0) {
            if (read_secret(_("Senha do serviço de e-mail (ou senha específica de aplicativo): "),
                    session->secret, sizeof(session->secret)) != 0) {
                fputs("Não foi possível ler a senha no terminal. Para usar OAuth, configure o identificador do aplicativo e escolha essa opção.\n", stderr);
                return -1;
            }
        }
        if (imap_required && network_imap_authenticate(&session->account, session->imap_user,
                session->secret, 0, error, sizeof(error)) != 0) {
            print_imap_auth_error(&session->account, session->email, error);
            wipe_buffer(session->secret, sizeof(session->secret));
            return -1;
        }
        (void)oauth_login_mode_store(session->email, "password");
        if (saved_password != 0 && oauth_password_store(session->email, session->secret) != 0)
            fputs("Aviso: a senha não pôde ser guardada no cofre do sistema.\n", stderr);
    }
    wipe_buffer(client_secret, sizeof(client_secret));
    return 0;
}

static void cli_session_close(CliSession *session)
{
    if (session == NULL) return;
    wipe_buffer(session->secret, sizeof(session->secret));
    if (session->db != NULL) sqlite3_close(session->db);
    oauth_clear_session_cache();
    memset(session, 0, sizeof(*session));
}

static int parse_uid(const char *text, unsigned long *uid)
{
    char *end = NULL;
    unsigned long value;
    if (text == NULL || text[0] == '\0') return -1;
    value = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0 || value > UINT32_MAX) return -1;
    *uid = value;
    return 0;
}

static int fetch_mailbox(CliSession *session, const char *mailbox, const char *query,
                         MailMessage *messages, size_t capacity, size_t *count,
                         unsigned long *uidvalidity)
{
    MailMessage *cached = calloc(MAILCLI_INBOX_LIMIT, sizeof(*cached));
    size_t cached_count = 0;
    unsigned long cached_validity = 0;
    char error[256] = {0};
    int result;
    if (cached == NULL) return -1;
    if (query != NULL && query[0] != '\0') {
        result = network_imap_search_mailbox(&session->account, session->imap_user,
            session->secret, session->oauth2, mailbox, query, messages, capacity,
            count, error, sizeof(error));
        *uidvalidity = 0;
    } else {
        (void)storage_messages_load_recent_mailbox(session->db, session->email, mailbox,
            cached, MAILCLI_INBOX_LIMIT, &cached_count, &cached_validity);
        result = network_imap_fetch_mailbox_cached(&session->account, session->imap_user,
            session->secret, session->oauth2, mailbox, cached, cached_count,
            cached_validity, messages, capacity, count, uidvalidity,
            error, sizeof(error));
        if (result == 0 && *uidvalidity != 0) {
            if (storage_messages_save_recent_mailbox(session->db, session->email, mailbox,
                    *uidvalidity, messages, *count) != 0)
                fputs("Aviso: não foi possível atualizar o cache local.\n", stderr);
        } else if (result != 0 && cached_count > 0) {
            memcpy(messages, cached, cached_count * sizeof(*messages));
            *count = cached_count;
            *uidvalidity = cached_validity;
            fputs("Aviso: servidor indisponível; exibindo a cópia local.\n", stderr);
            result = 0;
        }
    }
    free(cached);
    if (result != 0)
        print_error_value("Falha na consulta da pasta: ", error[0] ? error : "erro de rede");
    return result;
}

static void print_message_row(const MailMessage *message)
{
    const int width = terminal_columns();
    const int colors = terminal_colors_enabled();
    const char *state_color = colors
        ? (message->is_read ? "\033[2m" : "\033[1;36m") : "";
    const char *reset = colors ? "\033[0m" : "";
    const char *state = message->is_read ? _("Lida") : _("Não lida");
    const char *from = message->from[0] ? message->from : _("(remetente desconhecido)");
    char formatted_date[64];
    format_localized_date(message->date[0] ? message->date : _("(sem data)"), formatted_date);
    const char *date = formatted_date;
    const char *subject = message->subject[0] ? message->subject : _("(sem assunto)");

    if (unicode_ui_enabled()) {
        char line[512];
        (void)snprintf(line, sizeof(line), _("%s %lu · %s%s"),
            message->is_read ? "○" : "●", message->uid, state,
            message->is_starred ? _(" · ★ Sinalizada") : "");
        box_line(line);
        (void)snprintf(line, sizeof(line), _("Data: %s"), date);
        box_line(line);
        (void)snprintf(line, sizeof(line), _("De: %s"), from);
        box_wrapped_text(line, "    ");
        (void)snprintf(line, sizeof(line), _("Assunto: %s"), subject);
        box_wrapped_text(line, "    ");
        box_line("");
        return;
    }

    int date_width = width >= 100 ? 30 : width >= 78 ? 25 : width / 3;
    int from_width = width - date_width - 7;
    int subject_width = width - 4;

    printf("%s%s %5lu  %s%s%s\n", state_color,
        message->is_read ? "○" : "●", message->uid, state,
        message->is_starred ? _("  ★ Sinalizada") : "", reset);
    fputs("   ", stdout);
    print_safe_clipped(date, date_width);
    fputs("  │  ", stdout);
    print_safe_clipped(from, from_width);
    fputs("\n   ", stdout);
    print_safe_clipped(subject, subject_width);
    putchar('\n');
}

static int message_matches_filters(const MailMessage *message, MailCategory category,
                                   int unread, int starred, const char *local_filter)
{
    MailCategory current = message->category;
    if (current < MAIL_CATEGORY_PRIMARY || current > MAIL_CATEGORY_PURCHASES)
        current = MAIL_CATEGORY_PRIMARY;
    if (category != MAIL_CATEGORY_UNKNOWN && current != category) return 0;
    if (unread && message->is_read) return 0;
    if (starred && !message->is_starred) return 0;
    if (local_filter != NULL &&
        strcasestr(message->from, local_filter) == NULL &&
        strcasestr(message->subject, local_filter) == NULL &&
        strcasestr(message->date, local_filter) == NULL &&
        strcasestr(message->body, local_filter) == NULL) return 0;
    return 1;
}

static void format_localized_date(const char *source, char output[64])
{
    static const char *const portuguese_months[] = {
        "jan", "fev", "mar", "abr", "mai", "jun",
        "jul", "ago", "set", "out", "nov", "dez"
    };
    static const char *const english_months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static const char *const spanish_months[] = {
        "ene", "feb", "mar", "abr", "may", "jun",
        "jul", "ago", "sep", "oct", "nov", "dic"
    };
    struct tm date = {0};
    const char *locale = setlocale(LC_TIME, NULL);
    char saved_locale[128] = {0};
    if (locale != NULL) (void)snprintf(saved_locale, sizeof(saved_locale), "%s", locale);
    (void)setlocale(LC_TIME, "C");
    char *parsed = strptime(source, "%a, %d %b %Y %H:%M:%S", &date);
    if (parsed == NULL) parsed = strptime(source, "%a, %d %b %Y %H:%M", &date);
    if (parsed == NULL || date.tm_mon < 0 || date.tm_mon > 11) {
        if (saved_locale[0] != '\0') (void)setlocale(LC_TIME, saved_locale);
        (void)snprintf(output, 64, "%s", source);
        return;
    }
    if (saved_locale[0] != '\0') (void)setlocale(LC_TIME, saved_locale);
    const char *const *months = strcmp(i18n_language(), "pt_BR") == 0 ? portuguese_months :
        strcmp(i18n_language(), "es_ES") == 0 ? spanish_months : english_months;
    (void)snprintf(output, 64, "%02d %s %04d, %02d:%02d",
        date.tm_mday, months[date.tm_mon], date.tm_year + 1900,
        date.tm_hour, date.tm_min);
}

static int parse_category(const char *name, MailCategory *category)
{
    static const char *const names[] = {"principal", "social", "promocoes", "atualizacoes", "foruns", "compras"};
    if (name == NULL || category == NULL) return -1;
    static const char *const english[] = {"primary", "social", "promotions", "updates", "forums", "purchases"};
    static const char *const spanish[] = {"principal", "social", "promociones", "actualizaciones", "foros", "compras"};
    for (int i = 0; i < 6; ++i)
        if (strcasecmp(name, names[i]) == 0 || strcasecmp(name, english[i]) == 0 ||
            strcasecmp(name, spanish[i]) == 0) {
            *category = (MailCategory)i;
            return 0;
        }
    return -1;
}

static const char *category_label(MailCategory category)
{
    static const char *const labels[] = {
        "Principal", "Social", "Promoções", "Atualizações", "Fóruns", "Compras"
    };
    if (category < MAIL_CATEGORY_PRIMARY || category > MAIL_CATEGORY_PURCHASES) return NULL;
    return _(labels[category]);
}

static int cli_inbox_command(int argc, char **argv, int remote_search)
{
    CliSession session;
    const char *mailbox = "INBOX", *query = NULL;
    MailCategory category = remote_search ? MAIL_CATEGORY_UNKNOWN : MAIL_CATEGORY_PRIMARY;
    size_t limit = 50, count = 0;
    unsigned long uidvalidity = 0;
    int unread = 0, starred = 0, offline = 0, result = 1;
    const char *local_filter = NULL;
    MailMessage *messages = calloc(MAILCLI_INBOX_LIMIT, sizeof(*messages));
    if (messages == NULL) return 1;
    if (remote_search) {
        if (argc < 4) { fputs("Uso: mailcli search EMAIL TERMO [--folder PASTA]\n", stderr); free(messages); return 2; }
        query = argv[3];
    }
    for (int i = remote_search ? 4 : 3; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc) mailbox = argv[++i];
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
            char *end = NULL; unsigned long parsed = strtoul(argv[++i], &end, 10);
            if (end == argv[i] || *end || parsed == 0 || parsed > MAILCLI_INBOX_LIMIT) goto bad_args;
            limit = (size_t)parsed;
        } else if (strcmp(argv[i], "--category") == 0 && i + 1 < argc) {
            if (parse_category(argv[++i], &category) != 0) goto bad_args;
        } else if (strcmp(argv[i], "-m") == 0) category = MAIL_CATEGORY_PRIMARY;
        else if (strcmp(argv[i], "-s") == 0) category = MAIL_CATEGORY_SOCIAL;
        else if (strcmp(argv[i], "-o") == 0) category = MAIL_CATEGORY_PROMOTIONS;
        else if (strcmp(argv[i], "-u") == 0) category = MAIL_CATEGORY_UPDATES;
        else if (strcmp(argv[i], "-f") == 0) category = MAIL_CATEGORY_FORUMS;
        else if (strcmp(argv[i], "--unread") == 0) unread = 1;
        else if (strcmp(argv[i], "--starred") == 0) starred = 1;
        else if (strcmp(argv[i], "--offline") == 0) offline = 1;
        else if (strcmp(argv[i], "--local-search") == 0 && i + 1 < argc) local_filter = argv[++i];
        else goto bad_args;
    }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); free(messages); return 1; }
    int fetch_result;
    if (offline && !remote_search) {
        fetch_result = storage_messages_load_recent_mailbox(session.db, session.email,
            mailbox, messages, MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
        if (fetch_result == 0 && uidvalidity != 0) print_notice("RESULTADOS", _("Cópia local:"));
        else if (fetch_result == 0) {
            fputs("Não há cópia local para esta pasta.\n", stderr);
            fetch_result = 1;
        }
        else fputs("Não há cópia local para esta pasta.\n", stderr);
    } else fetch_result = fetch_mailbox(&session, mailbox, query, messages,
        MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
    if (fetch_result == 0) {
        size_t matching = 0, shown = 0;
        int framed = unicode_ui_enabled();
        int colors = terminal_colors_enabled();
        char summary[512];
        for (size_t i = 0; i < count; ++i)
            if (message_matches_filters(&messages[i], category, unread, starred, local_filter))
                matching++;
        size_t displayed = matching < limit ? matching : limit;
        if (framed) {
            box_open(remote_search ? "RESULTADOS DA BUSCA" : "CAIXA DE ENTRADA");
            const char *label = category_label(category);
            if (label != NULL)
                (void)snprintf(summary, sizeof(summary), "Pasta: %s · %s · %zu de %zu %s",
                    mailbox, label, displayed, matching, matching == 1 ? "mensagem" : "mensagens");
            else
                (void)snprintf(summary, sizeof(summary), "Pasta: %s · %zu de %zu %s",
                    mailbox, displayed, matching, matching == 1 ? "mensagem" : "mensagens");
            box_wrapped_text(summary, "    ");
            box_line("───────────────────────────────────────────────────────────────────────────");
        } else {
            if (colors) fputs("\033[1;34m", stdout);
            fputs("╭─ CAIXA DE ENTRADA · ", stdout);
            int mailbox_width = terminal_columns() - 25;
            if (mailbox_width < 1) mailbox_width = 1;
            (void)print_safe_clipped(mailbox, mailbox_width);
            if (colors) fputs("\033[0m", stdout);
            printf("\n╰─ %zu de %zu mensagem%s\n\n", displayed, count,
                count == 1 ? "" : "s");
        }
        for (size_t i = 0; i < count && shown < limit; ++i) {
            if (!message_matches_filters(&messages[i], category, unread, starred, local_filter)) continue;
            print_message_row(&messages[i]);
            shown++;
        }
        if (shown == 0) {
            if (framed) box_line("Nenhuma mensagem corresponde aos filtros.");
            else puts("Nenhuma mensagem corresponde aos filtros.");
        }
        if (framed) box_close();
        result = 0;
    }
    cli_session_close(&session);
    free(messages);
    return result;
bad_args:
    fputs("Opções inválidas. Consulte 'mailcli --help'.\n", stderr);
    free(messages);
    return 2;
}

static int cli_folders_command(int argc, char **argv)
{
    CliSession session;
    char folders[128][256] = {{0}}, error[256] = {0};
    size_t count = 0;
    int result = 1;
    if (argc != 3) { fputs("Uso: mailcli folders EMAIL\n", stderr); return 2; }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); return 1; }
    if (network_imap_list_mailboxes(&session.account, session.imap_user, session.secret,
            session.oauth2, folders, 128, &count, error, sizeof(error)) == 0) {
        int framed = unicode_ui_enabled();
        if (framed) box_open("PASTAS DA CONTA");
        for (size_t i = 0; i < count; ++i) {
            if (framed) box_line(folders[i]);
            else {
                print_terminal_safe(folders[i], strlen(folders[i]));
                putchar('\n');
            }
        }
        if (count == 0) {
            if (framed) box_line("Nenhuma pasta encontrada.");
            else puts("Nenhuma pasta encontrada.");
        }
        if (framed) box_close();
        result = 0;
    } else print_error_value("Não foi possível listar as pastas: ", error);
    cli_session_close(&session);
    return result;
}

static int cli_contacts_command(int argc, char **argv)
{
    const char *path = storage_default_path();
    sqlite3 *db = NULL;
    char contacts[32][256] = {{0}};
    size_t count = 0;
    if (argc != 3) { fputs("Uso: mailcli contacts EMAIL\n", stderr); return 2; }
    (void)umask(0077);
    if (path == NULL || storage_open(&db, path) != 0) return 1;
    int result = storage_contacts_recent(db, argv[2], contacts, 32, &count);
    if (result == 0) {
        int framed = unicode_ui_enabled();
        if (framed) box_open("CONTATOS RECENTES");
        for (size_t i = 0; i < count; ++i) {
            if (framed) box_line(contacts[i]);
            else {
                print_terminal_safe(contacts[i], strlen(contacts[i]));
                putchar('\n');
            }
        }
        if (count == 0) {
            if (framed) box_line("Nenhum contato recente.");
            else puts("Nenhum contato recente.");
        }
        if (framed) box_close();
    }
    sqlite3_close(db);
    return result == 0 ? 0 : 1;
}

static int cli_read_command(int argc, char **argv)
{
    CliSession session;
    MailMessage *message = calloc(1, sizeof(*message));
    char *body = NULL;
    size_t body_length = 0;
    char error[256] = {0}, mailbox[256] = "INBOX";
    unsigned long uid;
    int result = 1;
    if (argc < 4 || parse_uid(argv[3], &uid) != 0) {
        fputs("Uso: mailcli read EMAIL UID [--folder PASTA]\n", stderr);
        free(message); return 2;
    }
    for (int i = 4; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc)
            (void)snprintf(mailbox, sizeof(mailbox), "%s", argv[++i]);
        else { fputs("Opção inválida para read.\n", stderr); free(message); return 2; }
    }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); free(message); return 1; }
    if (network_imap_fetch_message_full(&session.account, session.imap_user, session.secret,
            session.oauth2, mailbox, uid, message, &body, &body_length,
            error, sizeof(error)) == 0) {
        if (unicode_ui_enabled()) {
            char line[512], date[64];
            format_localized_date(message->date, date);
            box_open("MENSAGEM");
            (void)snprintf(line, sizeof(line), "De: %s", message->from);
            box_line(line);
            (void)snprintf(line, sizeof(line), "Assunto: %s", message->subject);
            box_line(line);
            (void)snprintf(line, sizeof(line), "Data: %s", date);
            box_line(line);
            box_close();
            putchar('\n');
        } else {
            fputs("De: ", stdout); print_terminal_safe(message->from, strlen(message->from));
            fputs("\nAssunto: ", stdout); print_terminal_safe(message->subject, strlen(message->subject));
            fputs("\nData: ", stdout); print_terminal_safe(message->date, strlen(message->date));
            fputs("\n\n", stdout);
        }
        if (body_length > 0) print_terminal_safe(body, body_length);
        if (body_length == 0 || body[body_length - 1] != '\n') putchar('\n');
        result = 0;
    } else print_error_value("Não foi possível ler a mensagem: ", error);
    free(body);
    free(message);
    cli_session_close(&session);
    return result;
}

static int cli_action_command(int argc, char **argv)
{
    CliSession session;
    char mailbox[256] = "INBOX", error[256] = {0};
    unsigned long uid;
    MailMessageAction action;
    if (argc < 5 || parse_uid(argv[3], &uid) != 0) {
        fprintf(stderr, "%s\n", _("Uso: mailcli act EMAIL UID ler|nao-lida|sinalizar|dessinalizar|excluir|arquivar [--folder PASTA]"));
        return 2;
    }
    if (strcasecmp(argv[4], "ler") == 0 || strcasecmp(argv[4], "read") == 0 || strcasecmp(argv[4], "leer") == 0) action = MAIL_ACTION_MARK_READ;
    else if (strcasecmp(argv[4], "nao-lida") == 0 || strcasecmp(argv[4], "unread") == 0 || strcasecmp(argv[4], "no-leida") == 0) action = MAIL_ACTION_MARK_UNREAD;
    else if (strcasecmp(argv[4], "sinalizar") == 0 || strcasecmp(argv[4], "star") == 0 || strcasecmp(argv[4], "marcar") == 0) action = MAIL_ACTION_STAR;
    else if (strcasecmp(argv[4], "dessinalizar") == 0 || strcasecmp(argv[4], "unstar") == 0 || strcasecmp(argv[4], "desmarcar") == 0) action = MAIL_ACTION_UNSTAR;
    else if (strcasecmp(argv[4], "excluir") == 0 || strcasecmp(argv[4], "delete") == 0 || strcasecmp(argv[4], "eliminar") == 0) action = MAIL_ACTION_DELETE;
    else if (strcasecmp(argv[4], "arquivar") == 0 || strcasecmp(argv[4], "archive") == 0 || strcasecmp(argv[4], "archivar") == 0) action = MAIL_ACTION_ARCHIVE;
    else { print_error_message(_("Ação desconhecida.")); return 2; }
    for (int i = 5; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc)
            (void)snprintf(mailbox, sizeof(mailbox), "%s", argv[++i]);
        else { fputs("Opção inválida para act.\n", stderr); return 2; }
    }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); return 1; }
    int result = network_imap_message_action_mailbox(&session.account, session.imap_user,
        session.secret, session.oauth2, mailbox, uid, action, error, sizeof(error));
    if (result == 0) print_notice("SUCESSO", "Ação aplicada no servidor.");
    else print_error_value("Não foi possível alterar a mensagem: ", error);
    cli_session_close(&session);
    return result == 0 ? 0 : 1;
}

static int cli_attachments_command(int argc, char **argv)
{
    CliSession session;
    char mailbox[256] = "INBOX", directory[512] = {0}, filenames[16][256] = {{0}}, error[256] = {0};
    size_t count = 0;
    unsigned long uid;
    const char *home = getenv("HOME");
    if (home != NULL) (void)snprintf(directory, sizeof(directory), "%s/Downloads", home);
    if (argc < 4 || parse_uid(argv[3], &uid) != 0) {
        fputs("Uso: mailcli attachments EMAIL UID [--folder PASTA] [--output PASTA_EXISTENTE]\n", stderr);
        return 2;
    }
    for (int i = 4; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc)
            (void)snprintf(mailbox, sizeof(mailbox), "%s", argv[++i]);
        else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc)
            (void)snprintf(directory, sizeof(directory), "%s", argv[++i]);
        else { fputs("Opção inválida para attachments.\n", stderr); return 2; }
    }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); return 1; }
    int result = network_imap_download_attachments(&session.account, session.imap_user,
        session.secret, session.oauth2, mailbox, uid, directory, filenames, 16,
        &count, error, sizeof(error));
    if (result == 0) {
        for (size_t i = 0; i < count; ++i) {
            char notice[512];
            (void)snprintf(notice, sizeof(notice), "Salvo: %.220s/%.255s", directory, filenames[i]);
            print_notice("ANEXO", notice);
        }
        if (count == 0) print_notice("ANEXOS", "A mensagem não tem anexos baixáveis.");
    } else print_error_value("Falha ao baixar anexos: ", error);
    cli_session_close(&session);
    return result == 0 ? 0 : 1;
}

static int read_body_file(const char *path, char *body, size_t capacity)
{
    FILE *file = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
    if (file == NULL) return -1;
    size_t length = fread(body, 1, capacity - 1, file);
    int extra = fgetc(file);
    int failed = ferror(file) || extra != EOF;
    if (file != stdin) fclose(file);
    if (failed) return -1;
    body[length] = '\0';
    return 0;
}

static int cli_send_command(int argc, char **argv, const char *preset_to,
                            const char *preset_subject, const char *preset_body,
                            const char *preset_reply)
{
    CliSession session;
    const char *recipient = preset_to, *subject = preset_subject;
    const char *body_text = preset_body, *body_file = NULL, *attachment = NULL;
    const char *reply_id = preset_reply;
    char body[8193] = {0}, error[256] = {0};
    int result = 1;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) recipient = argv[++i];
        else if (strcmp(argv[i], "--subject") == 0 && i + 1 < argc) subject = argv[++i];
        else if (strcmp(argv[i], "--body") == 0 && i + 1 < argc) body_text = argv[++i];
        else if (strcmp(argv[i], "--body-file") == 0 && i + 1 < argc) body_file = argv[++i];
        else if (strcmp(argv[i], "--attachment") == 0 && i + 1 < argc) attachment = argv[++i];
        else if (strcmp(argv[i], "--in-reply-to") == 0 && i + 1 < argc) reply_id = argv[++i];
        else { fputs("Opção inválida para envio. Consulte 'mailcli send --help'.\n", stderr); return 2; }
    }
    if (recipient == NULL || subject == NULL || (body_text == NULL && body_file == NULL) ||
        (body_text != NULL && body_file != NULL)) {
        fputs("Informe --to, --subject e --body ou --body-file.\n", stderr);
        return 2;
    }
    if (body_file != NULL) {
        if (read_body_file(body_file, body, sizeof(body)) != 0) {
            fputs("Não foi possível ler o texto; o limite é 8 KiB.\n", stderr);
            wipe_buffer(body, sizeof(body)); return 1;
        }
        body_text = body;
    }
    if (body_text[0] == '\0' && attachment == NULL) {
        fputs("A mensagem está vazia; informe o texto ou um anexo.\n", stderr);
        wipe_buffer(body, sizeof(body));
        return 2;
    }
    if (cli_session_open(argv[2], &session, 0) != 0) {
        cli_session_close(&session); wipe_buffer(body, sizeof(body)); return 1;
    }
    result = network_smtp_send_full(&session.account, session.smtp_user, session.secret,
        session.oauth2, recipient, subject, body_text, reply_id, attachment,
        error, sizeof(error));
    if (result == 0) {
        (void)storage_contact_save(session.db, session.email, recipient);
        (void)storage_draft_delete(session.db, session.email);
        print_notice("SUCESSO", "Mensagem enviada.");
    } else {
        int saved = storage_draft_save(session.db, session.email, recipient, subject,
            body_text, reply_id != NULL ? reply_id : "", attachment != NULL ? attachment : "");
        char message[512];
        (void)snprintf(message, sizeof(message), _("Não foi possível enviar: %s"),
            error[0] ? error : "falha SMTP");
        print_error_message(message);
        if (saved == 0) print_notice("RASCUNHO", "Salvo para tentar novamente.");
    }
    cli_session_close(&session);
    wipe_buffer(body, sizeof(body));
    return result == 0 ? 0 : 1;
}

static int sender_address(const char *from, char *address, size_t capacity)
{
    const char *start = strchr(from, '<');
    const char *end = start ? strchr(start + 1, '>') : NULL;
    size_t length;
    if (start != NULL && end != NULL) { start++; length = (size_t)(end - start); }
    else {
        start = from;
        while (*start == ' ' || *start == '\t') start++;
        length = strcspn(start, " \t");
    }
    if (length == 0 || length >= capacity) return -1;
    memcpy(address, start, length);
    address[length] = '\0';
    return strchr(address, '@') != NULL ? 0 : -1;
}

static int cli_reply_forward(int argc, char **argv, int forward)
{
    CliSession session;
    MailMessage *message = calloc(1, sizeof(*message));
    char *original = NULL;
    size_t original_length = 0;
    char address[256] = {0}, subject[513] = {0}, body[8193] = {0}, error[256] = {0};
    char reply_id[256] = {0};
    char mailbox[256] = "INBOX";
    unsigned long uid;
    const char *to = NULL, *reply_text = NULL;
    if (message == NULL) return 1;
    if ((!forward && argc < 4) || (forward && argc < 5) ||
        parse_uid(argv[3], &uid) != 0) {
        fputs("Uso: mailcli reply EMAIL UID --body TEXTO\n     mailcli forward EMAIL UID PARA --body TEXTO\n", stderr);
        free(message); return 2;
    }
    if (forward) to = argv[4];
    for (int i = forward ? 5 : 4; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc)
            (void)snprintf(mailbox, sizeof(mailbox), "%s", argv[++i]);
        else if (strcmp(argv[i], "--body") == 0 && i + 1 < argc) reply_text = argv[++i];
        else { fputs("Opção inválida para resposta ou encaminhamento.\n", stderr); free(message); return 2; }
    }
    if (reply_text == NULL) { fputs("Informe o texto com --body.\n", stderr); free(message); return 2; }
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); free(message); return 1; }
    if (network_imap_fetch_message_full(&session.account, session.imap_user, session.secret,
            session.oauth2, mailbox, uid, message, &original, &original_length,
            error, sizeof(error)) != 0) {
        print_error_value("Não foi possível abrir a mensagem: ", error);
        cli_session_close(&session); free(message); return 1;
    }
    if (!forward) (void)snprintf(reply_id, sizeof(reply_id), "%s", message->message_id);
    if (forward) {
        (void)snprintf(subject, sizeof(subject), "%s%s",
            strncasecmp(message->subject, "Fwd:", 4) == 0 ? "" : "Fwd: ", message->subject);
        int prefix = snprintf(body, sizeof(body), "%s\n\n---------- Mensagem encaminhada ----------\nDe: %s\nData: %s\nAssunto: %s\n\n",
            reply_text, message->from, message->date, message->subject);
        if (prefix > 0 && (size_t)prefix < sizeof(body))
            (void)snprintf(body + prefix, sizeof(body) - (size_t)prefix, "%s", original);
    } else if (sender_address(message->from, address, sizeof(address)) != 0) {
        fputs("Não foi possível identificar o endereço do remetente.\n", stderr);
        free(original); cli_session_close(&session); free(message); return 1;
    } else {
        to = address;
        (void)snprintf(subject, sizeof(subject), "%s%s",
            strncasecmp(message->subject, "Re:", 3) == 0 ? "" : "Re: ", message->subject);
        size_t used = (size_t)snprintf(body, sizeof(body), "%s\n\nEm %s, %s escreveu:\n",
            reply_text, message->date, message->from);
        for (const char *cursor = original; *cursor && used + 4 < sizeof(body);) {
            body[used++] = '>'; body[used++] = ' ';
            while (*cursor && *cursor != '\n' && used + 2 < sizeof(body)) body[used++] = *cursor++;
            body[used++] = '\n';
            if (*cursor == '\n') cursor++;
        }
        body[used] = '\0';
    }
    cli_session_close(&session);
    free(original);
    free(message);
    char *send_argv[] = {(char *)"mailcli", (char *)"send", argv[2],
        (char *)"--to", (char *)to, (char *)"--subject", subject,
        (char *)"--body", body, (char *)"--in-reply-to", reply_id, NULL};
    int send_argc = forward ? 9 : 11;
    if (forward) { send_argv[9] = NULL; send_argc = 9; }
    int result = cli_send_command(send_argc, send_argv, NULL, NULL, NULL, NULL);
    wipe_buffer(body, sizeof(body));
    return result;
}

static int cli_draft_command(int argc, char **argv)
{
    sqlite3 *db = NULL;
    const char *path = storage_default_path();
    char recipient[256] = {0}, subject[513] = {0}, body[8193] = {0};
    char reply_id[256] = {0}, attachment[512] = {0};
    if (argc < 4) { fputs("Uso: mailcli draft EMAIL show|send|clear|save ...\n", stderr); return 2; }
    (void)umask(0077);
    if (path == NULL || storage_open(&db, path) != 0) return 1;
    int result = 1;
    if (strcmp(argv[3], "clear") == 0 && argc == 4) {
        result = storage_draft_delete(db, argv[2]) == 0 ? 0 : 1;
        if (result == 0) print_notice("SUCESSO", "Rascunho removido.");
    } else if (strcmp(argv[3], "show") == 0 && argc == 4) {
        if (storage_draft_load(db, argv[2], recipient, sizeof(recipient), subject, sizeof(subject),
                body, sizeof(body), reply_id, sizeof(reply_id), attachment, sizeof(attachment)) == 0) {
            if (unicode_ui_enabled()) {
                char line[768];
                box_open("RASCUNHO");
                (void)snprintf(line, sizeof(line), "Para: %s", recipient); box_line(line);
                (void)snprintf(line, sizeof(line), "Assunto: %s", subject); box_line(line);
                (void)snprintf(line, sizeof(line), "Anexo: %s", attachment[0] ? attachment : "nenhum"); box_line(line);
                box_close();
                box_open("CORPO"); box_close();
                print_terminal_safe(body, strlen(body)); putchar('\n');
            } else {
                fputs("Para: ", stdout); print_terminal_safe(recipient, strlen(recipient));
                fputs("\nAssunto: ", stdout); print_terminal_safe(subject, strlen(subject));
                fputs("\nAnexo: ", stdout);
                print_terminal_safe(attachment[0] ? attachment : "nenhum",
                                    strlen(attachment[0] ? attachment : "nenhum"));
                fputs("\n\n", stdout); print_terminal_safe(body, strlen(body)); putchar('\n');
            }
            result = 0;
        } else fputs("Nenhum rascunho local para esta conta.\n", stderr);
    } else if (strcmp(argv[3], "send") == 0 && argc == 4) {
        if (storage_draft_load(db, argv[2], recipient, sizeof(recipient), subject, sizeof(subject),
                body, sizeof(body), reply_id, sizeof(reply_id), attachment, sizeof(attachment)) == 0) {
            char *send_argv[] = {(char *)"mailcli", (char *)"send", argv[2],
                (char *)"--to", recipient, (char *)"--subject", subject,
                (char *)"--body", body, (char *)"--in-reply-to", reply_id,
                (char *)"--attachment", attachment, NULL};
            int send_argc = attachment[0] ? 13 : 11;
            result = cli_send_command(send_argc, send_argv, NULL, NULL, NULL, NULL);
            if (result == 0) (void)storage_draft_delete(db, argv[2]);
        } else {
            fputs("Nenhum rascunho local para esta conta.\n", stderr);
            result = 1;
        }
    } else if (strcmp(argv[3], "save") == 0 && (argc == 7 || argc == 8)) {
        if (strlen(argv[6]) >= sizeof(body)) fputs("Texto excede 8 KiB.\n", stderr);
        else {
            (void)snprintf(body, sizeof(body), "%s", argv[6]);
            if (argc == 8) (void)snprintf(attachment, sizeof(attachment), "%s", argv[7]);
            result = storage_draft_save(db, argv[2], argv[4], argv[5], body, "", attachment) == 0 ? 0 : 1;
            if (result == 0) print_notice("SUCESSO", "Rascunho salvo localmente.");
        }
    } else {
        fputs("Uso: mailcli draft EMAIL show|send|clear|save PARA ASSUNTO TEXTO [ANEXO]\n", stderr);
        result = 2;
    }
    wipe_buffer(body, sizeof(body));
    sqlite3_close(db);
    return result;
}

static void print_command_help(const char *command)
{
    if (strcmp(command, "inbox") == 0) {
        const char *lines[] = {
            "mailcli inbox EMAIL [atalho] [opções]",
            "Sem atalho, mostra a categoria Principal.",
            "-m Principal · -s Social · -o Promoções",
            "-u Atualizações · -f Fóruns",
            "--category aceita principal, social, promocoes,",
            "atualizacoes, foruns ou compras.",
            "Outras opções: --folder, --limit, --unread, --starred,",
            "--local-search e --offline."
        };
        print_text_lines("USO DO INBOX", lines, sizeof(lines) / sizeof(lines[0]));
    }
    else if (strcmp(command, "search") == 0)
        print_notice("USO", _("Uso: mailcli search EMAIL TERMO [--folder PASTA] [--limit 1..300]"));
    else if (strcmp(command, "read") == 0)
        print_notice("USO", _("Uso: mailcli read EMAIL UID [--folder PASTA]"));
    else if (strcmp(command, "send") == 0)
        print_notice("USO", _("Uso: mailcli send EMAIL --to ENDEREÇO --subject ASSUNTO (--body TEXTO | --body-file ARQUIVO) [--attachment ARQUIVO] [--in-reply-to ID]"));
    else if (strcmp(command, "reply") == 0)
        print_notice("USO", _("Uso: mailcli reply EMAIL UID --body TEXTO [--folder PASTA]"));
    else if (strcmp(command, "forward") == 0)
        print_notice("USO", _("Uso: mailcli forward EMAIL UID PARA --body TEXTO [--folder PASTA]"));
    else if (strcmp(command, "act") == 0)
        print_notice("USO", _("Uso: mailcli act EMAIL UID ler|nao-lida|sinalizar|dessinalizar|excluir|arquivar [--folder PASTA]"));
    else if (strcmp(command, "attachments") == 0)
        print_notice("USO", _("Uso: mailcli attachments EMAIL UID [--folder PASTA] [--output PASTA_EXISTENTE]"));
    else if (strcmp(command, "folders") == 0)
        print_notice("USO", _("Uso: mailcli folders EMAIL"));
    else if (strcmp(command, "contacts") == 0)
        print_notice("USO", _("Uso: mailcli contacts EMAIL"));
    else if (strcmp(command, "draft") == 0)
        print_notice("USO", _("Uso: mailcli draft EMAIL show|send|clear|save PARA ASSUNTO TEXTO [ANEXO]"));
    else if (strcmp(command, "login") == 0)
        print_login_help("mailcli");
    else if (strcmp(command, "accounts") == 0 || strcmp(command, "account-add") == 0 ||
             strcmp(command, "account-remove") == 0 || strcmp(command, "oauth-client") == 0)
        print_account_help("mailcli", command);
    else print_help("mailcli");
}

int cli_run(int argc, char **argv)
{
    (void)setlocale(LC_CTYPE, "");
    if (argc >= 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--language") == 0)) {
        if (argc == 2) {
            char current[64];
            (void)snprintf(current, sizeof(current), _("Idioma atual: %s"), i18n_language());
            const char *lines[] = {current, _("Idiomas disponíveis: en_US, pt_BR, es_ES.")};
            print_text_lines(_("IDIOMA"), lines, sizeof(lines) / sizeof(lines[0]));
            return 0;
        }
        if (argc != 3 || i18n_set_language(argv[2]) != 0) {
            print_error_message(_("Locale inválido ou não foi possível salvar o idioma. Use en_US, pt_BR ou es_ES."));
            return 2;
        }
        const char *language_name = strcmp(i18n_language(), "pt_BR") == 0 ? _("PORTUGUÊS") :
            strcmp(i18n_language(), "es_ES") == 0 ? _("ESPANHOL") : _("INGLÊS");
        char message[128];
        (void)snprintf(message, sizeof(message), _("Idioma alterado para %s (%s)."),
            language_name, i18n_language());
        print_notice(_("IDIOMA"), message);
        return 0;
    }
    if (argc == 1 || (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0))) {
        print_help(argv[0]);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        print_notice(_("VERSÃO"), "MailCLI " MAILCLI_VERSION);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[argc - 1], "--help") == 0) {
        print_command_help(argv[1]);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "login") == 0) return login_command(argc, argv);
    if (argc >= 2 && (strcmp(argv[1], "accounts") == 0 || strcmp(argv[1], "account-add") == 0 ||
                      strcmp(argv[1], "account-remove") == 0 || strcmp(argv[1], "oauth-client") == 0)) {
        return account_command(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "folders") == 0) return cli_folders_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "contacts") == 0) return cli_contacts_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "inbox") == 0) return argc >= 3 ? cli_inbox_command(argc, argv, 0) : 2;
    if (argc >= 2 && strcmp(argv[1], "search") == 0) return cli_inbox_command(argc, argv, 1);
    if (argc >= 2 && strcmp(argv[1], "read") == 0) return cli_read_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "act") == 0) return cli_action_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "attachments") == 0) return cli_attachments_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "send") == 0) return cli_send_command(argc, argv, NULL, NULL, NULL, NULL);
    if (argc >= 2 && strcmp(argv[1], "reply") == 0) return cli_reply_forward(argc, argv, 0);
    if (argc >= 2 && strcmp(argv[1], "forward") == 0) return cli_reply_forward(argc, argv, 1);
    if (argc >= 2 && strcmp(argv[1], "draft") == 0) return cli_draft_command(argc, argv);
    fprintf(stderr, "Opção inválida. Use '%s --help'.\n", argv[0]);
    return 2;
}
