#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/toml.h"
#include "store/crypto.h"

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
  bool encrypted;
  FCipher *cipher;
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

/* Encryption (compatible with the original keyring format). */
bool f_vault_is_encrypted(const FVault *vault);
FCipher *f_vault_cipher(FVault *vault);
bool f_vault_is_unlocked(const FVault *vault);
bool f_vault_unlock_cipher(FVault *vault, const char *password, GError **error);
bool f_vault_unlock_cipher_recovery(FVault *vault, const char *phrase,
                                   GError **error);
void f_vault_lock_cipher(FVault *vault);

/* Transparent read/write: decrypts/encrypts when the vault is unlocked and
 * encrypted, and refuses to leak plaintext into an encrypted vault. */
char *f_vault_read_bytes(FVault *vault, const char *path, gsize *length,
                         GError **error);
bool f_vault_write_bytes(FVault *vault, const char *path, const void *data,
                         gsize length, GError **error);
bool f_vault_write_string(FVault *vault, const char *path, const char *text,
                          GError **error);

/* Converts every content file (books, notes, assets) in place. The vault stays
 * usable afterwards: encrypt leaves it unlocked, decrypt leaves it plain. */
bool f_vault_encrypt_in_place(FVault *vault, const char *password,
                             GError **error);
/* Same, returning the 24-word recovery phrase (out_recovery, optional). */
bool f_vault_encrypt_in_place_with_recovery(FVault *vault, const char *password,
                                           char **out_recovery,
                                           GError **error);
bool f_vault_decrypt_in_place(FVault *vault, const char *password,
                             GError **error);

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
/* Creates every missing daily book in [from_date, to_date] (ISO dates,
 * inclusive, at most 3660 days). Existing days are never duplicated or
 * touched. Returns the created book ids (char*, caller owns) or NULL. */
GPtrArray *f_vault_backfill_daily(FVault *vault, const char *from_date,
                                  const char *to_date, const char *timezone,
                                  const char *title_format, GError **error);

/* Book lifecycle. */
FBook *f_book_open(FVault *vault, const char *dir, const char *folder,
                   GError **error);
bool f_book_save(FVault *vault, FBook *book, GError **error);
void f_book_free(FBook *book);
char *f_book_notes_dir(const FBook *book);
char *f_book_folder_name(const char *base, const char *id);
