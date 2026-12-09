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
bool f_repository_save_note(FRepository *repository, const char *book_id,
                            FNote *note, GError **error);
FNote *f_repository_create_note(FRepository *repository, const char *book_id,
                                const char *title, GError **error);
bool f_repository_delete_note(FRepository *repository, const char *book_id,
                              const char *note_id, GError **error);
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

/* Parses "<order_key>_<uuid>.json" names. */
bool f_note_filename_parse(const char *name, char **order_key, char **note_id);
