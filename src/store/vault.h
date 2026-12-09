#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/toml.h"

#define F_VAULT_SCHEMA 1u
#define F_BOOK_SCHEMA 1u

typedef struct {
  char *root;
  char *config_path;
  char *id;
  char *name;
  char *created_at;
  FToml *meta;
  int lock_fd;
} FVault;

typedef struct {
  char *id;
  char *title;
  char *kind; /* "daily" | "manual" */
  char *daily_date;
  char *daily_timezone;
  char *created_at;
  char *updated_at;
  char *icon;
  char *color;
  char *sort;
  char *template;
  bool pinned;
  bool archived;
  char *folder;
  char *dir;
  FToml *meta;
} FBook;

/* Vault lifecycle. */
FVault *f_vault_init(const char *root, const char *name, GError **error);
FVault *f_vault_open(const char *root, GError **error);
bool f_vault_save(FVault *vault, GError **error);
void f_vault_free(FVault *vault);

const char *f_vault_root(const FVault *vault);
const char *f_vault_name(const FVault *vault);
char *f_vault_books_dir(const FVault *vault);
char *f_vault_assets_dir(const FVault *vault);
char *f_vault_folio_dir(const FVault *vault);

/* Exclusive advisory lock; fails when another Folio holds the vault. */
bool f_vault_lock(FVault *vault, GError **error);
void f_vault_unlock(FVault *vault);

/* Books. */
GPtrArray *f_vault_list_books(FVault *vault, GError **error); /* FBook* */
FBook *f_vault_find_book(FVault *vault, const char *book_id, GError **error);
FBook *f_vault_find_daily_book(FVault *vault, const char *daily_date,
                              GError **error);
FBook *f_vault_create_book(FVault *vault, const char *title, const char *kind,
                           const char *daily_date, const char *daily_timezone,
                           GError **error);
FBook *f_vault_daily_book(FVault *vault, const char *daily_date,
                          const char *daily_timezone, const char *title,
                          GError **error);

/* Book lifecycle. */
FBook *f_book_open(const char *dir, const char *folder, GError **error);
bool f_book_save(FBook *book, GError **error);
void f_book_free(FBook *book);
char *f_book_notes_dir(const FBook *book);
char *f_book_folder_name(const char *base, const char *id);
