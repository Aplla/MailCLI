#ifndef MAILCLI_I18N_H
#define MAILCLI_I18N_H
#include <stddef.h>

void i18n_init(void);
int i18n_set_language(const char *locale);
const char *i18n_language(void);
const char *i18n_translate(const char *source);
int i18n_user_config_path(const char *leaf, char *output, size_t capacity, int create_directory);

#define _(source) i18n_translate(source)

#endif
