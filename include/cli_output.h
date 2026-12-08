#ifndef MAILCLI_CLI_OUTPUT_H
#define MAILCLI_CLI_OUTPUT_H

/* --json is a global prefix. Dispatch runs in a child with bounded, in-memory
 * output capture, so protocol/library diagnostics cannot corrupt the JSON. */
int cli_json_run(int argc, char **argv, int (*dispatch)(int, char **));

#endif
