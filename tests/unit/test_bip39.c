#include <glib.h>
#include <stdio.h>
#include <string.h>

#include "store/bip39.h"

/* Official BIP39 test vectors (English wordlist). */

static guchar *hex_decode(const char *hex) {
  gsize length = strlen(hex) / 2;
  guchar *out = g_malloc(length);
  for (gsize i = 0; i < length; i++) {
    unsigned int byte = 0;
    g_assert_cmpint(sscanf(hex + i * 2, "%2x", &byte), ==, 1);
    out[i] = (guchar)byte;
  }
  return out;
}

static void assert_phrase(const char *hex_entropy, const char *expected) {
  gsize length = strlen(hex_entropy) / 2;
  guchar *entropy = hex_decode(hex_entropy);
  g_assert_nonnull(entropy);
  char *phrase = f_bip39_from_entropy(entropy, length);
  g_assert_nonnull(phrase);
  g_assert_cmpstr(phrase, ==, expected);

  guchar back[32];
  gsize back_length = 0;
  GError *error = NULL;
  g_assert_true(
      f_bip39_to_entropy(phrase, back, sizeof back, &back_length, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(back_length, ==, length);
  g_assert_cmpmem(back, back_length, entropy, length);
  g_free(phrase);
  g_free(entropy);
}

static void test_vectors(void) {
  assert_phrase(
      "00000000000000000000000000000000",
      "abandon abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon about");
  assert_phrase(
      "7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f",
      "legal winner thank year wave sausage worth useful legal winner thank "
      "yellow");
  assert_phrase(
      "80808080808080808080808080808080",
      "letter advice cage absurd amount doctor acoustic avoid letter advice "
      "cage above");
  assert_phrase(
      "ffffffffffffffffffffffffffffffff",
      "zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo wrong");
  assert_phrase(
      "0000000000000000000000000000000000000000000000000000000000000000",
      "abandon abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon abandon abandon art");
}

static void test_roundtrip_sizes(void) {
  for (gsize length = 16; length <= 32; length += 4) {
    guchar entropy[32];
    for (gsize i = 0; i < length; i++) {
      entropy[i] = (guchar)(i * 37u + length);
    }
    char *phrase = f_bip39_from_entropy(entropy, length);
    g_assert_nonnull(phrase);
    guchar back[32];
    gsize back_length = 0;
    GError *error = NULL;
    g_assert_true(
        f_bip39_to_entropy(phrase, back, sizeof back, &back_length, &error));
    g_assert_no_error(error);
    g_assert_cmpuint(back_length, ==, length);
    g_assert_cmpmem(back, back_length, entropy, length);
    g_free(phrase);
  }
}

static void test_normalization(void) {
  const char *messy =
      "  ABANDON\tabandon\nabandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon about  ";
  guchar entropy[32];
  gsize length = 0;
  GError *error = NULL;
  g_assert_true(
      f_bip39_to_entropy(messy, entropy, sizeof entropy, &length, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(length, ==, 16);
  for (gsize i = 0; i < length; i++) {
    g_assert_cmpuint(entropy[i], ==, 0);
  }
}

static void test_invalid(void) {
  guchar entropy[32];
  gsize length = 0;
  GError *error = NULL;

  g_assert_false(f_bip39_to_entropy(
      "abandon abandon abandon", entropy, sizeof entropy, &length, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  g_assert_false(f_bip39_to_entropy(
      "notaword abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon about",
      entropy, sizeof entropy, &length, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  /* Valid words, wrong checksum (last word changed). */
  g_assert_false(f_bip39_to_entropy(
      "abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon abandon",
      entropy, sizeof entropy, &length, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  /* 24 words do not fit in 16 bytes. */
  g_assert_false(f_bip39_to_entropy(
      "abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon abandon abandon abandon abandon abandon "
      "abandon abandon abandon abandon abandon abandon abandon art",
      entropy, 16, &length, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/bip39/vectors", test_vectors);
  g_test_add_func("/bip39/roundtrip", test_roundtrip_sizes);
  g_test_add_func("/bip39/normalization", test_normalization);
  g_test_add_func("/bip39/invalid", test_invalid);
  return g_test_run();
}
