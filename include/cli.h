#ifndef MAILCLI_CLI_H
#define MAILCLI_CLI_H

int cli_run(int argc, char **argv);
int cli_config_backup_run(const char *operation, const char *path);

#endif
