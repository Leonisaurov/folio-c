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

/* True when the recovery hash of the keyring matches this key. */
bool f_cipher_matches_keyring(FCipher *cipher, const char *vault_root);

/* Recovers the vault key from its 24-word BIP39 phrase and checks it against
 * the keyring's recovery hash. */
FCipher *f_cipher_from_recovery(const char *vault_root, const char *phrase,
                               GError **error);

/* The 24-word BIP39 phrase of an unlocked vault key (free with g_free). */
char *f_cipher_recovery_phrase(FCipher *cipher);

/* Creates a fresh keyring with a random vault key wrapped by `password`
 * (Argon2id defaults: 64 MiB, 3 iterations, 4 lanes). Returns the BIP39
 * recovery phrase for the new key (free with g_free), or NULL on error. */
char *f_cipher_create_keyring(const char *vault_root, const char *password,
                              GError **error);
