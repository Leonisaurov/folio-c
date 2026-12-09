#include "bip39.h"

#include <string.h>

#include "bip39_wordlist.h"

#define F_BIP39_WORD_COUNT 2048u
#define F_BIP39_BITS_PER_WORD 11u

static int word_index(const char *word) {
  guint low = 0;
  guint high = F_BIP39_WORD_COUNT;
  while (low < high) {
    guint middle = low + (high - low) / 2;
    int cmp = strcmp(word, f_bip39_words[middle]);
    if (cmp == 0) {
      return (int)middle;
    }
    if (cmp < 0) {
      high = middle;
    } else {
      low = middle + 1;
    }
  }
  return -1;
}

char *f_bip39_from_entropy(const unsigned char *entropy, gsize length) {
  if (entropy == NULL ||
      (length != 16 && length != 20 && length != 24 && length != 28 &&
       length != 32)) {
    return NULL;
  }
  gsize entropy_bits = length * 8;
  gsize checksum_bits = entropy_bits / 32;
  gsize total_bits = entropy_bits + checksum_bits;
  gsize words = total_bits / F_BIP39_BITS_PER_WORD;

  unsigned char checksum[32];
  GChecksum *sha = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(sha, entropy, length);
  gsize checksum_length = sizeof checksum;
  g_checksum_get_digest(sha, checksum, &checksum_length);
  g_checksum_free(sha);

  GString *phrase = g_string_new(NULL);
  for (gsize w = 0; w < words; w++) {
    guint index = 0;
    for (guint bit = 0; bit < F_BIP39_BITS_PER_WORD; bit++) {
      gsize position = w * F_BIP39_BITS_PER_WORD + bit;
      guint value = 0;
      if (position < entropy_bits) {
        value = (entropy[position / 8] >> (7 - position % 8)) & 1u;
      } else {
        gsize checksum_position = position - entropy_bits;
        value = (checksum[checksum_position / 8] >>
                 (7 - checksum_position % 8)) &
                1u;
      }
      index = (index << 1) | value;
    }
    if (w > 0) {
      g_string_append_c(phrase, ' ');
    }
    g_string_append(phrase, f_bip39_words[index]);
  }
  return g_string_free(phrase, FALSE);
}

bool f_bip39_to_entropy(const char *phrase, unsigned char *entropy,
                       gsize entropy_size, gsize *out_length, GError **error) {
  if (phrase == NULL || entropy == NULL || entropy_size == 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "frase vacía");
    return false;
  }
  /* Case and Unicode whitespace are normalized before matching. This is the
   * portable subset of the NFKD normalization the Rust crate applies: the
   * English wordlist is ASCII, so only separators and case can differ. */
  char *lower = g_utf8_strdown(phrase, -1);
  GString *normalized = g_string_new(NULL);
  for (const char *cursor = lower; *cursor != '\0';
       cursor = g_utf8_next_char(cursor)) {
    gunichar character = g_utf8_get_char(cursor);
    if (g_unichar_isspace(character)) {
      g_string_append_c(normalized, ' ');
    } else {
      g_string_append_unichar(normalized, character);
    }
  }
  g_free(lower);
  char **words = g_strsplit_set(normalized->str, " ", -1);
  g_string_free(normalized, TRUE);
  GPtrArray *kept = g_ptr_array_new();
  for (char **word = words; *word != NULL; word++) {
    char *word_copy = g_strdup(*word);
    if (word_copy[0] != '\0') {
      g_ptr_array_add(kept, word_copy);
    } else {
      g_free(word_copy);
    }
  }
  g_strfreev(words);

  gsize count = kept->len;
  bool ok = false;
  if (count != 12 && count != 15 && count != 18 && count != 21 && count != 24) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la frase tiene %zu palabras; se esperan 12, 15, 18, 21 o 24",
                count);
    goto out;
  }

  gsize total_bits = count * F_BIP39_BITS_PER_WORD;
  gsize checksum_bits = total_bits / 33;
  gsize entropy_bits = total_bits - checksum_bits;
  gsize length = entropy_bits / 8;
  if (length > entropy_size) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la frase no cabe en %zu bytes", entropy_size);
    goto out;
  }

  unsigned char *raw = g_malloc0(length);
  for (gsize w = 0; w < count; w++) {
    const char *word = g_ptr_array_index(kept, w);
    int index = word_index(word);
    if (index < 0) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "palabra desconocida: %s", word);
      g_free(raw);
      goto out;
    }
    for (guint bit = 0; bit < F_BIP39_BITS_PER_WORD; bit++) {
      gsize position = w * F_BIP39_BITS_PER_WORD + bit;
      if (position >= entropy_bits) {
        break;
      }
      guint value = ((guint)index >> (F_BIP39_BITS_PER_WORD - 1 - bit)) & 1u;
      raw[position / 8] |= (unsigned char)(value << (7 - position % 8));
    }
  }

  unsigned char hash[32];
  GChecksum *sha = g_checksum_new(G_CHECKSUM_SHA256);
  g_checksum_update(sha, raw, length);
  gsize hash_length = sizeof hash;
  g_checksum_get_digest(sha, hash, &hash_length);
  g_checksum_free(sha);
  bool checksum_ok = true;
  for (gsize bit = 0; bit < checksum_bits; bit++) {
    gsize position = entropy_bits + bit;
    guint expected = (hash[bit / 8] >> (7 - bit % 8)) & 1u;
    guint actual = 0;
    gsize word = position / F_BIP39_BITS_PER_WORD;
    guint word_bit = position % F_BIP39_BITS_PER_WORD;
    const char *text = g_ptr_array_index(kept, word);
    int index = word_index(text);
    actual = ((guint)index >> (F_BIP39_BITS_PER_WORD - 1 - word_bit)) & 1u;
    if (expected != actual) {
      checksum_ok = false;
      break;
    }
  }
  if (!checksum_ok) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la frase no tiene un checksum BIP39 válido");
    g_free(raw);
    goto out;
  }
  memcpy(entropy, raw, length);
  memset(raw, 0, length);
  g_free(raw);
  if (out_length != NULL) {
    *out_length = length;
  }
  ok = true;

out:
  for (gsize i = 0; i < kept->len; i++) {
    g_free(g_ptr_array_index(kept, i));
  }
  g_ptr_array_unref(kept);
  return ok;
}
