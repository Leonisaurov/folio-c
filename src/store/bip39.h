#pragma once

#include <glib.h>
#include <stdbool.h>

/* BIP39 mnemonic (English wordlist), compatible with the original Folio:
 * a 32-byte vault key is encoded as 24 words and recovered from them. */

/* Encodes `length` bytes (16, 20, 24, 28 or 32) as a mnemonic. Returns a new
 * string or NULL when the length is invalid. */
char *f_bip39_from_entropy(const unsigned char *entropy, gsize length);

/* Decodes a mnemonic into at most `entropy_size` bytes. Checks the wordlist,
 * the checksum and the byte length. */
bool f_bip39_to_entropy(const char *phrase, unsigned char *entropy,
                       gsize entropy_size, gsize *out_length, GError **error);
