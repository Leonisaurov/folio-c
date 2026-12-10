#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/model.h"
#include "store/index.h"
#include "store/vault.h"

typedef struct {
  char *note_id;
  char *book_id;
  char *book_dir;
  char *path;
  char *order_key;
  char *title;
  char *updated_at;
  guint block_count;
} FNoteSummary;

void f_note_summary_free(FNoteSummary *summary);

typedef struct FRepository FRepository;

/* Opens the vault, takes the exclusive lock and loads the book list. The
 * index is opened best-effort; a broken index never blocks the app. */
FRepository *f_repository_open(const char *root, GError **error);
/* Unlocks an encrypted vault with `password` before opening it. */
FRepository *f_repository_open_with_password(const char *root,
                                             const char *password,
                                             GError **error);
FRepository *f_repository_open_with_recovery(const char *root,
                                             const char *phrase,
                                             GError **error);
void f_repository_free(FRepository *repository);

FVault *f_repository_vault(FRepository *repository);
FIndex *f_repository_index(FRepository *repository);
bool f_repository_reload_books(FRepository *repository, GError **error);
GPtrArray *f_repository_books(FRepository *repository); /* borrowed */
FBook *f_repository_book(FRepository *repository, const char *book_id);

/* Note summaries ordered by their fractional key. Caller owns the array. */
GPtrArray *f_repository_notes(FRepository *repository, const char *book_id,
                              GError **error);
FNote *f_repository_load_note(FRepository *repository, const char *book_id,
                             const char *note_id, GError **error);
/* Absolute path of the note file on disk, or NULL when it does not exist. */
char *f_repository_note_path(FRepository *repository, const char *book_id,
                             const char *note_id);
bool f_repository_save_note(FRepository *repository, const char *book_id,
                            FNote *note, GError **error);
FNote *f_repository_create_note(FRepository *repository, const char *book_id,
                                const char *title, GError **error);
bool f_repository_delete_note(FRepository *repository, const char *book_id,
                              const char *note_id, GError **error);
/* Trash entries are compatible with the original Rust layout: one directory
 * per deleted item with meta.json (encrypted in encrypted vaults) and the
 * payload. */
typedef struct {
  char *dir;
  char *kind; /* "note" | "book" */
  char *book_id;
  char *note_id;
  char *title;
  char *deleted_at;
  char *original_path;
} FTrashEntry;

void f_trash_entry_free(FTrashEntry *entry);
GPtrArray *f_repository_trash_list(FRepository *repository, GError **error);
bool f_repository_trash_restore(FRepository *repository, const char *entry_dir,
                               GError **error);
/* Removes entries older than `days` (0 = disabled). Returns how many. */
guint f_repository_trash_purge(FRepository *repository, guint days,
                              GError **error);

bool f_repository_move_note(FRepository *repository, const char *book_id,
                            const char *note_id, const char *target_book_id,
                            GError **error);
bool f_repository_reorder_note(FRepository *repository, const char *book_id,
                               const char *note_id, const char *before_id,
                               const char *after_id, GError **error);

/* Absolute path of an asset by hash prefix, or NULL when missing. */
char *f_repository_asset_path(FRepository *repository, const char *hash);

GPtrArray *f_repository_search(FRepository *repository, const char *query,
                               guint limit);
bool f_repository_rebuild_index(FRepository *repository, GError **error);

/* Picks (or creates) the daily book for a logical date. */
FBook *f_repository_daily_book(FRepository *repository, const char *daily_date,
                               const char *timezone, const char *title,
                               GError **error);
/* Backfill wrapper: creates missing daily books and folds them into the
 * repository's book list. Returns created ids (char*, caller owns). */
GPtrArray *f_repository_backfill_daily(FRepository *repository,
                                       const char *from_date,
                                       const char *to_date,
                                       const char *timezone,
                                       const char *title_format,
                                       GError **error);

/* Parses "<order_key>_<uuid>.json" names. */
bool f_note_filename_parse(const char *name, char **order_key, char **note_id);
