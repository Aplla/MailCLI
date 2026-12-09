#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdarg.h>
#include <ctype.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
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
#include "cli_output.h"
#include "application.h"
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

#include "version.h"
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
static void box_close(void);
static int confirm_cli(const char *prompt);
static int open_feature_db(sqlite3 **db);


static void print_help(const char *program)
{
    puts("mailcli --json COMMAND ...  |  sent-folder EMAIL show|clear|set MAILBOX");
    if (unicode_ui_enabled()) {
        const char *language = i18n_language();
        puts(strcmp(language, "pt_BR") == 0 ? "╭─────────────────────── MAILCLI — CORREIO NO TERMINAL ───────────────────────╮" :
            strcmp(language, "es_ES") == 0 ? "╭────────────────────── MAILCLI — CORREO EN LA TERMINAL ──────────────────────╮" : "╭────────────────────────── MAILCLI — TERMINAL MAIL ──────────────────────────╮");
        puts("│                                                                             │");
        puts(strcmp(language, "pt_BR") == 0 ? "├────────────────────────────────── INÍCIO ───────────────────────────────────┤" :
            strcmp(language, "es_ES") == 0 ? "├────────────────────────────────── INICIO ───────────────────────────────────┤" : "├────────────────────────────── GETTING STARTED ──────────────────────────────┤");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli — Mostra esta ajuda.                                               │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli — Muestra esta ayuda.                                              │" : "│  mailcli — Show this help.                                                  │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli --tui — Abre a interface interativa.                               │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli --tui — Abre la interfaz interactiva.                              │" : "│  mailcli --tui — Open the interactive interface.                            │");
        puts(strcmp(language, "pt_BR") == 0 ? "├────────────────────────────────── CONTAS ───────────────────────────────────┤" :
            strcmp(language, "es_ES") == 0 ? "├────────────────────────────────── CUENTAS ──────────────────────────────────┤" : "├───────────────────────────────── ACCOUNTS ──────────────────────────────────┤");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli accounts — Lista as contas configuradas.                           │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli accounts — Lista las cuentas configuradas.                         │" : "│  mailcli accounts — List configured accounts.                               │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli account-add EMAIL — Cadastra uma conta.                            │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli account-add EMAIL — Registra una cuenta.                           │" : "│  mailcli account-add EMAIL — Add an account.                                │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli account-remove EMAIL — Remove uma conta.                           │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli account-remove EMAIL — Elimina una cuenta.                         │" : "│  mailcli account-remove EMAIL — Remove an account.                          │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli oauth-client EMAIL CLIENT_ID — Configura OAuth.                    │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli oauth-client EMAIL CLIENT_ID — Configura OAuth.                    │" : "│  mailcli oauth-client EMAIL CLIENT_ID — Configure OAuth.                    │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli login EMAIL [--oauth2] — Testa IMAP e SMTP.                        │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli login EMAIL [--oauth2] — Prueba IMAP y SMTP.                       │" : "│  mailcli login EMAIL [--oauth2] — Test IMAP and SMTP.                       │");
        puts(strcmp(language, "pt_BR") == 0 ? "├────────────────────────────────── CORREIO ──────────────────────────────────┤" :
            strcmp(language, "es_ES") == 0 ? "├────────────────────────────────── CORREO ───────────────────────────────────┤" : "├─────────────────────────────────── MAIL ────────────────────────────────────┤");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli folders EMAIL — Lista pastas remotas.                              │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli folders EMAIL — Lista carpetas remotas.                            │" : "│  mailcli folders EMAIL — List remote folders.                               │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli contacts EMAIL — Lista contatos recentes.                          │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli contacts EMAIL — Lista contactos recientes.                        │" : "│  mailcli contacts EMAIL — List recent contacts.                             │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli inbox EMAIL [options] — Lista e filtra mensagens.                  │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli inbox EMAIL [options] — Lista y filtra mensajes.                   │" : "│  mailcli inbox EMAIL [options] — List and filter messages.                  │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli search EMAIL TERM — Pesquisa no servidor IMAP.                     │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli search EMAIL TERM — Busca en el servidor IMAP.                     │" : "│  mailcli search EMAIL TERM — Search the IMAP server.                        │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli read EMAIL UID — Mostra uma mensagem completa.                     │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli read EMAIL UID — Muestra un mensaje completo.                      │" : "│  mailcli read EMAIL UID — Show a full message.                              │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli act EMAIL UID ACTION — Altera o estado da mensagem.                │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli act EMAIL UID ACTION — Cambia el estado del mensaje.               │" : "│  mailcli act EMAIL UID ACTION — Change message status.                      │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli attachments EMAIL UID — Baixa os anexos.                           │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli attachments EMAIL UID — Descarga los adjuntos.                     │" : "│  mailcli attachments EMAIL UID — Download attachments.                      │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli export EMAIL UID — Exporta a mensagem como EML.                    │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli export EMAIL UID — Exporta un mensaje como EML.                    │" : "│  mailcli export EMAIL UID — Export a message as EML.                        │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli send EMAIL --to ADDRESS — Envia uma mensagem.                      │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli send EMAIL --to ADDRESS — Envía un mensaje.                        │" : "│  mailcli send EMAIL --to ADDRESS — Send a message.                          │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli reply EMAIL UID --body TEXT — Responde ao remetente.               │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli reply EMAIL UID --body TEXT — Responde al remitente.               │" : "│  mailcli reply EMAIL UID --body TEXT — Reply to the sender.                 │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli forward EMAIL UID TO --body TEXT — Encaminha.                      │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli forward EMAIL UID TO --body TEXT — Reenvía un mensaje.             │" : "│  mailcli forward EMAIL UID TO --body TEXT — Forward a message.              │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli draft EMAIL show|send|clear|save — Gerencia rascunhos.             │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli draft EMAIL show|send|clear|save — Gestiona borradores.            │" : "│  mailcli draft EMAIL show|send|clear|save — Manage drafts.                  │");
        puts(strcmp(language, "pt_BR") == 0 ? "├─────────────────────────────── MAIS RECURSOS ───────────────────────────────┤" :
            strcmp(language, "es_ES") == 0 ? "├─────────────────────────────── MÁS FUNCIONES ───────────────────────────────┤" : "├─────────────────────────────── MORE FEATURES ───────────────────────────────┤");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli batch EMAIL ACTION — Aplica ação a várias mensagens.               │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli batch EMAIL ACTION — Aplica acciones a varios mensajes.            │" : "│  mailcli batch EMAIL ACTION — Apply actions to many messages.               │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli filter save|list|delete — Salva filtros.                           │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli filter save|list|delete — Guarda filtros de búsqueda.              │" : "│  mailcli filter save|list|delete — Save search filters.                     │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli snooze EMAIL — Adia e restaura mensagens.                          │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli snooze EMAIL — Posponer y restaurar mensajes.                      │" : "│  mailcli snooze EMAIL — Snooze and restore messages.                        │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli threads EMAIL — Agrupa conversas por assunto.                      │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli threads EMAIL — Agrupa conversaciones por asunto.                  │" : "│  mailcli threads EMAIL — Group threads by subject.                          │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli watch EMAIL — Avisa sobre novas mensagens.                         │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli watch EMAIL — Avisa sobre mensajes nuevos.                         │" : "│  mailcli watch EMAIL — Notify about new messages.                           │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli signature EMAIL — Gerencia a assinatura.                           │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli signature EMAIL — Gestiona la firma.                               │" : "│  mailcli signature EMAIL — Manage the signature.                            │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli template EMAIL — Gerencia modelos.                                 │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli template EMAIL — Gestiona plantillas.                              │" : "│  mailcli template EMAIL — Manage templates.                                 │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli schedule EMAIL — Agenda e gerencia envios.                         │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli schedule EMAIL — Programa y gestiona envíos.                       │" : "│  mailcli schedule EMAIL — Schedule and manage messages.                     │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli config export|import FILE — Backup cifrado.                        │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli config export|import FILE — Copia cifrada de la cuenta.            │" : "│  mailcli config export|import FILE — Encrypted account backup.              │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli keys list|set|reset — Configura atalhos da TUI.                    │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli keys list|set|reset — Configura atajos de la TUI.                  │" : "│  mailcli keys list|set|reset — Configure TUI shortcuts.                     │");
        puts(strcmp(language, "pt_BR") == 0 ? "├────────────────────────────────── OPÇÕES ───────────────────────────────────┤" :
            strcmp(language, "es_ES") == 0 ? "├───────────────────────────────── OPCIONES ──────────────────────────────────┤" : "├────────────────────────────────── OPTIONS ──────────────────────────────────┤");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli -h, --help — Mostra esta ajuda.                                    │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli -h, --help — Muestra esta ayuda.                                   │" : "│  mailcli -h, --help — Show this help.                                       │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli --version — Mostra a versão instalada.                             │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli --version — Muestra la versión instalada.                          │" : "│  mailcli --version — Show the installed version.                            │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli -l LOCALE — Altera o idioma (en_US, pt_BR, es_ES).                 │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli -l LOCALE — Cambia el idioma (en_US, pt_BR, es_ES).                │" : "│  mailcli -l LOCALE — Change language (en_US, pt_BR, es_ES).                 │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli inbox EMAIL --help — Mostra categorias e filtros.                  │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli inbox EMAIL --help — Muestra categorías y filtros.                 │" : "│  mailcli inbox EMAIL --help — Show categories and filters.                  │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  mailcli send EMAIL --help — Mostra modelos e agendamento.                  │" :
            strcmp(language, "es_ES") == 0 ? "│  mailcli send EMAIL --help — Muestra plantillas y programación.             │" : "│  mailcli send EMAIL --help — Show templates and scheduling.                 │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  Use --yes para confirmar envios sem interação.                             │" :
            strcmp(language, "es_ES") == 0 ? "│  Use --yes para confirmar envíos sin interacción.                           │" : "│  Use --yes to confirm sends without interaction.                            │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  MAILCLI_UI=plain desativa as molduras.                                     │" :
            strcmp(language, "es_ES") == 0 ? "│  MAILCLI_UI=plain desactiva los marcos.                                     │" : "│  MAILCLI_UI=plain disables frames.                                          │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  MAILCLI_UI=unicode força molduras Unicode.                                 │" :
            strcmp(language, "es_ES") == 0 ? "│  MAILCLI_UI=unicode fuerza los marcos Unicode.                              │" : "│  MAILCLI_UI=unicode forces Unicode frames.                                  │");
        puts(strcmp(language, "pt_BR") == 0 ? "│  Senhas são ocultas; tokens OAuth ficam no cofre do sistema.                │" :
            strcmp(language, "es_ES") == 0 ? "│  Las contraseñas se ocultan; los tokens OAuth usan el almacén del sistema.  │" : "│  Passwords are hidden; OAuth tokens use the system credential vault.        │");
        puts("╰─────────────────────────────────────────────────────────────────────────────╯");
        return;
    }
    printf(_("MailCLI %s — e-mail no terminal"), MAILCLI_VERSION);
    putchar('\n'); putchar('\n');
    puts(_("COMO COMEÇAR"));
    (void)program;
    printf("  %-40s %s\n", "mailcli", _("Abre esta ajuda."));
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
    printf("  %-40s %s\n", "mailcli export EMAIL UID [options]", _("Exporta a mensagem como arquivo EML."));
    printf("  %-40s %s\n", "mailcli send EMAIL --to ADDRESS ...", _("Envia uma mensagem."));
    printf("  %-40s %s\n", "mailcli reply EMAIL UID --body TEXT", _("Responde ao remetente."));
    printf("  %-40s %s\n", "mailcli forward EMAIL UID TO --body TEXT", _("Encaminha uma mensagem."));
    printf("  %-40s %s\n", "mailcli draft EMAIL show|send|clear|save", _("Gerencia o rascunho local."));
    putchar('\n'); puts(_("MAIS RECURSOS"));
    printf("  %-40s %s\n", "mailcli batch EMAIL ACTION ...", _("Aplica uma ação a várias mensagens."));
    printf("  %-40s %s\n", "mailcli filter save|list|delete ...", _("Salva filtros de pesquisa."));
    printf("  %-40s %s\n", "mailcli snooze EMAIL ...", _("Adia e restaura mensagens."));
    printf("  %-40s %s\n", "mailcli threads EMAIL", _("Agrupa conversas por assunto."));
    printf("  %-40s %s\n", "mailcli watch EMAIL", _("Avisa sobre novas mensagens."));
    printf("  %-40s %s\n", "mailcli signature EMAIL ...", _("Gerencia a assinatura de envio."));
    printf("  %-40s %s\n", "mailcli template EMAIL ...", _("Gerencia modelos de mensagem."));
    printf("  %-40s %s\n", "mailcli schedule EMAIL ...", _("Agenda e gerencia envios."));
    printf("  %-40s %s\n", "mailcli config export|import FILE", _("Transfere cópia cifrada da conta."));
    printf("  %-40s %s\n", "mailcli keys list|set|reset", _("Configura atalhos da TUI."));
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
                !provider_valid_email(account.email) || !provider_valid_host(account.imap_host) ||
                !provider_valid_host(account.smtp_host)) {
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

static int cli_session_open_local(const char *email, CliSession *session);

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
    if (cli_session_open_local(email, session) != 0) return -1;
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

static int cli_session_open_local(const char *email, CliSession *session)
{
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

static int parse_unsigned_decimal(const char *text, unsigned long minimum,
                                  unsigned long maximum, unsigned long *value)
{
    char *end = NULL;
    unsigned long parsed;
    if (text == NULL || text[0] == '\0' || value == NULL) return -1;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p < '0' || *p > '9') return -1;
    errno = 0;
    parsed = strtoul(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0' || parsed < minimum || parsed > maximum) return -1;
    *value = parsed;
    return 0;
}

static int parse_uid(const char *text, unsigned long *uid)
{
    return parse_unsigned_decimal(text, 1, UINT32_MAX, uid);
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
            fputs(result == MAIL_SYNC_INCOMPLETE
                ? "Aviso: sincronização incompleta; cache anterior preservado, exibindo a cópia local.\n"
                : "Aviso: servidor indisponível; exibindo a cópia local.\n", stderr);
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
        (void)snprintf(line, sizeof(line), "Cache: %s", mail_application_body_availability(message));
        box_line(line);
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
    printf("\n   Cache: %s", mail_application_body_availability(message));
    putchar('\n');
}

typedef struct {
    MailCategory category;
    int unread;
    int starred;
    const char *local_filter;
    const char *from;
    const char *subject;
    const char *after;
    const char *before;
} MessageFilter;

static int message_date_key(const char *source, char output[11])
{
    struct tm date = {0};
    const char *locale = setlocale(LC_TIME, NULL);
    char saved_locale[128] = {0};
    if (locale != NULL) (void)snprintf(saved_locale, sizeof(saved_locale), "%s", locale);
    (void)setlocale(LC_TIME, "C");
    char *parsed = strptime(source, "%a, %d %b %Y %H:%M:%S", &date);
    if (parsed == NULL) parsed = strptime(source, "%a, %d %b %Y %H:%M", &date);
    if (saved_locale[0] != '\0') (void)setlocale(LC_TIME, saved_locale);
    if (parsed == NULL) return -1;
    (void)strftime(output, 11, "%Y-%m-%d", &date);
    return 0;
}

static int message_matches_filters(const MailMessage *message, const MessageFilter *filter)
{
    MailCategory current = message->category;
    if (current < MAIL_CATEGORY_PRIMARY || current > MAIL_CATEGORY_PURCHASES)
        current = MAIL_CATEGORY_PRIMARY;
    if (filter->category != MAIL_CATEGORY_UNKNOWN && current != filter->category) return 0;
    if (filter->unread && message->is_read) return 0;
    if (filter->starred && !message->is_starred) return 0;
    if (filter->local_filter != NULL &&
        strcasestr(message->from, filter->local_filter) == NULL &&
        strcasestr(message->subject, filter->local_filter) == NULL &&
        strcasestr(message->date, filter->local_filter) == NULL &&
        strcasestr(message->body, filter->local_filter) == NULL) return 0;
    if (filter->from != NULL && strcasestr(message->from, filter->from) == NULL) return 0;
    if (filter->subject != NULL && strcasestr(message->subject, filter->subject) == NULL) return 0;
    if (filter->after != NULL || filter->before != NULL) {
        char date[11];
        if (message_date_key(message->date, date) != 0) return 0;
        if (filter->after != NULL && strcmp(date, filter->after) < 0) return 0;
        if (filter->before != NULL && strcmp(date, filter->before) > 0) return 0;
    }
    return 1;
}

static time_t parse_local_time(const char *text)
{
    struct tm parsed = {0};
    char *end = strptime(text, "%Y-%m-%dT%H:%M", &parsed);
    if (end == NULL || *end != '\0') {
        memset(&parsed, 0, sizeof(parsed));
        end = strptime(text, "%Y-%m-%d %H:%M", &parsed);
    }
    if (end == NULL || *end != '\0') {
        memset(&parsed, 0, sizeof(parsed));
        end = strptime(text, "%Y-%m-%d", &parsed);
        if (end != NULL && *end == '\0') parsed.tm_hour = 23, parsed.tm_min = 59, parsed.tm_sec = 59;
    }
    if (end == NULL || *end != '\0') return (time_t)-1;
    parsed.tm_isdst = -1;
    return mktime(&parsed);
}

static int message_is_snoozed(sqlite3 *db, const char *email, const char *mailbox,
                              unsigned long uid)
{
    char name[320], wake_at[32], value2[256], value3[32], value4[8];
    (void)snprintf(name, sizeof(name), "%s:%lu", mailbox, uid);
    if (storage_feature_load(db, email, "snooze", name, wake_at, sizeof(wake_at),
            value2, sizeof(value2), value3, sizeof(value3), value4, sizeof(value4)) != 0) return 0;
    char *end = NULL;
    long long when = strtoll(wake_at, &end, 10);
    if (end == wake_at || *end != '\0') return 0;
    if ((time_t)when <= time(NULL)) {
        (void)storage_feature_delete(db, email, "snooze", name);
        return 0;
    }
    return 1;
}

static void print_message_export_header(const char *format)
{
    if (strcmp(format, "csv") == 0)
        puts("uid,read,starred,date,from,subject,body,body_availability");
    else puts("[");
}

static void print_json_string(const char *value)
{
    char *valid = g_utf8_make_valid(value ? value : "", -1);
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)valid; *p; ++p) {
        if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
        else if (*p == '\n') fputs("\\n", stdout);
        else if (*p == '\r') fputs("\\r", stdout);
        else if (*p == '\t') fputs("\\t", stdout);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
    g_free(valid);
}

static void print_csv_field(const char *value)
{
    putchar('"');
    for (const char *p = value ? value : ""; *p; ++p) {
        if (*p == '"') putchar('"');
        putchar(*p);
    }
    putchar('"');
}

static void print_message_export(const MailMessage *message, const char *format, int first)
{
    if (strcmp(format, "json") == 0) {
        if (!first) puts(",");
        printf("  {\"uid\":%lu,\"read\":%s,\"starred\":%s,\"date\":",
            message->uid, message->is_read ? "true" : "false",
            message->is_starred ? "true" : "false");
        print_json_string(message->date); fputs(",\"from\":", stdout);
        print_json_string(message->from); fputs(",\"subject\":", stdout);
        print_json_string(message->subject); fputs(",\"body\":", stdout);
        print_json_string(message->body); fputs(",\"body_availability\":", stdout);
        print_json_string(mail_application_body_availability(message));
        printf(",\"cached_body_bytes\":%zu,\"cache_body_limit\":%d}",
            strlen(message->body), MAILCLI_MESSAGE_BODY_LIMIT - 1);
    } else {
        printf("%lu,%s,%s,", message->uid, message->is_read ? "true" : "false",
            message->is_starred ? "true" : "false");
        print_csv_field(message->date); putchar(','); print_csv_field(message->from); putchar(',');
        print_csv_field(message->subject); putchar(','); print_csv_field(message->body); putchar(',');
        print_csv_field(mail_application_body_availability(message)); putchar('\n');
    }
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
    const char *local_filter = NULL, *filter_from = NULL, *filter_subject = NULL;
    const char *after = NULL, *before = NULL, *output_format = NULL, *saved_filter = NULL;
    char saved_filter_fields[4][256] = {{0}};
    MailMessage *messages = calloc(MAILCLI_INBOX_LIMIT, sizeof(*messages));
    if (messages == NULL) return 1;
    if (remote_search) {
        if (argc < 4) { fputs("Uso: mailcli search EMAIL TERMO [--folder PASTA]\n", stderr); free(messages); return 2; }
        query = argv[3];
    }
    for (int i = remote_search ? 4 : 3; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc) mailbox = argv[++i];
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
            unsigned long parsed;
            if (parse_unsigned_decimal(argv[++i], 1, MAILCLI_INBOX_LIMIT, &parsed) != 0) goto bad_args;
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
        else if (strcmp(argv[i], "--from") == 0 && i + 1 < argc) filter_from = argv[++i];
        else if (strcmp(argv[i], "--subject") == 0 && i + 1 < argc) filter_subject = argv[++i];
        else if (strcmp(argv[i], "--after") == 0 && i + 1 < argc) after = argv[++i];
        else if (strcmp(argv[i], "--before") == 0 && i + 1 < argc) before = argv[++i];
        else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            output_format = argv[++i];
            if (strcmp(output_format, "csv") != 0 && strcmp(output_format, "json") != 0) goto bad_args;
        }
        else if (strcmp(argv[i], "--filter") == 0 && i + 1 < argc) saved_filter = argv[++i];
        else goto bad_args;
    }
    if (offline && remote_search) {
        print_error_message(_("A opção --offline só pode ser usada com inbox; para filtrar o cache, use inbox --offline --local-search TERMO."));
        free(messages);
        return 2;
    }
    if ((offline ? cli_session_open_local(argv[2], &session) :
                   cli_session_open(argv[2], &session, 1)) != 0) {
        cli_session_close(&session);
        free(messages);
        return 1;
    }
    if (saved_filter != NULL) {
        if (storage_feature_load(session.db, session.email, "filter", saved_filter,
                saved_filter_fields[0], sizeof(saved_filter_fields[0]),
                saved_filter_fields[1], sizeof(saved_filter_fields[1]),
                saved_filter_fields[2], sizeof(saved_filter_fields[2]),
                saved_filter_fields[3], sizeof(saved_filter_fields[3])) != 0) {
            print_error_message(_("Filtro salvo não encontrado."));
            cli_session_close(&session); free(messages); return 2;
        }
        if (saved_filter_fields[0][0]) filter_from = saved_filter_fields[0];
        if (saved_filter_fields[1][0]) filter_subject = saved_filter_fields[1];
        if (saved_filter_fields[2][0]) after = saved_filter_fields[2];
        if (saved_filter_fields[3][0]) before = saved_filter_fields[3];
    }
    if ((after != NULL && (strlen(after) != 10 || after[4] != '-' || after[7] != '-')) ||
        (before != NULL && (strlen(before) != 10 || before[4] != '-' || before[7] != '-'))) {
        print_error_message(_("As datas devem usar o formato AAAA-MM-DD."));
        cli_session_close(&session); free(messages); return 2;
    }
    int fetch_result;
    if (offline && !remote_search) {
        fetch_result = storage_messages_load_recent_mailbox(session.db, session.email,
            mailbox, messages, MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
        if (fetch_result == 0 && uidvalidity != 0) {
            if (output_format == NULL) print_notice("RESULTADOS", _("Cópia local:"));
        }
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
        MessageFilter filter = {category, unread, starred, local_filter, filter_from,
            filter_subject, after, before};
        for (size_t i = 0; i < count; ++i)
            if (!message_is_snoozed(session.db, session.email, mailbox, messages[i].uid) &&
                message_matches_filters(&messages[i], &filter))
                matching++;
        size_t displayed = matching < limit ? matching : limit;
        if (output_format != NULL) {
            print_message_export_header(output_format);
        } else if (framed) {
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
            if (message_is_snoozed(session.db, session.email, mailbox, messages[i].uid) ||
                !message_matches_filters(&messages[i], &filter)) continue;
            if (output_format != NULL) print_message_export(&messages[i], output_format, shown == 0);
            else print_message_row(&messages[i]);
            shown++;
        }
        if (output_format != NULL && strcmp(output_format, "json") == 0) puts("\n]");
        else if (shown == 0 && output_format == NULL) {
            if (framed) box_line("Nenhuma mensagem corresponde aos filtros.");
            else puts("Nenhuma mensagem corresponde aos filtros.");
        }
        if (framed && output_format == NULL) box_close();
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
    if (mail_application_list_mailboxes(&session.account, session.imap_user,
            session.secret, session.oauth2, folders, 128, &count,
            error, sizeof(error), NULL) == 0) {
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
    int result = mail_application_apply_action(&session.account, session.imap_user,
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

static int cli_export_command(int argc, char **argv)
{
    CliSession session;
    char mailbox[256] = "INBOX", directory[PATH_MAX] = {0};
    char filename[128] = {0}, error[256] = {0};
    const char *home = getenv("HOME");
    unsigned long uid;
    if (home != NULL) (void)snprintf(directory, sizeof(directory), "%s/Downloads", home);
    if (argc < 4 || parse_uid(argv[3], &uid) != 0) {
        fputs(_("Usage: mailcli export EMAIL UID [--folder MAILBOX] [--output EXISTING_DIRECTORY]\n"), stderr);
        return 2;
    }
    for (int i = 4; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc)
            (void)snprintf(mailbox, sizeof(mailbox), "%s", argv[++i]);
        else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc)
            (void)snprintf(directory, sizeof(directory), "%s", argv[++i]);
        else {
            fputs(_("Invalid option for export.\n"), stderr);
            return 2;
        }
    }
    if (directory[0] == '\0') {
        print_error_message(_("The output directory could not be determined; use --output."));
        return 2;
    }
    if (cli_session_open(argv[2], &session, 1) != 0) {
        cli_session_close(&session);
        return 1;
    }
    int result = network_imap_export_message_eml(&session.account, session.imap_user,
        session.secret, session.oauth2, mailbox, uid, directory, filename,
        sizeof(filename), error, sizeof(error));
    if (result == 0) {
        char notice[PATH_MAX + 160];
        (void)snprintf(notice, sizeof(notice), _("Saved EML: %s/%s"), directory, filename);
        print_notice(_("MESSAGE EXPORT"), notice);
    } else print_error_value(_("Could not export the message: "), error);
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
    const char *template_name = NULL, *send_at = NULL;
    int with_signature = 1, confirmed = 0;
    char body[8193] = {0}, final_body[8193] = {0}, error[256] = {0};
    int result = 1;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) recipient = argv[++i];
        else if (strcmp(argv[i], "--subject") == 0 && i + 1 < argc) subject = argv[++i];
        else if (strcmp(argv[i], "--body") == 0 && i + 1 < argc) body_text = argv[++i];
        else if (strcmp(argv[i], "--body-file") == 0 && i + 1 < argc) body_file = argv[++i];
        else if (strcmp(argv[i], "--attachment") == 0 && i + 1 < argc) attachment = argv[++i];
        else if (strcmp(argv[i], "--in-reply-to") == 0 && i + 1 < argc) reply_id = argv[++i];
        else if (strcmp(argv[i], "--template") == 0 && i + 1 < argc) template_name = argv[++i];
        else if (strcmp(argv[i], "--at") == 0 && i + 1 < argc) send_at = argv[++i];
        else if (strcmp(argv[i], "--no-signature") == 0) with_signature = 0;
        else if (strcmp(argv[i], "--yes") == 0) confirmed = 1;
        else { fputs("Opção inválida para envio. Consulte 'mailcli send --help'.\n", stderr); return 2; }
    }
    if (recipient == NULL || (subject == NULL && template_name == NULL) ||
        (body_text == NULL && body_file == NULL && template_name == NULL) ||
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
    sqlite3 *feature_db = NULL;
    if (template_name != NULL || (with_signature && send_at != NULL)) {
        if (open_feature_db(&feature_db) != 0) { wipe_buffer(body, sizeof(body)); return 1; }
    }
    char template_subject[513] = {0}, template_body[8193] = {0};
    if (template_name != NULL) {
        char empty3[2], empty4[2];
        if (storage_feature_load(feature_db, argv[2], "template", template_name,
                template_subject, sizeof(template_subject), template_body, sizeof(template_body),
                empty3, sizeof(empty3), empty4, sizeof(empty4)) != 0) {
            print_error_message(_("Modelo salvo não encontrado."));
            if (feature_db) sqlite3_close(feature_db);
            wipe_buffer(body, sizeof(body)); return 2;
        }
        if (subject == NULL) subject = template_subject;
        if (body_text == NULL && body_file == NULL) body_text = template_body;
    }
    if (body_text == NULL || subject == NULL) {
        print_error_message(_("Informe assunto e corpo da mensagem."));
        if (feature_db) sqlite3_close(feature_db);
        wipe_buffer(body, sizeof(body)); return 2;
    }
    if (body_text[0] == '\0' && attachment == NULL) {
        fputs("A mensagem está vazia; informe o texto ou um anexo.\n", stderr);
        if (feature_db) sqlite3_close(feature_db);
        wipe_buffer(body, sizeof(body)); return 2;
    }
    if (with_signature) {
        if (feature_db == NULL && open_feature_db(&feature_db) != 0) { wipe_buffer(body, sizeof(body)); return 1; }
        char signature[2048], empty2[2], empty3[2], empty4[2];
        if (storage_feature_load(feature_db, argv[2], "signature", "default", signature, sizeof(signature),
                empty2, sizeof(empty2), empty3, sizeof(empty3), empty4, sizeof(empty4)) == 0 && signature[0]) {
            int size = snprintf(final_body, sizeof(final_body), "%s\n\n-- \n%s", body_text, signature);
            if (size < 0 || (size_t)size >= sizeof(final_body)) {
                print_error_message(_("Mensagem e assinatura excedem o limite de 8 KiB."));
                sqlite3_close(feature_db); wipe_buffer(body, sizeof(body)); return 2;
            }
            body_text = final_body;
        }
    }
    if (send_at != NULL) {
        time_t when = parse_local_time(send_at);
        if (when == (time_t)-1 || when <= time(NULL)) {
            print_error_message(_("Informe uma data futura válida."));
            if (feature_db) sqlite3_close(feature_db);
            wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body)); return 2;
        }
        char name[96], when_text[32];
        static unsigned long sequence;
        (void)snprintf(name, sizeof(name), "%lld-%ld-%lu", (long long)when, (long)getpid(), ++sequence);
        (void)snprintf(when_text, sizeof(when_text), "%lld", (long long)when);
        if (feature_db == NULL && open_feature_db(&feature_db) != 0) return 1;
        result = storage_feature_save(feature_db, argv[2], "schedule", name,
            recipient, subject, body_text, attachment ? attachment : "");
        if (feature_db) sqlite3_close(feature_db);
        if (result == 0) {
            char notice[160];
            (void)snprintf(notice, sizeof(notice), _("Envio agendado para %s."), send_at);
            print_notice(_("AGENDADO"), notice);
        }
        (void)when_text;
        wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body));
        return result == 0 ? 0 : 1;
    }
    if (feature_db) sqlite3_close(feature_db);
    if (!confirmed && !isatty(STDIN_FILENO)) {
        print_error_message(_("Non-interactive sending requires --yes."));
        wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body));
        return 2;
    }
    if (!confirmed) {
        fprintf(stderr, _("Para: %s\nAssunto: %s\nAnexo: %s\n"), recipient, subject,
            attachment ? attachment : _("nenhum"));
        if (!confirm_cli(_("Enviar esta mensagem agora?"))) {
            print_notice(_("CANCELADO"), _("Envio cancelado."));
            wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body)); return 0;
        }
    }
    if (cli_session_open(argv[2], &session, 0) != 0) {
        cli_session_close(&session); wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body)); return 1;
    }
    char sent_mailbox[256];
    if (mail_application_sent_mailbox(session.db, session.email, sent_mailbox) != 0) {
        print_error_message("Could not load Sent copy preference; nothing was sent.");
        cli_session_close(&session);
        wipe_buffer(body, sizeof(body)); wipe_buffer(final_body, sizeof(final_body));
        return 1;
    }
    MailSendRequest request = {.sent_mailbox = sent_mailbox, .account = &session.account, .username = session.smtp_user,
        .secret = session.secret, .oauth2 = session.oauth2, .recipient = recipient,
        .subject = subject, .body = body_text, .in_reply_to = reply_id,
        .attachment = attachment};
    result = mail_application_send(&request, error, sizeof(error));
    if (result >= 0) {
        (void)storage_contact_save(session.db, session.email, recipient);
        (void)storage_draft_delete(session.db, session.email);
        print_notice("SUCESSO", "Mensagem enviada.");
        if (result == 1) print_error_message(error);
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
    wipe_buffer(final_body, sizeof(final_body));
    return result == 0 ? 0 : result == 1 ? 3 : 1;
}

static int cli_sent_folder_command(int argc, char **argv)
{
    if (argc < 4 ||
        !((argc == 4 && (strcmp(argv[3], "show") == 0 || strcmp(argv[3], "clear") == 0)) ||
          (argc == 5 && strcmp(argv[3], "set") == 0))) {
        fputs("Usage: mailcli sent-folder EMAIL show|clear|set MAILBOX\n", stderr);
        return 2;
    }
    if (argc == 5 && (!argv[4][0] || strlen(argv[4]) > 255 || strpbrk(argv[4], "\r\n")))
        return 2;
    CliSession session;
    if (cli_session_open_local(argv[2], &session) != 0) {
        cli_session_close(&session);
        return 1;
    }
    sqlite3 *db = session.db;
    char mailbox[256];
    int result = -1;
    if (strcmp(argv[3], "show") == 0) {
        result = mail_application_sent_mailbox(db, argv[2], mailbox);
        if (result == 0) {
            print_terminal_safe(mailbox[0] ? mailbox : "provider-managed",
                strlen(mailbox[0] ? mailbox : "provider-managed"));
            putchar('\n');
        }
    } else {
        result = storage_feature_save(db, argv[2], "preferences", "sent-mailbox",
            argc == 5 ? argv[4] : "", "", "", "");
        if (result == 0) puts("Sent copy preference saved.");
    }
    cli_session_close(&session);
    return result == 0 ? 0 : 1;
}

static int cli_schedule_command(int argc, char **argv)
{
    if (argc < 4) {
        print_error_message(_("Uso: mailcli schedule EMAIL list|run|cancel [ID]"));
        return 2;
    }
    sqlite3 *db = NULL;
    if (open_feature_db(&db) != 0) return 1;
    int result = 2;
    if (strcmp(argv[3], "list") == 0 && argc == 4) {
        char names[128][256] = {{0}};
        size_t count = 0;
        result = storage_feature_list(db, argv[2], "schedule", names, 128, &count);
        if (result == 0) {
            int framed = unicode_ui_enabled();
            if (framed) box_open(_("ENVIOS AGENDADOS"));
            if (count == 0) {
                if (framed) box_line(_("Nenhum envio agendado."));
                else puts(_("Nenhum envio agendado."));
            }
            for (size_t i = 0; i < count; ++i) {
                char *end = NULL;
                long long when = strtoll(names[i], &end, 10);
                char notice[320];
                if (end == names[i]) continue;
                (void)snprintf(notice, sizeof(notice), "ID %.96s · %.96s", names[i], names[i]);
                if (when > 0) {
                    time_t timestamp = (time_t)when;
                    struct tm local;
                    char date[64];
                    if (localtime_r(&timestamp, &local) != NULL)
                        (void)strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
                    else (void)snprintf(date, sizeof(date), "%.63s", names[i]);
                    (void)snprintf(notice, sizeof(notice), "ID %.96s · %.63s", names[i], date);
                }
                if (framed) box_line(notice);
                else puts(notice);
            }
            if (framed) box_close();
        }
    } else if (strcmp(argv[3], "cancel") == 0 && argc == 5) {
        result = storage_feature_delete(db, argv[2], "schedule", argv[4]);
        if (result == 0) print_notice(_("SUCESSO"), _("Envio agendado cancelado."));
        else print_error_message(_("Envio agendado não encontrado."));
    } else if (strcmp(argv[3], "run") == 0 && argc == 4) {
        char names[128][256] = {{0}};
        size_t count = 0, sent = 0, due = 0;
        int copy_warning = 0;
        result = storage_feature_list(db, argv[2], "schedule", names, 128, &count);
        for (size_t i = 0; result == 0 && i < count; ++i) {
            char *end = NULL;
            long long when = strtoll(names[i], &end, 10);
            if (end == names[i] || when > (long long)time(NULL)) continue;
            due++;
            char recipient[256], subject[513], body[8193], attachment[512];
            if (storage_feature_load(db, argv[2], "schedule", names[i],
                    recipient, sizeof(recipient), subject, sizeof(subject),
                    body, sizeof(body), attachment, sizeof(attachment)) != 0) continue;
        char *send_argv[14] = {(char *)"mailcli", (char *)"send", argv[2],
                (char *)"--to", recipient, (char *)"--subject", subject,
            (char *)"--body", body, NULL, NULL, (char *)"--no-signature", (char *)"--yes", NULL};
            int send_argc = 10;
            if (attachment[0]) {
                send_argv[9] = (char *)"--attachment";
                send_argv[10] = attachment;
            send_argc = 13;
        } else {
            send_argv[9] = (char *)"--no-signature";
            send_argv[10] = (char *)"--yes";
            send_argc = 11;
        }
            int send_status = cli_send_command(send_argc, send_argv, NULL, NULL, NULL, NULL);
            if (send_status == 0 || send_status == 3) {
                if (send_status == 3) copy_warning = 1;
                (void)storage_feature_delete(db, argv[2], "schedule", names[i]);
                sent++;
            }
        }
        if (due > 0) {
            char summary[160];
            (void)snprintf(summary, sizeof(summary), _("%zu de %zu envios vencidos concluídos."), sent, due);
            print_notice(_("RESULTADO"), summary);
        }
        result = result != 0 || sent != due ? 1 : copy_warning ? 3 : 0;
    }
    sqlite3_close(db);
    return result < 0 ? 1 : result;
}

static int cli_watch_command(int argc, char **argv)
{
    if (argc < 3) {
        print_error_message(_("Uso: mailcli watch EMAIL [--interval SEGUNDOS] [--once]"));
        return 2;
    }
    unsigned interval = 60;
    int once = 0;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--once") == 0) once = 1;
        else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            unsigned long parsed;
            if (parse_unsigned_decimal(argv[++i], 5, 3600, &parsed) != 0) return 2;
            interval = (unsigned)parsed;
        } else return 2;
    }
    CliSession session;
    if (cli_session_open(argv[2], &session, 1) != 0) { cli_session_close(&session); return 1; }
    int result = 0;
    do {
        MailMessage *cached = calloc(MAILCLI_INBOX_LIMIT, sizeof(*cached));
        MailMessage *messages = calloc(MAILCLI_INBOX_LIMIT, sizeof(*messages));
        size_t cached_count = 0, count = 0;
        unsigned long old_validity = 0, uidvalidity = 0, last_uid = 0;
        if (cached == NULL || messages == NULL) {
            free(cached); free(messages); result = 1; break;
        }
        int had_cache = storage_messages_load_recent_mailbox(session.db, session.email,
            "INBOX", cached, MAILCLI_INBOX_LIMIT, &cached_count, &old_validity) == 0 && old_validity != 0;
        for (size_t i = 0; i < cached_count; ++i) if (cached[i].uid > last_uid) last_uid = cached[i].uid;
        int fetched = fetch_mailbox(&session, "INBOX", NULL, messages,
            MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
        if (fetched == 0 && had_cache && old_validity == uidvalidity) {
            size_t new_unread = 0;
            for (size_t i = 0; i < count; ++i)
                if (messages[i].uid > last_uid && !messages[i].is_read) new_unread++;
            if (new_unread > 0) {
                char notice[128];
                (void)snprintf(notice, sizeof(notice), _("%zu nova(s) mensagem(ns)"), new_unread);
                print_notice(_("NOVO CORREIO"), notice);
            }
        }
        free(cached); free(messages);
        char *schedule_argv[] = {(char *)"mailcli", (char *)"schedule", argv[2], (char *)"run", NULL};
        int scheduled = cli_schedule_command(4, schedule_argv);
        if (fetched != 0 || scheduled == 1) result = 1;
        else if (scheduled != 0) result = scheduled;
        if (once || result != 0) break;
        (void)sleep(interval);
    } while (1);
    cli_session_close(&session);
    return result;
}

static void normalize_thread_subject(const char *subject, char output[256])
{
    const char *start = subject;
    for (;;) {
        while (*start == ' ' || *start == '\t') start++;
        if (strncasecmp(start, "re:", 3) == 0) start += 3;
        else if (strncasecmp(start, "fwd:", 4) == 0) start += 4;
        else if (strncasecmp(start, "fw:", 3) == 0) start += 3;
        else break;
    }
    while (*start == ' ' || *start == '\t') start++;
    (void)snprintf(output, 256, "%s", start[0] ? start : _("(sem assunto)"));
}

static int cli_threads_command(int argc, char **argv)
{
    if (argc < 3 || argc > 5) {
        print_error_message(_("Uso: mailcli threads EMAIL [--folder PASTA] [--limit N]"));
        return 2;
    }
    const char *mailbox = "INBOX";
    size_t limit = 50, count = 0;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc) mailbox = argv[++i];
        else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc) {
            unsigned long n;
            if (parse_unsigned_decimal(argv[++i], 1, MAILCLI_INBOX_LIMIT, &n) != 0) return 2;
            limit = (size_t)n;
        } else return 2;
    }
    CliSession session;
    MailMessage *messages = calloc(MAILCLI_INBOX_LIMIT, sizeof(*messages));
    if (messages == NULL) return 1;
    unsigned long uidvalidity = 0;
    if (cli_session_open(argv[2], &session, 1) != 0) {
        cli_session_close(&session); free(messages); return 1;
    }
    int result = fetch_mailbox(&session, mailbox, NULL, messages,
        MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
    if (result == 0) {
        char subjects[MAILCLI_INBOX_LIMIT][256];
        size_t counts[MAILCLI_INBOX_LIMIT] = {0};
        size_t representatives[MAILCLI_INBOX_LIMIT] = {0};
        size_t thread_count = 0;
        for (size_t i = 0; i < count; ++i) {
            char normalized[256];
            normalize_thread_subject(messages[i].subject, normalized);
            size_t group = 0;
            for (; group < thread_count; ++group)
                if (strcasecmp(subjects[group], normalized) == 0) break;
            if (group == thread_count) {
                (void)snprintf(subjects[group], sizeof(subjects[group]), "%s", normalized);
                representatives[group] = i;
                thread_count++;
            } else if (messages[i].uid > messages[representatives[group]].uid) representatives[group] = i;
            counts[group]++;
        }
        int framed = unicode_ui_enabled();
        if (framed) box_open(_("CONVERSAS"));
        size_t shown = 0;
        for (size_t i = 0; i < thread_count && shown < limit; ++i) {
            size_t index = representatives[i];
            char row[512];
            (void)snprintf(row, sizeof(row), _("%zu mensagem(ns) · %s · %s"),
                counts[i], subjects[i], messages[index].from);
            if (framed) box_line(row); else puts(row);
            shown++;
        }
        if (thread_count == 0) {
            if (framed) box_line(_("Nenhuma conversa encontrada."));
            else puts(_("Nenhuma conversa encontrada."));
        }
        if (framed) box_close();
    }
    cli_session_close(&session);
    free(messages);
    return result == 0 ? 0 : 1;
}

static const char *const key_action_names[] = {
    "quit", "add-account", "switch-account", "refresh", "compose", "inbox",
    "purchases", "folders", "unread", "starred", "delete", "archive", "search", "snooze", "threads", "tools"
};
static const char *const key_action_labels[] = {
    "Sair", "Adicionar conta", "Trocar conta", "Atualizar", "Escrever mensagem",
    "Caixa de entrada", "Compras", "Pastas", "Não lidas", "Sinalizadas",
    "Excluir", "Arquivar", "Buscar", "Adiar mensagem", "Agrupar conversas", "Mais recursos"
};
static const char key_defaults[] = {'q','a','s','l','c','i','p','f','u','v','d','e','/','z','t','m'};

static int read_keybindings(char *keys, size_t count)
{
    if (count < sizeof(key_defaults)) return -1;
    memcpy(keys, key_defaults, sizeof(key_defaults));
    char path[4096];
    if (i18n_user_config_path("keys", path, sizeof(path), 0) != 0) return -1;
    FILE *file = fopen(path, "r");
    if (file == NULL) return 0;
    char line[128];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *equals = strchr(line, '=');
        if (equals == NULL) continue;
        *equals++ = '\0';
        char *end = strpbrk(equals, "\r\n");
        if (end != NULL) *end = '\0';
        if (equals[0] == '\0' || equals[1] != '\0') continue;
        for (size_t i = 0; i < sizeof(key_action_names) / sizeof(key_action_names[0]); ++i)
            if (strcmp(line, key_action_names[i]) == 0) keys[i] = equals[0];
    }
    fclose(file);
    return 0;
}

static int cli_keys_command(int argc, char **argv)
{
    size_t count = sizeof(key_action_names) / sizeof(key_action_names[0]);
    char keys[sizeof(key_defaults)];
    if (read_keybindings(keys, sizeof(keys)) != 0) return 1;
    char path[4096];
    if (i18n_user_config_path("keys", path, sizeof(path), 0) != 0) return 1;
    if (argc == 3 && strcmp(argv[2], "reset") == 0) {
        if (unlink(path) != 0 && errno != ENOENT) return 1;
        print_notice(_("SUCESSO"), _("Atalhos restaurados."));
        return 0;
    }
    if (argc == 5 && strcmp(argv[2], "set") == 0) {
        if (argv[4][0] == '\0' || argv[4][1] != '\0' || (unsigned char)argv[4][0] < 0x21 ||
            (unsigned char)argv[4][0] > 0x7e || isdigit((unsigned char)argv[4][0]) ||
            argv[4][0] == '*' || tolower((unsigned char)argv[4][0]) == 'r' ||
            tolower((unsigned char)argv[4][0]) == 'g') {
            print_error_message(_("Use uma única tecla ASCII visível."));
            return 2;
        }
        size_t selected = count;
        for (size_t i = 0; i < count; ++i)
            if (strcmp(argv[3], key_action_names[i]) == 0) selected = i;
        if (selected == count) { print_error_message(_("Ação de atalho desconhecida.")); return 2; }
        for (size_t i = 0; i < count; ++i)
            if (i != selected && keys[i] == argv[4][0]) {
                print_error_message(_("Essa tecla já está atribuída a outra ação."));
                return 2;
            }
        char new_key = isalpha((unsigned char)argv[4][0])
            ? (char)tolower((unsigned char)argv[4][0]) : argv[4][0];
        for (size_t i = 0; i < count; ++i)
            if (i != selected && tolower((unsigned char)keys[i]) == tolower((unsigned char)new_key)) {
                print_error_message(_("Essa tecla já está atribuída a outra ação."));
                return 2;
            }
        keys[selected] = new_key;
        if (i18n_user_config_path("keys", path, sizeof(path), 1) != 0) return 1;
        mode_t old = umask(0077);
        FILE *file = fopen(path, "w");
        if (file == NULL) { (void)umask(old); return 1; }
        int ok = 1;
        for (size_t i = 0; i < count; ++i)
            if (fprintf(file, "%s=%c\n", key_action_names[i], keys[i]) < 0) ok = 0;
        if (fclose(file) != 0) ok = 0;
        (void)umask(old);
        if (ok) print_notice(_("SUCESSO"), _("Atalho atualizado."));
        return ok ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[2], "list") == 0) {
        int framed = unicode_ui_enabled();
        if (framed) box_open(_("ATALHOS DA TUI"));
        for (size_t i = 0; i < count; ++i) {
            char line[128];
            (void)snprintf(line, sizeof(line), "%s · %c", _(key_action_labels[i]), keys[i]);
            if (framed) box_line(line); else puts(line);
        }
        if (framed) box_close();
        return 0;
    }
    print_error_message(_("Uso: mailcli keys list|set AÇÃO TECLA|reset"));
    return 2;
}

#define MAILCLI_BACKUP_V1_MAGIC "MCLIBK01"
#define MAILCLI_BACKUP_MAGIC "MCLIBK02"
#define MAILCLI_BACKUP_KDF_PBKDF2_SHA256 1U
#define MAILCLI_BACKUP_KDF_ITERATIONS 600000U
#define MAILCLI_BACKUP_LIMIT (4U * 1024U * 1024U)

static void backup_store_u32(unsigned char output[4], uint32_t value)
{
    output[0] = (unsigned char)(value >> 24);
    output[1] = (unsigned char)(value >> 16);
    output[2] = (unsigned char)(value >> 8);
    output[3] = (unsigned char)value;
}

static uint32_t backup_load_u32(const unsigned char input[4])
{
    return ((uint32_t)input[0] << 24) | ((uint32_t)input[1] << 16) |
        ((uint32_t)input[2] << 8) | (uint32_t)input[3];
}

static size_t backup_v2_aad(unsigned char output[45], uint8_t kdf_id,
                            uint32_t iterations, const unsigned char salt[16],
                            const unsigned char nonce[12], uint32_t cipher_length)
{
    memcpy(output, MAILCLI_BACKUP_MAGIC, 8);
    output[8] = kdf_id;
    backup_store_u32(output + 9, iterations);
    memcpy(output + 13, salt, 16);
    memcpy(output + 29, nonce, 12);
    backup_store_u32(output + 41, cipher_length);
    return 45;
}

static void wipe_json_credentials(struct json_object *root)
{
    struct json_object *accounts = NULL;
    if (!json_object_object_get_ex(root, "accounts", &accounts) ||
        !json_object_is_type(accounts, json_type_array)) return;
    size_t count = json_object_array_length(accounts);
    for (size_t i = 0; i < count; ++i) {
        struct json_object *account = json_object_array_get_idx(accounts, i), *credentials = NULL;
        if (account == NULL || !json_object_object_get_ex(account, "credentials", &credentials) ||
            !json_object_is_type(credentials, json_type_object)) continue;
        json_object_object_foreach(credentials, key, value) {
            (void)key;
            if (json_object_is_type(value, json_type_string)) {
                const char *text = json_object_get_string(value);
                if (text != NULL) OPENSSL_cleanse((char *)text, strlen(text));
            }
        }
    }
}

static void backup_put_string(struct json_object *object, const char *key, const char *value)
{
    json_object_object_add(object, key, json_object_new_string(value ? value : ""));
}

static int backup_write_file(const char *path, const unsigned char *salt,
                             const unsigned char *nonce, const unsigned char *tag,
                             const unsigned char *cipher, size_t length,
                             uint8_t kdf_id, uint32_t iterations)
{
    if (length > UINT32_MAX) return -1;
    int descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
        S_IRUSR | S_IWUSR);
    if (descriptor < 0) return -1;
    FILE *file = fdopen(descriptor, "wb");
    if (file == NULL) { (void)close(descriptor); (void)unlink(path); return -1; }
    unsigned char length_bytes[4] = {
        (unsigned char)(length >> 24), (unsigned char)(length >> 16),
        (unsigned char)(length >> 8), (unsigned char)length
    };
    unsigned char kdf_bytes[4];
    backup_store_u32(kdf_bytes, iterations);
    int ok = fwrite(MAILCLI_BACKUP_MAGIC, 1, 8, file) == 8 &&
        fwrite(&kdf_id, 1, 1, file) == 1 &&
        fwrite(kdf_bytes, 1, sizeof(kdf_bytes), file) == sizeof(kdf_bytes) &&
        fwrite(salt, 1, 16, file) == 16 && fwrite(nonce, 1, 12, file) == 12 &&
        fwrite(length_bytes, 1, 4, file) == 4 && fwrite(tag, 1, 16, file) == 16 &&
        fwrite(cipher, 1, length, file) == length;
    if (fclose(file) != 0) ok = 0;
    if (!ok) (void)unlink(path);
    return ok ? 0 : -1;
}

static int cli_config_export(const char *path)
{
    const char *credential_kinds[] = {"password", "refresh", "client-secret", "login-mode", "client-secret-configured"};
    char passphrase[1024] = {0}, emails[MAILCLI_ACCOUNT_LIMIT][256] = {{0}};
    size_t account_count = 0;
    sqlite3 *db = NULL;
    struct json_object *root = json_object_new_object();
    struct json_object *accounts = json_object_new_array();
    unsigned char salt[16], nonce[12], key[32], aad[45];
    unsigned char *cipher = NULL, *plain = NULL;
    const char *serialized = NULL;
    size_t serialized_length = 0;
    size_t allocation_size = 0;
    int result = 1;
    if (root == NULL || accounts == NULL || open_feature_db(&db) != 0) goto export_done;
    if (storage_accounts_load(db, emails, MAILCLI_ACCOUNT_LIMIT, &account_count) != 0) goto export_done;
    for (size_t i = 0; i < account_count; ++i) {
        Account account;
        char email[256], imap[256], smtp[256], ca_file[512], client_id[513];
        if (storage_account_get(db, emails[i], &account, email, sizeof(email), imap, sizeof(imap),
                smtp, sizeof(smtp), ca_file, sizeof(ca_file), client_id, sizeof(client_id)) != 0) goto export_done;
        struct json_object *item = json_object_new_object();
        struct json_object *credentials = json_object_new_object();
        if (item == NULL || credentials == NULL) { if (item) json_object_put(item); if (credentials) json_object_put(credentials); goto export_done; }
        backup_put_string(item, "email", email);
        backup_put_string(item, "imap_host", imap);
        backup_put_string(item, "smtp_host", smtp);
        backup_put_string(item, "tls_ca_file", ca_file);
        backup_put_string(item, "oauth_client_id", client_id);
        json_object_object_add(item, "imap_port", json_object_new_int(account.imap_port));
        json_object_object_add(item, "smtp_port", json_object_new_int(account.smtp_port));
        json_object_object_add(item, "provider", json_object_new_int(account.provider));
        json_object_object_add(item, "imap_security", json_object_new_int(account.imap_security));
        json_object_object_add(item, "smtp_security", json_object_new_int(account.smtp_security));
        for (size_t j = 0; j < sizeof(credential_kinds) / sizeof(credential_kinds[0]); ++j) {
            char value[8192] = {0};
            if (oauth_credential_export(email, credential_kinds[j], value, sizeof(value)) == 0)
                backup_put_string(credentials, credential_kinds[j], value);
            OPENSSL_cleanse(value, sizeof(value));
        }
        json_object_object_add(item, "credentials", credentials);
        json_object_array_add(accounts, item);
    }
    json_object_object_add(root, "format", json_object_new_string("mailcli-config-v1"));
    json_object_object_add(root, "accounts", accounts);
    accounts = NULL;
    if (read_secret(_("Backup passphrase (at least 12 characters): "), passphrase, sizeof(passphrase)) != 0 ||
        strlen(passphrase) < 12) {
        print_error_message(_("A senha do backup deve ter pelo menos 12 caracteres."));
        goto export_done;
    }
    serialized = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    if (serialized == NULL) goto export_done;
    serialized_length = strlen(serialized);
    size_t plain_length = serialized_length;
    if (plain_length > MAILCLI_BACKUP_LIMIT || RAND_bytes(salt, sizeof(salt)) != 1 ||
        RAND_bytes(nonce, sizeof(nonce)) != 1 ||
        PKCS5_PBKDF2_HMAC(passphrase, (int)strlen(passphrase), salt, sizeof(salt),
            (int)MAILCLI_BACKUP_KDF_ITERATIONS,
            EVP_sha256(), sizeof(key), key) != 1) goto export_done;
    cipher = malloc(plain_length + 16);
    plain = malloc(plain_length + 16);
    if (cipher == NULL || plain == NULL) goto export_done;
    allocation_size = plain_length + 16;
    memcpy(plain, serialized, plain_length);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_length = 0, final_length = 0;
    unsigned char tag[16];
    uint32_t cipher_length = (uint32_t)plain_length;
    size_t aad_length = backup_v2_aad(aad, MAILCLI_BACKUP_KDF_PBKDF2_SHA256,
        MAILCLI_BACKUP_KDF_ITERATIONS, salt, nonce, cipher_length);
    int encrypted = ctx != NULL && EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce) == 1 &&
        EVP_EncryptUpdate(ctx, NULL, &out_length, aad, (int)aad_length) == 1 &&
        EVP_EncryptUpdate(ctx, cipher, &out_length, plain, (int)plain_length) == 1;
    if (encrypted) encrypted = EVP_EncryptFinal_ex(ctx, cipher + out_length, &final_length) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) == 1;
    if (ctx != NULL) EVP_CIPHER_CTX_free(ctx);
    if (!encrypted || backup_write_file(path, salt, nonce, tag, cipher,
            (size_t)(out_length + final_length), MAILCLI_BACKUP_KDF_PBKDF2_SHA256,
            MAILCLI_BACKUP_KDF_ITERATIONS) != 0) {
        print_error_message(_("Não foi possível gravar o backup criptografado."));
        goto export_done;
    }
    print_notice(_("SUCESSO"), _("Backup criptografado exportado."));
    result = 0;
export_done:
    if (db) sqlite3_close(db);
    if (serialized != NULL) OPENSSL_cleanse((char *)serialized, serialized_length);
    if (root) { wipe_json_credentials(root); json_object_put(root); }
    if (accounts) json_object_put(accounts);
    if (cipher) { OPENSSL_cleanse(cipher, allocation_size); free(cipher); }
    if (plain) { OPENSSL_cleanse(plain, allocation_size); free(plain); }
    OPENSSL_cleanse(passphrase, sizeof(passphrase));
    OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(aad, sizeof(aad));
    OPENSSL_cleanse(salt, sizeof(salt)); OPENSSL_cleanse(nonce, sizeof(nonce));
    return result;
}

static int cli_config_import(const char *path)
{
    char passphrase[1024] = {0};
    unsigned char salt[16], nonce[12], tag[16], key[32], aad[45];
    unsigned char magic[8], length_bytes[4], kdf_bytes[4], kdf_id = 0;
    uint32_t iterations = 310000U;
    int backup_v2 = 0;
    unsigned char *cipher = NULL, *plain = NULL;
    size_t allocation_size = 0;
    FILE *file = fopen(path, "rb");
    struct json_object *root = NULL, *accounts = NULL;
    sqlite3 *db = NULL;
    int result = 1;
    if (file == NULL) { print_error_message(_("Não foi possível abrir o arquivo de backup.")); goto import_done; }
    if (fread(magic, 1, 8, file) != 8) {
        print_error_message(_("Arquivo de backup inválido.")); goto import_done;
    }
    if (memcmp(magic, MAILCLI_BACKUP_V1_MAGIC, 8) == 0) {
        if (fread(salt, 1, sizeof(salt), file) != sizeof(salt) ||
            fread(nonce, 1, sizeof(nonce), file) != sizeof(nonce) ||
            fread(tag, 1, sizeof(tag), file) != sizeof(tag) ||
            fread(length_bytes, 1, sizeof(length_bytes), file) != sizeof(length_bytes)) {
            print_error_message(_("Arquivo de backup inválido.")); goto import_done;
        }
    } else if (memcmp(magic, MAILCLI_BACKUP_MAGIC, 8) == 0) {
        backup_v2 = 1;
        if (fread(&kdf_id, 1, 1, file) != 1 ||
            fread(kdf_bytes, 1, sizeof(kdf_bytes), file) != sizeof(kdf_bytes) ||
            fread(salt, 1, sizeof(salt), file) != sizeof(salt) ||
            fread(nonce, 1, sizeof(nonce), file) != sizeof(nonce) ||
            fread(length_bytes, 1, sizeof(length_bytes), file) != sizeof(length_bytes) ||
            fread(tag, 1, sizeof(tag), file) != sizeof(tag)) {
            print_error_message(_("Arquivo de backup inválido.")); goto import_done;
        }
        iterations = backup_load_u32(kdf_bytes);
        if (kdf_id != MAILCLI_BACKUP_KDF_PBKDF2_SHA256 ||
            iterations < 100000U || iterations > 2000000U) {
            print_error_message(_("Arquivo de backup inválido.")); goto import_done;
        }
    } else {
        print_error_message(_("Arquivo de backup inválido.")); goto import_done;
    }
    size_t cipher_length = backup_load_u32(length_bytes);
    if (cipher_length == 0 || cipher_length > MAILCLI_BACKUP_LIMIT) {
        print_error_message(_("Arquivo de backup excede o tamanho permitido.")); goto import_done;
    }
    cipher = malloc(cipher_length + 16); plain = malloc(cipher_length + 16);
    if (cipher == NULL || plain == NULL || fread(cipher, 1, cipher_length, file) != cipher_length || fgetc(file) != EOF) {
        print_error_message(_("Não foi possível ler o arquivo de backup.")); goto import_done;
    }
    allocation_size = cipher_length + 16;
    if (read_secret(_("Backup passphrase: "), passphrase, sizeof(passphrase)) != 0 ||
        PKCS5_PBKDF2_HMAC(passphrase, (int)strlen(passphrase), salt, sizeof(salt), (int)iterations,
            EVP_sha256(), sizeof(key), key) != 1) goto import_done;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_length = 0, final_length = 0;
    size_t aad_length = backup_v2
        ? backup_v2_aad(aad, kdf_id, iterations, salt, nonce, (uint32_t)cipher_length) : 8U;
    const unsigned char *aad_data = backup_v2 ? aad : magic;
    int decrypted = ctx != NULL && EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), NULL) == 1 &&
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, nonce) == 1 &&
        EVP_DecryptUpdate(ctx, NULL, &out_length, aad_data, (int)aad_length) == 1 &&
        EVP_DecryptUpdate(ctx, plain, &out_length, cipher, (int)cipher_length) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, sizeof(tag), tag) == 1;
    if (decrypted) decrypted = EVP_DecryptFinal_ex(ctx, plain + out_length, &final_length) == 1;
    if (ctx != NULL) EVP_CIPHER_CTX_free(ctx);
    if (!decrypted) { print_error_message(_("Senha incorreta ou backup adulterado.")); goto import_done; }
    plain[out_length + final_length] = '\0';
    root = json_tokener_parse((const char *)plain);
    struct json_object *format = NULL;
    if (root == NULL || !json_object_object_get_ex(root, "format", &format) ||
        !json_object_is_type(format, json_type_string) ||
        strcmp(json_object_get_string(format), "mailcli-config-v1") != 0 ||
        !json_object_object_get_ex(root, "accounts", &accounts) ||
        !json_object_is_type(accounts, json_type_array)) {
        print_error_message(_("Conteúdo do backup inválido.")); goto import_done;
    }
    if (open_feature_db(&db) != 0 || sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) goto import_done;
    size_t imported = 0, count = json_object_array_length(accounts);
    int ok = 1;
    for (size_t i = 0; i < count && ok; ++i) {
        struct json_object *item = json_object_array_get_idx(accounts, i), *field = NULL, *credentials = NULL;
        if (item == NULL) { ok = 0; break; }
        const char *email, *imap, *smtp, *ca_file, *client_id;
        if (!json_object_object_get_ex(item, "email", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        email = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "imap_host", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        imap = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "smtp_host", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        smtp = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "tls_ca_file", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        ca_file = json_object_get_string(field);
        if (!json_object_object_get_ex(item, "oauth_client_id", &field) || !json_object_is_type(field, json_type_string)) { ok = 0; break; }
        client_id = json_object_get_string(field);
        char existing_email[256], existing_imap[256], existing_smtp[256], existing_ca[512], existing_id[513];
        Account existing;
        if (storage_account_get(db, email, &existing, existing_email, sizeof(existing_email),
                existing_imap, sizeof(existing_imap), existing_smtp, sizeof(existing_smtp),
                existing_ca, sizeof(existing_ca), existing_id, sizeof(existing_id)) == 0) {
            print_error_message(_("O backup contém uma conta que já está cadastrada.")); ok = 0; break;
        }
        const char *integer_keys[] = {"imap_port", "smtp_port", "provider", "imap_security", "smtp_security"};
        int numbers[5];
        for (int j = 0; j < 5; ++j) {
            if (!json_object_object_get_ex(item, integer_keys[j], &field) || !json_object_is_type(field, json_type_int)) { ok = 0; break; }
            numbers[j] = json_object_get_int(field);
        }
        if (!ok) break;
        if (numbers[2] < MAIL_PROVIDER_CUSTOM || numbers[2] > MAIL_PROVIDER_ZOHO ||
            (numbers[3] != MAIL_SECURITY_IMPLICIT_TLS && numbers[3] != MAIL_SECURITY_STARTTLS) ||
            (numbers[4] != MAIL_SECURITY_IMPLICIT_TLS && numbers[4] != MAIL_SECURITY_STARTTLS)) { ok = 0; break; }
        Account account = {email, email, imap, numbers[0], smtp, numbers[1],
            (MailProvider)numbers[2], (MailSecurity)numbers[3], (MailSecurity)numbers[4], ca_file, client_id};
        if (storage_account_add(db, &account) != 0) { ok = 0; break; }
        imported++;
        if (json_object_object_get_ex(item, "credentials", &credentials) && json_object_is_type(credentials, json_type_object)) {
            json_object_object_foreach(credentials, kind, secret) {
                if (!json_object_is_type(secret, json_type_string) ||
                    oauth_credential_import(email, kind, json_object_get_string(secret)) != 0) { ok = 0; break; }
            }
        }
    }
    if (ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
        char notice[128];
        (void)snprintf(notice, sizeof(notice), _("%zu conta(s) importada(s)."), imported);
        print_notice(_("SUCESSO"), notice);
        result = 0;
    } else {
        for (size_t i = 0; i < imported; ++i) {
            struct json_object *item = json_object_array_get_idx(accounts, i), *field = NULL;
            if (item && json_object_object_get_ex(item, "email", &field)) oauth_forget(json_object_get_string(field));
        }
        (void)sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        print_error_message(_("A importação falhou; nenhuma conta foi adicionada."));
    }
import_done:
    if (file) fclose(file);
    if (db) sqlite3_close(db);
    if (root) { wipe_json_credentials(root); json_object_put(root); }
    if (cipher) { OPENSSL_cleanse(cipher, allocation_size); free(cipher); }
    if (plain) { OPENSSL_cleanse(plain, allocation_size); free(plain); }
    OPENSSL_cleanse(passphrase, sizeof(passphrase)); OPENSSL_cleanse(key, sizeof(key));
    OPENSSL_cleanse(aad, sizeof(aad));
    OPENSSL_cleanse(salt, sizeof(salt)); OPENSSL_cleanse(nonce, sizeof(nonce)); OPENSSL_cleanse(tag, sizeof(tag));
    return result;
}

static int cli_config_command(int argc, char **argv)
{
    if (argc != 4 || (strcmp(argv[2], "export") != 0 && strcmp(argv[2], "import") != 0)) {
        print_error_message(_("Uso: mailcli config export|import ARQUIVO"));
        return 2;
    }
    return strcmp(argv[2], "export") == 0 ? cli_config_export(argv[3]) : cli_config_import(argv[3]);
}

int cli_config_backup_run(const char *operation, const char *path)
{
    if (operation == NULL || path == NULL) return 2;
    if (strcmp(operation, "export") == 0) return cli_config_export(path);
    if (strcmp(operation, "import") == 0) return cli_config_import(path);
    return 2;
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
    int confirmed = 0;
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
        else if (strcmp(argv[i], "--yes") == 0) confirmed = 1;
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
    char *send_argv[13] = {(char *)"mailcli", (char *)"send", argv[2],
        (char *)"--to", (char *)to, (char *)"--subject", subject,
        (char *)"--body", body, (char *)"--in-reply-to", reply_id, NULL};
    int send_argc = forward ? 9 : 11;
    if (forward) { send_argv[9] = NULL; send_argc = 9; }
    if (confirmed) { send_argv[send_argc++] = (char *)"--yes"; send_argv[send_argc] = NULL; }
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
    } else if (strcmp(argv[3], "send") == 0 &&
               (argc == 4 || (argc == 5 && strcmp(argv[4], "--yes") == 0))) {
        if (storage_draft_load(db, argv[2], recipient, sizeof(recipient), subject, sizeof(subject),
                body, sizeof(body), reply_id, sizeof(reply_id), attachment, sizeof(attachment)) == 0) {
            char *send_argv[15] = {(char *)"mailcli", (char *)"send", argv[2],
                (char *)"--to", recipient, (char *)"--subject", subject,
                (char *)"--body", body, (char *)"--in-reply-to", reply_id, NULL};
            int send_argc = 11;
            if (attachment[0]) {
                send_argv[11] = (char *)"--attachment";
                send_argv[12] = attachment;
                send_argv[13] = NULL;
                send_argc = 13;
            }
            if (argc == 5) { send_argv[send_argc++] = (char *)"--yes"; send_argv[send_argc] = NULL; }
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

static int cli_filter_command(int argc, char **argv)
{
    const char *path = storage_default_path();
    sqlite3 *db = NULL;
    if (argc < 4) {
        print_error_message(_("Uso: mailcli filter save|list|delete EMAIL [NOME] [opções]"));
        return 2;
    }
    (void)umask(0077);
    if (path == NULL || storage_open(&db, path) != 0) return 1;
    int result = 2;
    if (strcmp(argv[2], "list") == 0 && argc == 4) {
        char names[128][256] = {{0}};
        size_t count = 0;
        if (storage_feature_list(db, argv[3], "filter", names, 128, &count) == 0) {
            int framed = unicode_ui_enabled();
            if (framed) box_open(_("FILTROS SALVOS"));
            if (count == 0) {
                if (framed) box_line(_("Nenhum filtro salvo."));
                else puts(_("Nenhum filtro salvo."));
            }
            for (size_t i = 0; i < count; ++i) {
                if (framed) box_line(names[i]);
                else puts(names[i]);
            }
            if (framed) box_close();
            result = 0;
        }
    } else if (strcmp(argv[2], "delete") == 0 && argc == 5) {
        result = storage_feature_delete(db, argv[3], "filter", argv[4]) == 0 ? 0 : 1;
        if (result == 0) print_notice(_("SUCESSO"), _("Filtro removido."));
        else print_error_message(_("Filtro salvo não encontrado."));
    } else if (strcmp(argv[2], "save") == 0 && argc >= 5) {
        const char *from = "", *subject = "", *after = "", *before = "";
        for (int i = 5; i < argc; ++i) {
            if (strcmp(argv[i], "--from") == 0 && i + 1 < argc) from = argv[++i];
            else if (strcmp(argv[i], "--subject") == 0 && i + 1 < argc) subject = argv[++i];
            else if (strcmp(argv[i], "--after") == 0 && i + 1 < argc) after = argv[++i];
            else if (strcmp(argv[i], "--before") == 0 && i + 1 < argc) before = argv[++i];
            else { print_error_message(_("Opções inválidas para filter save.")); goto filter_done; }
        }
        if (!from[0] && !subject[0] && !after[0] && !before[0]) {
            print_error_message(_("Informe pelo menos um critério para salvar o filtro."));
            goto filter_done;
        }
        result = storage_feature_save(db, argv[3], "filter", argv[4], from, subject, after, before) == 0 ? 0 : 1;
        if (result == 0) print_notice(_("SUCESSO"), _("Filtro salvo."));
    }
filter_done:
    sqlite3_close(db);
    return result;
}

static int open_feature_db(sqlite3 **db)
{
    const char *path = storage_default_path();
    (void)umask(0077);
    return path != NULL && storage_open(db, path) == 0 ? 0 : -1;
}

static int cli_signature_command(int argc, char **argv)
{
    if (argc < 4 || argc > 5) {
        print_error_message(_("Uso: mailcli signature EMAIL show|set TEXTO|clear"));
        return 2;
    }
    sqlite3 *db = NULL;
    if (open_feature_db(&db) != 0) return 1;
    int result = 2;
    if (strcmp(argv[3], "show") == 0 && argc == 4) {
        char signature[4096], empty2[2], empty3[2], empty4[2];
        result = storage_feature_load(db, argv[2], "signature", "default", signature, sizeof(signature),
            empty2, sizeof(empty2), empty3, sizeof(empty3), empty4, sizeof(empty4));
        if (result == 0) puts(signature);
        else print_error_message(_("Nenhuma assinatura configurada."));
    } else if (strcmp(argv[3], "set") == 0 && argc == 5) {
        result = storage_feature_save(db, argv[2], "signature", "default", argv[4], "", "", "");
        if (result == 0) print_notice(_("SUCESSO"), _("Assinatura salva."));
    } else if (strcmp(argv[3], "clear") == 0 && argc == 4) {
        result = storage_feature_delete(db, argv[2], "signature", "default");
        if (result == 0) print_notice(_("SUCESSO"), _("Assinatura removida."));
    }
    sqlite3_close(db);
    return result == 0 ? 0 : result == 2 ? 2 : 1;
}

static int cli_template_command(int argc, char **argv)
{
    if (argc < 4) {
        print_error_message(_("Uso: mailcli template EMAIL list|save|show|delete [NOME] [opções]"));
        return 2;
    }
    sqlite3 *db = NULL;
    if (open_feature_db(&db) != 0) return 1;
    int result = 2;
    if (strcmp(argv[3], "list") == 0 && argc == 4) {
        char names[128][256] = {{0}};
        size_t count = 0;
        result = storage_feature_list(db, argv[2], "template", names, 128, &count);
        if (result == 0) {
            int framed = unicode_ui_enabled();
            if (framed) box_open(_("MODELOS"));
            for (size_t i = 0; i < count; ++i) {
                if (framed) box_line(names[i]);
                else puts(names[i]);
            }
            if (count == 0) {
                if (framed) box_line(_("Nenhum modelo salvo."));
                else puts(_("Nenhum modelo salvo."));
            }
            if (framed) box_close();
        }
    } else if (argc >= 5 && strcmp(argv[3], "save") == 0) {
        const char *subject = "", *body = NULL;
        for (int i = 5; i < argc; ++i) {
            if (strcmp(argv[i], "--subject") == 0 && i + 1 < argc) subject = argv[++i];
            else if (strcmp(argv[i], "--body") == 0 && i + 1 < argc) body = argv[++i];
            else { print_error_message(_("Opções inválidas para template save.")); goto template_done; }
        }
        if (body == NULL) { print_error_message(_("Informe o corpo do modelo com --body.")); goto template_done; }
        result = storage_feature_save(db, argv[2], "template", argv[4], subject, body, "", "");
        if (result == 0) print_notice(_("SUCESSO"), _("Modelo salvo."));
    } else if (argc == 5 && strcmp(argv[3], "show") == 0) {
        char subject[513], body[8193], empty3[2], empty4[2];
        result = storage_feature_load(db, argv[2], "template", argv[4], subject, sizeof(subject),
            body, sizeof(body), empty3, sizeof(empty3), empty4, sizeof(empty4));
        if (result == 0) {
            printf("%s: %s\n\n", _("Assunto"), subject);
            puts(body);
        } else print_error_message(_("Modelo salvo não encontrado."));
    } else if (argc == 5 && strcmp(argv[3], "delete") == 0) {
        result = storage_feature_delete(db, argv[2], "template", argv[4]);
        if (result == 0) print_notice(_("SUCESSO"), _("Modelo removido."));
        else print_error_message(_("Modelo salvo não encontrado."));
    }
template_done:
    sqlite3_close(db);
    return result == 0 ? 0 : result == 2 ? 2 : 1;
}

static int cli_snooze_command(int argc, char **argv)
{
    const char *path = storage_default_path();
    sqlite3 *db = NULL;
    if (argc == 4 && strcmp(argv[3], "--list") == 0) {
        (void)umask(0077);
        if (path == NULL || storage_open(&db, path) != 0) return 1;
        char names[MAILCLI_INBOX_LIMIT][256] = {{0}};
        size_t count = 0;
        int result = storage_feature_list(db, argv[2], "snooze", names,
            MAILCLI_INBOX_LIMIT, &count);
        if (result == 0) {
            int framed = unicode_ui_enabled();
            if (framed) box_open(_("ADIADAS"));
            if (count == 0) {
                if (framed) box_line(_("Nenhuma mensagem adiada."));
                else puts(_("Nenhuma mensagem adiada."));
            }
            for (size_t i = 0; i < count; ++i) {
                char wake_at[32], mailbox[256], uid[32], value4[8], line[384];
                if (storage_feature_load(db, argv[2], "snooze", names[i], wake_at, sizeof(wake_at),
                        mailbox, sizeof(mailbox), uid, sizeof(uid), value4, sizeof(value4)) != 0) continue;
                if (framed) {
                    (void)snprintf(line, sizeof(line), "%s · UID %s · %s", mailbox, uid, wake_at);
                    box_line(line);
                } else printf("%s · UID %s · %s\n", mailbox, uid, wake_at);
            }
            if (framed) box_close();
        }
        sqlite3_close(db);
        return result;
    }
    if (argc >= 5 && strcmp(argv[3], "--unsnooze") == 0) {
        unsigned long uid;
        const char *mailbox = argc > 5 && strcmp(argv[5], "--folder") == 0 && argc > 6 ? argv[6] : "INBOX";
        char name[320];
        if (parse_uid(argv[4], &uid) != 0 || (argc > 5 && strcmp(argv[5], "--folder") != 0) || argc > 7) return 2;
        (void)snprintf(name, sizeof(name), "%s:%lu", mailbox, uid);
        (void)umask(0077);
        if (path == NULL || storage_open(&db, path) != 0) return 1;
        int result = storage_feature_delete(db, argv[2], "snooze", name);
        sqlite3_close(db);
        if (result == 0) print_notice(_("SUCESSO"), _("Adiamento removido."));
        else print_error_message(_("Mensagem adiada não encontrada."));
        return result == 0 ? 0 : 1;
    }
    if (argc < 5 || argc > 7) {
        print_error_message(_("Uso: mailcli snooze EMAIL UID AAAA-MM-DD[THH:MM] [--folder PASTA]"));
        return 2;
    }
    unsigned long uid;
    if (parse_uid(argv[3], &uid) != 0) return 2;
    const char *mailbox = "INBOX";
    if (argc > 5) {
        if (argc != 7 || strcmp(argv[5], "--folder") != 0) return 2;
        mailbox = argv[6];
    }
    time_t wake = parse_local_time(argv[4]);
    if (wake == (time_t)-1 || wake <= time(NULL)) {
        print_error_message(_("Informe uma data futura válida."));
        return 2;
    }
    char name[320], wake_text[32], uid_text[32];
    (void)snprintf(name, sizeof(name), "%s:%lu", mailbox, uid);
    (void)snprintf(wake_text, sizeof(wake_text), "%lld", (long long)wake);
    (void)snprintf(uid_text, sizeof(uid_text), "%lu", uid);
    (void)umask(0077);
    if (path == NULL || storage_open(&db, path) != 0) return 1;
    int result = storage_feature_save(db, argv[2], "snooze", name, wake_text, mailbox, uid_text, "");
    sqlite3_close(db);
    if (result == 0) print_notice(_("SUCESSO"), _("Mensagem adiada."));
    else print_error_message(_("Não foi possível adiar a mensagem."));
    return result == 0 ? 0 : 1;
}

static int confirm_cli(const char *prompt)
{
    char answer[16];
    if (!isatty(STDIN_FILENO)) return 0;
    fprintf(stderr, _("%s [y/N] "), prompt);
    (void)fflush(stderr);
    if (fgets(answer, sizeof(answer), stdin) == NULL) return 0;
    return answer[0] == 'y' || answer[0] == 'Y' || answer[0] == 's' || answer[0] == 'S';
}

static int cli_batch_command(int argc, char **argv)
{
    if (argc < 4) {
        print_error_message(_("Uso: mailcli batch EMAIL ACTION [--all|--unread|--starred|--category CATEGORIA] [--folder PASTA] [--yes]"));
        return 2;
    }
    MailMessageAction action;
    if (strcasecmp(argv[3], "read") == 0 || strcasecmp(argv[3], "ler") == 0) action = MAIL_ACTION_MARK_READ;
    else if (strcasecmp(argv[3], "unread") == 0 || strcasecmp(argv[3], "nao-lida") == 0) action = MAIL_ACTION_MARK_UNREAD;
    else if (strcasecmp(argv[3], "star") == 0 || strcasecmp(argv[3], "sinalizar") == 0) action = MAIL_ACTION_STAR;
    else if (strcasecmp(argv[3], "unstar") == 0 || strcasecmp(argv[3], "dessinalizar") == 0) action = MAIL_ACTION_UNSTAR;
    else if (strcasecmp(argv[3], "delete") == 0 || strcasecmp(argv[3], "excluir") == 0) action = MAIL_ACTION_DELETE;
    else if (strcasecmp(argv[3], "archive") == 0 || strcasecmp(argv[3], "arquivar") == 0) action = MAIL_ACTION_ARCHIVE;
    else { print_error_message(_("Ação desconhecida.")); return 2; }
    MessageFilter filter = {MAIL_CATEGORY_UNKNOWN, 0, 0, NULL, NULL, NULL, NULL, NULL};
    const char *mailbox = "INBOX";
    int all = 0, yes = 0;
    for (int i = 4; i < argc; ++i) {
        if (strcmp(argv[i], "--all") == 0) all = 1;
        else if (strcmp(argv[i], "--unread") == 0) filter.unread = 1;
        else if (strcmp(argv[i], "--starred") == 0) filter.starred = 1;
        else if (strcmp(argv[i], "--category") == 0 && i + 1 < argc) {
            if (parse_category(argv[++i], &filter.category) != 0) return 2;
        } else if (strcmp(argv[i], "--folder") == 0 && i + 1 < argc) mailbox = argv[++i];
        else if (strcmp(argv[i], "--yes") == 0) yes = 1;
        else return 2;
    }
    if (!all && !filter.unread && !filter.starred && filter.category == MAIL_CATEGORY_UNKNOWN) {
        print_error_message(_("Escolha --all ou pelo menos um filtro antes de executar ações em lote."));
        return 2;
    }
    if ((action == MAIL_ACTION_DELETE || action == MAIL_ACTION_ARCHIVE) && !yes &&
        !confirm_cli(_("Aplicar esta ação em lote?"))) {
        print_notice(_("CANCELADO"), _("Nenhuma mensagem foi alterada."));
        return 0;
    }
    CliSession session;
    MailMessage *messages = calloc(MAILCLI_INBOX_LIMIT, sizeof(*messages));
    if (messages == NULL) return 1;
    size_t count = 0;
    unsigned long uidvalidity = 0;
    if (cli_session_open(argv[2], &session, 1) != 0) {
        cli_session_close(&session); free(messages); return 1;
    }
    int fetched = fetch_mailbox(&session, mailbox, NULL, messages, MAILCLI_INBOX_LIMIT, &count, &uidvalidity);
    size_t changed = 0, retained = 0;
    char error[256] = {0};
    if (fetched == 0) {
        for (size_t i = 0; i < count; ++i) {
            int match = all || message_matches_filters(&messages[i], &filter);
            if (match && mail_application_apply_action(&session.account,
                    session.imap_user, session.secret, session.oauth2, mailbox,
                    messages[i].uid, action, error, sizeof(error)) == 0) {
                changed++;
                if (action == MAIL_ACTION_MARK_READ) messages[i].is_read = 1;
                else if (action == MAIL_ACTION_MARK_UNREAD) messages[i].is_read = 0;
                else if (action == MAIL_ACTION_STAR) messages[i].is_starred = 1;
                else if (action == MAIL_ACTION_UNSTAR) messages[i].is_starred = 0;
                else continue;
            }
            if (retained != i) messages[retained] = messages[i];
            retained++;
        }
        if (uidvalidity != 0)
            (void)storage_messages_save_recent_mailbox(session.db, session.email,
                mailbox, uidvalidity, messages, retained);
    }
    if (fetched == 0) {
        char summary[128];
        (void)snprintf(summary, sizeof(summary), _("%zu mensagem(ns) alterada(s)."), changed);
        print_notice(_("RESULTADO"), summary);
    }
    cli_session_close(&session);
    free(messages);
    return fetched == 0 ? 0 : 1;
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
            "--local-search, --from, --subject, --after e --before.",
            "--filter NOME aplica um filtro salvo.",
            "--format csv|json exporta os resultados; o padrão é texto.",
            "--offline usa a última cópia local da pasta."
        };
        print_text_lines("USO DO INBOX", lines, sizeof(lines) / sizeof(lines[0]));
    }
    else if (strcmp(command, "search") == 0)
        print_notice("USO", _("Uso: mailcli search EMAIL TERMO [--folder PASTA] [--limit 1..300]"));
    else if (strcmp(command, "read") == 0)
        print_notice("USO", _("Uso: mailcli read EMAIL UID [--folder PASTA]"));
    else if (strcmp(command, "send") == 0)
        print_notice("USO", _("Usage: mailcli send EMAIL --to ADDRESS --subject SUBJECT (--body TEXT | --body-file FILE) [--attachment FILE] [--in-reply-to ID] [--template NAME] [--at DATETIME] [--no-signature] [--yes]"));
    else if (strcmp(command, "reply") == 0)
        print_notice("USO", _("Usage: mailcli reply EMAIL UID --body TEXT [--folder MAILBOX] [--yes]"));
    else if (strcmp(command, "forward") == 0)
        print_notice("USO", _("Usage: mailcli forward EMAIL UID RECIPIENT --body TEXT [--folder MAILBOX] [--yes]"));
    else if (strcmp(command, "act") == 0)
        print_notice("USO", _("Uso: mailcli act EMAIL UID ler|nao-lida|sinalizar|dessinalizar|excluir|arquivar [--folder PASTA]"));
    else if (strcmp(command, "attachments") == 0)
        print_notice("USO", _("Uso: mailcli attachments EMAIL UID [--folder PASTA] [--output PASTA_EXISTENTE]"));
    else if (strcmp(command, "export") == 0)
        print_notice("USO", _("Usage: mailcli export EMAIL UID [--folder MAILBOX] [--output EXISTING_DIRECTORY]"));
    else if (strcmp(command, "sent-folder") == 0)
        puts("Usage: mailcli sent-folder EMAIL show|clear|set MAILBOX");
    else if (strcmp(command, "folders") == 0)
        print_notice("USO", _("Uso: mailcli folders EMAIL"));
    else if (strcmp(command, "contacts") == 0)
        print_notice("USO", _("Uso: mailcli contacts EMAIL"));
    else if (strcmp(command, "draft") == 0)
        print_notice("USO", _("Uso: mailcli draft EMAIL show|send|clear|save PARA ASSUNTO TEXTO [ANEXO]"));
    else if (strcmp(command, "filter") == 0)
        print_notice("USO", _("Uso: mailcli filter save|list|delete EMAIL [NOME] [--from REMETENTE] [--subject ASSUNTO] [--after DATA] [--before DATA]"));
    else if (strcmp(command, "snooze") == 0)
        print_notice("USO", _("Uso: mailcli snooze EMAIL UID AAAA-MM-DD[THH:MM] | --list | --unsnooze UID"));
    else if (strcmp(command, "batch") == 0)
        print_notice("USO", _("Uso: mailcli batch EMAIL ACTION [--all|--unread|--starred|--category CATEGORIA] [--folder PASTA] [--yes]"));
    else if (strcmp(command, "threads") == 0)
        print_notice("USO", _("Usage: mailcli threads EMAIL [--folder MAILBOX] [--limit COUNT]"));
    else if (strcmp(command, "watch") == 0)
        print_notice("USO", _("Usage: mailcli watch EMAIL [--interval SECONDS] [--once]"));
    else if (strcmp(command, "signature") == 0)
        print_notice("USO", _("Usage: mailcli signature EMAIL show|set TEXT|clear"));
    else if (strcmp(command, "template") == 0)
        print_notice("USO", _("Usage: mailcli template EMAIL list|save|show|delete [NAME] [--subject SUBJECT] [--body TEXT]"));
    else if (strcmp(command, "schedule") == 0)
        print_notice("USO", _("Usage: mailcli schedule EMAIL list|run|cancel [ID]"));
    else if (strcmp(command, "keys") == 0)
        print_notice("USO", _("Usage: mailcli keys list|set ACTION KEY|reset"));
    else if (strcmp(command, "config") == 0)
        print_notice("USO", _("Usage: mailcli config export|import FILE"));
    else if (strcmp(command, "login") == 0)
        print_login_help("mailcli");
    else if (strcmp(command, "accounts") == 0 || strcmp(command, "account-add") == 0 ||
             strcmp(command, "account-remove") == 0 || strcmp(command, "oauth-client") == 0)
        print_account_help("mailcli", command);
    else print_help("mailcli");
}

static int cli_dispatch(int argc, char **argv)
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
    if (argc >= 2 && strcmp(argv[1], "sent-folder") == 0) return cli_sent_folder_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "folders") == 0) return cli_folders_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "contacts") == 0) return cli_contacts_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "inbox") == 0) return argc >= 3 ? cli_inbox_command(argc, argv, 0) : 2;
    if (argc >= 2 && strcmp(argv[1], "search") == 0) return cli_inbox_command(argc, argv, 1);
    if (argc >= 2 && strcmp(argv[1], "read") == 0) return cli_read_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "act") == 0) return cli_action_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "attachments") == 0) return cli_attachments_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "export") == 0) return cli_export_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "send") == 0) return cli_send_command(argc, argv, NULL, NULL, NULL, NULL);
    if (argc >= 2 && strcmp(argv[1], "reply") == 0) return cli_reply_forward(argc, argv, 0);
    if (argc >= 2 && strcmp(argv[1], "forward") == 0) return cli_reply_forward(argc, argv, 1);
    if (argc >= 2 && strcmp(argv[1], "draft") == 0) return cli_draft_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "filter") == 0) return cli_filter_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "snooze") == 0) return cli_snooze_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "batch") == 0) return cli_batch_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "signature") == 0) return cli_signature_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "template") == 0) return cli_template_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "schedule") == 0) return cli_schedule_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "watch") == 0) return cli_watch_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "threads") == 0) return cli_threads_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "keys") == 0) return cli_keys_command(argc, argv);
    if (argc >= 2 && strcmp(argv[1], "config") == 0) return cli_config_command(argc, argv);
    fprintf(stderr, "Opção inválida. Use '%s --help'.\n", argv[0]);
    return 2;
}

int cli_run(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--json") == 0)
        return cli_json_run(argc, argv, cli_dispatch);
    int result = cli_dispatch(argc, argv);
    return result >= 0 && result <= 3 ? result : 1;
}
