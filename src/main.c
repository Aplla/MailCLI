#define _POSIX_C_SOURCE 200809L
#include "cli.h"
#include "ui.h"
#include "i18n.h"

#include <locale.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    (void)setlocale(LC_ALL, "");
    if (MB_CUR_MAX == 1) (void)setlocale(LC_ALL, "C.UTF-8");
    i18n_init();
    if (argc == 2 && strcmp(argv[1], "--tui") == 0)
        return ui_run();
    return cli_run(argc, argv);
}
