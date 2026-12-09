#pragma once

#include <glib.h>
#include <stdbool.h>

/* Vault encryption compatible with Folio's format:
 *   file   = "FOLIOENC1" || nonce(24) || XChaCha20-Poly1305 ciphertext
 *   keyring = .folio/keyring.json (Argon2id-wrapped vault key)
 * The vault key never touches disk in clear text. */

typedef struct FCipher FCipher;

/* Unlocks the vault key with `password`. Fails with a clear error when the
 * password is wrong or the keyring is corrupt. */
FCipher *f_cipher_unlock(const char *vault_root, const char *password,
                         GError **error);
void f_cipher_free(FCipher *cipher);

bool f_cipher_is_encrypted_bytes(const void *data, gsize length);
GBytes *f_cipher_encrypt(FCipher *cipher, const void *data, gsize length,
                        GError **error);
GBytes *f_cipher_decrypt(FCipher *cipher, const void *data, gsize length,
                        GError **error);

/* True when the recovery hash of the keyring matches this key (used by tests
 * and by the future recovery-phrase flow). */
bool f_cipher_matches_keyring(FCipher *cipher, const char *vault_root);

/* Creates a fresh keyring with a random vault key wrapped by `password`
 * (Argon2id defaults: 64 MiB, 3 iterations, 4 lanes). The 24-word recovery
 * phrase is a pending feature; the recovery hash is stored for it. */
bool f_cipher_create_keyring(const char *vault_root, const char *password,
                             GError **error);
