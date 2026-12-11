#ifndef MAILCLI_BACKUP_H
#define MAILCLI_BACKUP_H
#include <stddef.h>
#include <sqlite3.h>
#include "storage.h"

typedef struct {
    size_t imported;
    char error[256];
} MailBackupResult;
/* Caller owns database, paths, passphrase and report. No prompts or output.
 * Import requires an idle connection; SQLite changes are transactional.
 * Credential service compensation is best effort (not a distributed transaction). */
int mail_backup_export(sqlite3 *db, const char *path, const char *passphrase, MailBackupResult *report);
int mail_backup_import(sqlite3 *db, const char *path, const char *passphrase, MailBackupResult *report);
/* Structural validation only; authenticity requires import with a passphrase. */
int mail_backup_check(const char *path, MailBackupResult *report);
#endif
