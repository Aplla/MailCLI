#define _POSIX_C_SOURCE 200809L
#include "cli_output.h"
#include "version.h"

#include <assert.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fake_command(int argc, char **argv)
{
    assert(argc >= 2);
    if (strcmp(argv[1], "large") == 0) {
        char buffer[4096];
        memset(buffer, 'x', sizeof(buffer));
        for (int i = 0; i < 2049; ++i) {
            assert(fwrite(buffer, 1, sizeof(buffer), stdout) == sizeof(buffer));
            assert(fwrite(buffer, 1, sizeof(buffer), stderr) == sizeof(buffer));
        }
        return 3; /* Output overflow must not turn an accepted send into failure. */
    }
    if (strcmp(argv[1], "accounts") == 0) {
        puts("[\"primeiro\",\"segundo\"]");
        return 0;
    }
    if (strcmp(argv[1], "read") == 0) {
        puts("[\"message text that looks like JSON\"]");
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0) {
        puts("MailCLI " MAILCLI_VERSION);
        return 0;
    }
    fputs("quotes: \" backslash: \\ newline:\ninvalid UTF-8: \xff", stdout);
    fputs("diagnostic\n", stderr);
    return -1; /* Internal failure normalizes to the documented status. */
}

static void test_capture(const char *mode, int expected)
{
    FILE *file = tmpfile();
    assert(file);
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    assert(saved >= 0 && dup2(fileno(file), STDOUT_FILENO) >= 0);
    char *args[] = {"mailcli", "--json", (char *)mode, NULL};
    assert(cli_json_run(3, args, fake_command) == expected);
    fflush(stdout);
    assert(dup2(saved, STDOUT_FILENO) >= 0);
    close(saved);
    long length = ftell(file);
    assert(length > 0);
    rewind(file);
    char *text = calloc((size_t)length + 1, 1);
    assert(text && fread(text, 1, (size_t)length, file) == (size_t)length);
    fclose(file);
    struct json_object *root = json_tokener_parse(text), *field;
    assert(root);
    assert(json_object_object_get_ex(root, "exit_code", &field));
    assert(json_object_get_int(field) == expected);
    assert(json_object_object_get_ex(root, "output_truncated", &field));
    assert(json_object_get_boolean(field) == (expected == 3));
    assert(json_object_object_get_ex(root, "output", &field));
    if (expected == 3) assert(json_object_get_string_len(field) == 8 * 1024 * 1024);
    else if (expected == 1) assert(strstr(json_object_get_string(field), "\xef\xbf\xbd"));
    assert(json_object_object_get_ex(root, "diagnostics", &field));
    if (expected == 3) assert(json_object_get_string_len(field) == 8 * 1024 * 1024);
    else if (expected == 1) assert(strcmp(json_object_get_string(field), "diagnostic\n") == 0);
    assert(json_object_object_get_ex(root, "data", &field));
    if (strcmp(mode, "accounts") == 0) {
        assert(json_object_is_type(field, json_type_array));
        assert(json_object_array_length(field) == 2);
    } else if (strcmp(mode, "--version") == 0) {
        struct json_object *version;
        assert(json_object_object_get_ex(field, "version", &version));
        assert(strcmp(json_object_get_string(version), MAILCLI_VERSION) == 0);
    } else if (strcmp(mode, "read") == 0) {
        assert(field == NULL);
    }
    json_object_put(root);
    free(text);
}

int main(void)
{
    test_capture("encoding", 1);
    test_capture("large", 3);
    test_capture("accounts", 0);
    test_capture("read", 0);
    test_capture("--version", 0);
    puts("CLI JSON stream and encoding tests passed");
    return 0;
}
