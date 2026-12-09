#pragma once

#include <glib.h>
#include <stdbool.h>

#include "store/vault.h"

/* Content-addressed assets live at assets/<h0h1>/<h2h3>/<hash>[.<ext>].
 * The extension is not part of the address, so lookups scan the shard. */
char *f_assets_path(FVault *vault, const char *hash);
char *f_assets_dir_for(FVault *vault, const char *hash);

/* Copies a file into the vault, named by its BLAKE3 digest. Deduplicates:
 * importing the same bytes twice returns the same hash. */
bool f_assets_import(FVault *vault, const char *source_path, char **hash_out,
                     GError **error);

/* Path that consumers (image loading, export) can read. For encrypted vaults
 * it decrypts into .folio/cache/plain (wiped when the vault locks). */
char *f_assets_display_path(FVault *vault, const char *hash, GError **error);
