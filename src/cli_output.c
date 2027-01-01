#define _POSIX_C_SOURCE 200809L
#include "cli_output.h"
#include "i18n.h"
#include "version.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <json-c/json.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CAPTURE_LIMIT (8U * 1024U * 1024U)
static volatile sig_atomic_t json_child;

static void forward_signal(int signum)
{
    if (json_child > 0) (void)kill((pid_t)json_child, signum);
}

static int emit_result(int code, const char *output, const char *diagnostics,
                       int truncated, const char *command, int typed_array)
{
    struct json_object *root = json_object_new_object();
    if (root == NULL) {
        /* Preserve the operation's status even if serialization fails after sending. */
        printf("{\"schema_version\":1,\"exit_code\":%d,\"serialization_failed\":true}\n", code);
        return code;
    }
    char *valid_output = g_utf8_make_valid(output, -1);
    char *valid_diagnostics = g_utf8_make_valid(diagnostics, -1);
    json_object_object_add(root, "schema_version", json_object_new_int(1));
    json_object_object_add(root, "ok", json_object_new_boolean(code == 0));
    json_object_object_add(root, "exit_code", json_object_new_int(code));
    json_object_object_add(root, "error_code", code == 0 ? NULL : json_object_new_string(
        code == 2 ? "invalid_arguments" : code == 3 ? "sent_copy_unconfirmed" :
        code >= 128 ? "interrupted" : "operation_failed"));
    json_object_object_add(root, "output", json_object_new_string(valid_output));
    json_object_object_add(root, "diagnostics", json_object_new_string(valid_diagnostics));
    json_object_object_add(root, "output_truncated", json_object_new_boolean(truncated));
    /* Existing --format json results remain available as typed data. */
    struct json_object *data = NULL;
    if (!truncated && typed_array && output[0] == '[') {
        struct json_tokener *tokener = json_tokener_new();
        if (tokener != NULL) {
            data = json_tokener_parse_ex(tokener, valid_output, (int)strlen(valid_output));
            size_t end = json_tokener_get_parse_end(tokener);
            while (valid_output[end] && g_ascii_isspace(valid_output[end])) ++end;
            if (json_tokener_get_error(tokener) != json_tokener_success || valid_output[end]) {
                if (data != NULL) json_object_put(data);
                data = NULL;
            }
            json_tokener_free(tokener);
        }
    }
    if (code == 0 && command != NULL && strcmp(command, "--version") == 0) {
        if (data != NULL) json_object_put(data);
        data = json_object_new_object();
        if (data != NULL)
            json_object_object_add(data, "version", json_object_new_string(MAILCLI_VERSION));
    }
    json_object_object_add(root, "data", data);
    puts(json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
    g_free(valid_output);
    g_free(valid_diagnostics);
    json_object_put(root);
    return code;
}

int cli_json_run(int argc, char **argv, int (*dispatch)(int, char **))
{
    int once = 0, help = 0;
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--once") == 0) once = 1;
        if (strcmp(argv[i], "--help") == 0) help = 1;
    }
    if (argc > 2 && strcmp(argv[2], "watch") == 0 && !once && !help)
        return emit_result(2, "", _("JSON watch requires --once; repeat it from your scheduler."), 0, argv[2], 0);
    if (argc > 2 && strcmp(argv[2], "--tui") == 0)
        return emit_result(2, "", _("JSON is available for CLI commands, not the TUI."), 0, argv[2], 0);

    char *capture[2] = {calloc(CAPTURE_LIMIT + 1, 1), calloc(CAPTURE_LIMIT + 1, 1)};
    char **arguments = calloc((size_t)argc + 2, sizeof(*arguments));
    int pipes[2][2] = {{-1, -1}, {-1, -1}};
    if (capture[0] == NULL || capture[1] == NULL || arguments == NULL ||
        pipe(pipes[0]) != 0 || pipe(pipes[1]) != 0) goto setup_failure;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
            if (fcntl(pipes[i][j], F_SETFD, FD_CLOEXEC) < 0) goto setup_failure;
    arguments[0] = argv[0];
    for (int i = 2; i < argc; ++i) arguments[i - 1] = argv[i];
    int child_argc = argc - 1;
    int has_format = 0, format_json = 0;
    for (int i = 2; i < argc; ++i) if (strcmp(argv[i], "--format") == 0) {
        has_format = 1;
        format_json = i + 1 < argc && strcmp(argv[i + 1], "json") == 0;
    }
    int list_command = argc > 2 && !help &&
        (strcmp(argv[2], "inbox") == 0 || strcmp(argv[2], "search") == 0 ||
         strcmp(argv[2], "accounts") == 0 || strcmp(argv[2], "folders") == 0 ||
         strcmp(argv[2], "contacts") == 0 ||
         (strcmp(argv[2], "filter") == 0 && argc >= 5 && strcmp(argv[3], "list") == 0) ||
         (strcmp(argv[2], "template") == 0 && argc >= 5 && strcmp(argv[4], "list") == 0));
    if (list_command && !has_format) {
        arguments[child_argc++] = (char *)"--format";
        arguments[child_argc++] = (char *)"json";
    }
    (void)fflush(NULL);
    pid_t child = fork();
    if (child < 0) goto setup_failure;
    if (child == 0) {
        if (dup2(pipes[0][1], STDOUT_FILENO) < 0 || dup2(pipes[1][1], STDERR_FILENO) < 0)
            _exit(1);
        for (int i = 0; i < 2; ++i) { close(pipes[i][0]); close(pipes[i][1]); }
        /* Never prompt or launch an interactive login from a scripting command.
         * Redirected stdin is preserved (e.g. --body-file /dev/stdin). */
        if (isatty(STDIN_FILENO)) {
            int input = open("/dev/null", O_RDONLY);
            if (input < 0 || dup2(input, STDIN_FILENO) < 0) _exit(1);
            close(input);
        }
        if (setenv("MAILCLI_MACHINE_OUTPUT", "1", 1) != 0 ||
            setenv("MAILCLI_NONINTERACTIVE", "1", 1) != 0) _exit(1);
        int code = dispatch(child_argc, arguments);
        (void)fflush(NULL);
        _exit(code >= 0 && code <= 3 ? code : 1);
    }
    close(pipes[0][1]); close(pipes[1][1]);
    struct sigaction action = {0}, old_int, old_term;
    action.sa_handler = forward_signal;
    sigemptyset(&action.sa_mask);
    json_child = (sig_atomic_t)child;
    (void)sigaction(SIGINT, &action, &old_int);
    (void)sigaction(SIGTERM, &action, &old_term);
    struct pollfd fds[2] = {{pipes[0][0], POLLIN, 0}, {pipes[1][0], POLLIN, 0}};
    size_t used[2] = {0, 0};
    int open_count = 2, truncated = 0;
    while (open_count) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            truncated = 1;
            (void)kill(child, SIGTERM);
            break;
        }
        for (int i = 0; i < 2; ++i) {
            if (!fds[i].revents) continue;
            char buffer[4096];
            ssize_t got = read(fds[i].fd, buffer, sizeof(buffer));
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) { close(fds[i].fd); fds[i].fd = -1; --open_count; continue; }
            size_t amount = (size_t)got;
            if (amount > CAPTURE_LIMIT - used[i]) { amount = CAPTURE_LIMIT - used[i]; truncated = 1; }
            memcpy(capture[i] + used[i], buffer, amount);
            used[i] += amount;
        }
    }
    for (int i = 0; i < 2; ++i) if (fds[i].fd >= 0) close(fds[i].fd);
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    json_child = 0;
    (void)sigaction(SIGINT, &old_int, NULL);
    (void)sigaction(SIGTERM, &old_term, NULL);
    int code = waited < 0 ? 1 : WIFEXITED(status) ? WEXITSTATUS(status) :
        WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    int result = emit_result(code, capture[0], capture[1], truncated,
        argc > 2 ? argv[2] : NULL, list_command && (!has_format || format_json));
    free(capture[0]); free(capture[1]); free(arguments);
    return result;

setup_failure:
    for (int i = 0; i < 2; ++i) {
        if (pipes[i][0] >= 0) close(pipes[i][0]);
        if (pipes[i][1] >= 0) close(pipes[i][1]);
        free(capture[i]);
    }
    free(arguments);
    return emit_result(1, "", _("Could not initialize JSON output; command was not executed."),
        0, argc > 2 ? argv[2] : NULL, 0);
}
