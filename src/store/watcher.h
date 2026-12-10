#pragma once

#include <glib.h>

#include "store/vault.h"

/* Recursive inotify watcher for a vault. Events are debounced and delivered on
 * the main loop as paths relative to the vault root; bookkeeping directories
 * (.folio, .git) are ignored. New directories are watched automatically. */
typedef struct FVaultWatcher FVaultWatcher;
typedef void (*FVaultWatchFunc)(gpointer data, const char *relative_path);

FVaultWatcher *f_vault_watcher_new(FVault *vault, guint debounce_ms,
                                  FVaultWatchFunc callback, gpointer data,
                                  GError **error);
void f_vault_watcher_free(FVaultWatcher *watcher);
