#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <limits.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "network.h"
#include "oauth.h"
#include "storage.h"
#include "ui.h"

#define MAILCLI_VERSION "1.0.0"

static void print_help(const char *program)
{
    printf("MailCLI %s — seu e-mail no terminal\n\n", MAILCLI_VERSION);
    puts("COMO COMEÇAR");
    printf("  %-40s %s\n", program, "Abre esta ajuda.");
    printf("  %-40s %s\n", "mailcli --tui", "Abre a interface interativa.");
    puts("\nCONTAS");
    printf("  %-40s %s\n", "mailcli accounts", "Lista as contas cadastradas.");
    printf("  %-40s %s\n", "mailcli account-add ...", "Cadastra servidores de uma conta.");
    printf("  %-40s %s\n", "mailcli account-remove EMAIL", "Remove uma conta cadastrada.");
    printf("  %-40s %s\n", "mailcli oauth-client EMAIL IDENTIFICADOR", "Configura o aplicativo OAuth da conta.");
    printf("  %-40s %s\n", "mailcli login EMAIL", "Testa o acesso IMAP e SMTP.");
    puts("\nOPÇÕES");
    printf("  %-40s %s\n", "-h, --help", "Mostra esta ajuda.");
    printf("  %-40s %s\n", "--version", "Mostra a versão instalada.");
    puts("\nNa TUI, pressione A para cadastrar uma conta e Q para sair.");
    puts("Senhas são digitadas sem eco; tokens de renovação OAuth ficam no cofre de credenciais do sistema.");
}

static void print_login_help(const char *program)
{
    printf("Uso: %s login EMAIL [--oauth2]\n\n", program);
    puts("Testa autenticação IMAP e SMTP de uma conta cadastrada.");
    puts("Sem --oauth2, solicita senha ou senha específica do aplicativo.");
    puts("Com --oauth2, inicia a autorização; pode pedir o segredo do aplicativo sem exibi-lo ou gravá-lo em arquivo.");
    puts("Configure antes o identificador do aplicativo com 'mailcli oauth-client EMAIL IDENTIFICADOR'.");
    puts("OAuth integrado: Gmail, Outlook pessoal e Yandex; consulte as limitações dos demais provedores.");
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
        fprintf(stderr, "Este provedor requer OAuth2. Use: %s login EMAIL --oauth2\n", argv[0]);
        goto done;
    }
    if (provider_default_username(account.provider, email, 0, imap_default, sizeof(imap_default)) != 0 ||
        provider_default_username(account.provider, email, 1, smtp_default, sizeof(smtp_default)) != 0 ||
        read_login_username("Usuário IMAP", imap_default, imap_username, sizeof(imap_username)) != 0 ||
        read_login_username("Usuário SMTP", smtp_default, smtp_username, sizeof(smtp_username)) != 0) {
        fprintf(stderr, "Nome de usuário inválido.\n");
        goto done;
    }
    if (oauth2) {
        if ((!oauth_client_secret_configured(account.email) ||
             (account.provider == MAIL_PROVIDER_YANDEX && !oauth_has_client_secret(account.email))) &&
            isatty(STDIN_FILENO) && read_optional_secret(
                "Segredo do aplicativo OAuth (Enter se o aplicativo for público): ",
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
    } else if (read_secret("Senha ou senha específica do aplicativo: ", secret, sizeof(secret)) != 0) {
        fprintf(stderr, "Não foi possível ler o segredo do terminal.\n");
        goto done;
    }
    if (network_imap_authenticate(&account, imap_username, secret, oauth2, error, sizeof(error)) != 0) {
        fprintf(stderr, "Falha ao acessar o correio. Confira a conexão, a conta e a senha.\n");
    } else if (network_smtp_authenticate(&account, smtp_username, secret, oauth2, smtp_error, sizeof(smtp_error)) != 0) {
        fprintf(stderr, "A entrada funcionou, mas o envio não foi autenticado. Confira as configurações SMTP.\n");
    } else {
        puts("Acesso de entrada e de envio confirmado.");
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
    if (strcmp(command, "accounts") == 0) {
        printf("Uso: %s accounts\n\nMostra as contas e os servidores configurados neste computador.\n", program);
    } else if (strcmp(command, "account-add") == 0) {
        printf("Uso: %s account-add EMAIL [SERVIDOR_IMAP PORTA_IMAP SERVIDOR_SMTP PORTA_SMTP]\n", program);
        puts("Com apenas o e-mail, tenta preencher servidores conhecidos; provedores desconhecidos pedem configuração manual.");
        puts("Este comando não conecta aos servidores nem solicita senhas. Na TUI, pressione A para preencher e revisar os dados.");
    } else if (strcmp(command, "oauth-client") == 0) {
        printf("Uso: %s oauth-client EMAIL IDENTIFICADOR\n", program);
        puts("Guarda o identificador público do aplicativo OAuth para esta conta.");
    } else {
        printf("Uso: %s account-remove EMAIL\n\nRemove do banco local a conta com este endereço.\n", program);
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
        result = storage_accounts_print(db) == 0 ? 0 : 1;
    } else if (strcmp(argv[1], "account-remove") == 0) {
        if (storage_account_remove(db, argv[2]) == 0) {
            oauth_forget(argv[2]);
            puts("Conta removida.");
            result = 0;
        } else {
            fprintf(stderr, "Conta não encontrada ou falha ao remover.\n");
        }
    } else if (strcmp(argv[1], "oauth-client") == 0) {
        char app_secret[4096] = {0};
        if (storage_account_set_oauth_client(db, argv[2], argv[3]) == 0) {
            puts("Identificador do aplicativo OAuth configurado para a conta.");
            if (isatty(STDIN_FILENO) && read_secret("Segredo do aplicativo (Enter se o aplicativo for público): ", app_secret, sizeof(app_secret)) == 0 &&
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
                fprintf(stderr, "%s\n", profile.login_note);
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
                    printf("Conta cadastrada como %s.\n", profile.name);
                    puts(profile.login_note);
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
                    puts("Conta cadastrada. Nenhuma conexão foi iniciada.");
                    result = 0;
                }
            }
        }
    }
    sqlite3_close(db);
    return result;
}

int main(int argc, char **argv)
{
    (void)setlocale(LC_ALL, "");
    if (MB_CUR_MAX == 1) (void)setlocale(LC_ALL, "C.UTF-8");
    if (argc >= 2 && strcmp(argv[1], "login") == 0) return login_command(argc, argv);
    if (argc >= 2 && (strcmp(argv[1], "accounts") == 0 || strcmp(argv[1], "account-add") == 0 ||
                      strcmp(argv[1], "account-remove") == 0 || strcmp(argv[1], "oauth-client") == 0)) {
        return account_command(argc, argv);
    }
    if (argc == 2 && strcmp(argv[1], "--tui") == 0) {
        return ui_run();
    }
    if (argc == 1 || (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0))) {
        print_help(argv[0]);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("MailCLI " MAILCLI_VERSION);
        return 0;
    }
    fprintf(stderr, "Opção inválida. Use '%s --help'.\n", argv[0]);
    return 2;
}
