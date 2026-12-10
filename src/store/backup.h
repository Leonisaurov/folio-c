#pragma once

#include <glib.h>
#include <stdbool.h>

#include "store/vault.h"

/* Snapshots of the user data under `.folio/backups` (hardlinks when the
 * filesystem allows it, copies otherwise). The manifest is compatible with
 * the original Rust BackupManifest: schema, created_at, vault_id and a map of
 * relative path -> BLAKE3 hex. Restoring always targets a new directory. */

typedef struct {
  char *dir;
  char *created_at;
  char *vault_id;
  guint file_count;
} FBackupEntry;

void f_backup_entry_free(FBackupEntry *entry);

/* Newest last, like the original. */
GPtrArray *f_backup_list(FVault *vault, GError **error);
/* Creates a snapshot, prunes to `keep` (0 = no pruning) and returns its
 * directory (caller owns). */
char *f_backup_create(FVault *vault, guint keep, GError **error);
/* Checks every manifest hash; fails on missing or changed files. */
bool f_backup_verify(FVault *vault, const char *backup_dir, GError **error);
/* Verifies and copies into `target`, which must not exist. Returns the number
 * of restored files. */
guint f_backup_restore(FVault *vault, const char *backup_dir,
                       const char *target, GError **error);
/* Removes the oldest snapshots beyond `keep`. Returns how many were removed. */
guint f_backup_prune(FVault *vault, guint keep, GError **error);
/* Newest snapshot directory, or NULL when there is none. */
char *f_backup_latest(FVault *vault, GError **error);
