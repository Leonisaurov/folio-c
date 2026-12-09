#include "crypto.h"

#include <argon2.h>
#include <json-c/json.h>
#include <sodium.h>
#include <sys/stat.h>
#include <string.h>

#include "atomic.h"
#include "bip39.h"
#include "core/blake3.h"

#define F_CRYPTO_MAGIC "FOLIOENC1"
#define F_CRYPTO_MAGIC_LEN 9u
#define F_CRYPTO_NONCE_LEN 24u
#define F_CRYPTO_KEY_LEN 32u
#define F_CRYPTO_SALT_LEN 16u
#define F_CRYPTO_TAG_LEN 16u

struct FCipher {
  unsigned char key[F_CRYPTO_KEY_LEN];
};

static void key_hash_bytes(const FCipher *cipher, unsigned char out[32]);
static bool read_recovery_hash(const char *vault_root, unsigned char out[32],
                               bool *present);

static void ensure_sodium(void) {
  static gsize once = 0;
  if (g_once_init_enter(&once)) {
    if (sodium_init() < 0) {
      g_error("libsodium no se pudo inicializar");
    }
    g_once_init_leave(&once, 1);
  }
}

void f_cipher_free(FCipher *cipher) {
  if (cipher == NULL) {
    return;
  }
  sodium_memzero(cipher->key, sizeof cipher->key);
  g_free(cipher);
}

bool f_cipher_is_encrypted_bytes(const void *data, gsize length) {
  if (data == NULL || length < F_CRYPTO_MAGIC_LEN + F_CRYPTO_NONCE_LEN) {
    return false;
  }
  return memcmp(data, F_CRYPTO_MAGIC, F_CRYPTO_MAGIC_LEN) == 0;
}

GBytes *f_cipher_encrypt(FCipher *cipher, const void *data, gsize length,
                        GError **error) {
  if (cipher == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda bloqueada");
    return NULL;
  }
  ensure_sodium();
  unsigned char nonce[F_CRYPTO_NONCE_LEN];
  randombytes_buf(nonce, sizeof nonce);
  gsize out_length =
      F_CRYPTO_MAGIC_LEN + F_CRYPTO_NONCE_LEN + length + F_CRYPTO_TAG_LEN;
  unsigned char *out = g_malloc(out_length);
  memcpy(out, F_CRYPTO_MAGIC, F_CRYPTO_MAGIC_LEN);
  memcpy(out + F_CRYPTO_MAGIC_LEN, nonce, F_CRYPTO_NONCE_LEN);
  unsigned long long cipher_length = 0;
  if (crypto_aead_xchacha20poly1305_ietf_encrypt(
          out + F_CRYPTO_MAGIC_LEN + F_CRYPTO_NONCE_LEN, &cipher_length, data,
          length, NULL, 0, NULL, nonce, cipher->key) != 0) {
    g_free(out);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "no se pudo cifrar");
    return NULL;
  }
  return g_bytes_new_take(out, F_CRYPTO_MAGIC_LEN + F_CRYPTO_NONCE_LEN +
                                   (gsize)cipher_length);
}

GBytes *f_cipher_decrypt(FCipher *cipher, const void *data, gsize length,
                        GError **error) {
  if (cipher == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "bóveda bloqueada");
    return NULL;
  }
  ensure_sodium();
  if (!f_cipher_is_encrypted_bytes(data, length)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "falta la cabecera de cifrado");
    return NULL;
  }
  const unsigned char *bytes = data;
  const unsigned char *nonce = bytes + F_CRYPTO_MAGIC_LEN;
  const unsigned char *ciphertext = nonce + F_CRYPTO_NONCE_LEN;
  gsize cipher_length = length - F_CRYPTO_MAGIC_LEN - F_CRYPTO_NONCE_LEN;
  if (cipher_length < F_CRYPTO_TAG_LEN) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "archivo cifrado truncado");
    return NULL;
  }
  gsize plain_length = cipher_length - F_CRYPTO_TAG_LEN;
  unsigned char *plain = g_malloc(plain_length + 1);
  unsigned long long written = 0;
  if (crypto_aead_xchacha20poly1305_ietf_decrypt(
          plain, &written, NULL, ciphertext, cipher_length, NULL, 0, nonce,
          cipher->key) != 0) {
    g_free(plain);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "descifrado falló: archivo o clave incorrectos");
    return NULL;
  }
  plain[written] = '\0';
  return g_bytes_new_take(plain, (gsize)written);
}

static bool decode_b64(json_object *root, const char *field, gsize expected,
                       unsigned char *out, GError **error) {
  json_object *value = NULL;
  if (!json_object_object_get_ex(root, field, &value) || value == NULL ||
      !json_object_is_type(value, json_type_string)) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "keyring sin el campo %s", field);
    return false;
  }
  gsize length = 0;
  guchar *decoded = g_base64_decode(json_object_get_string(value), &length);
  if (decoded == NULL || length != expected) {
    g_free(decoded);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "keyring con %s de longitud inválida", field);
    return false;
  }
  memcpy(out, decoded, length);
  sodium_memzero(decoded, length);
  g_free(decoded);
  return true;
}

FCipher *f_cipher_unlock(const char *vault_root, const char *password,
                         GError **error) {
  ensure_sodium();
  char *path = g_build_filename(vault_root, ".folio", "keyring.json", NULL);
  gsize length = 0;
  char *bytes = f_read_file(path, &length, error);
  g_free(path);
  if (bytes == NULL) {
    return NULL;
  }
  json_object *root = json_tokener_parse(bytes);
  g_free(bytes);
  if (root == NULL || !json_object_is_type(root, json_type_object)) {
    if (root != NULL) {
      json_object_put(root);
    }
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "keyring inválido");
    return NULL;
  }
  json_object *value = NULL;
  const char *kdf = "argon2id";
  if (json_object_object_get_ex(root, "kdf", &value) && value != NULL) {
    kdf = json_object_get_string(value);
  }
  gint64 version = 0;
  json_object_object_get_ex(root, "version", &value);
  version = value != NULL ? json_object_get_int64(value) : 0;
  gint64 m = 65536, t = 3, p = 4;
  if (json_object_object_get_ex(root, "m", &value) && value != NULL) m = json_object_get_int64(value);
  if (json_object_object_get_ex(root, "t", &value) && value != NULL) t = json_object_get_int64(value);
  if (json_object_object_get_ex(root, "p", &value) && value != NULL) p = json_object_get_int64(value);

  unsigned char salt[F_CRYPTO_SALT_LEN];
  unsigned char nonce[F_CRYPTO_NONCE_LEN];
  unsigned char wrapped[F_CRYPTO_KEY_LEN + F_CRYPTO_TAG_LEN];
  FCipher *cipher = NULL;
  if (version != 1 || strcmp(kdf, "argon2id") != 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "keyring con versión/kdf no soportada: %" G_GINT64_FORMAT " %s",
                version, kdf);
  } else if (m < 8 || t < 1 || p < 1 || m > 8 * 1024 * 1024 || t > 64 ||
             p > 64) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "parámetros Argon2id fuera de rango");
  } else if (!decode_b64(root, "salt", F_CRYPTO_SALT_LEN, salt, error) ||
             !decode_b64(root, "nonce", F_CRYPTO_NONCE_LEN, nonce, error) ||
             !decode_b64(root, "wrapped_key", sizeof wrapped, wrapped, error)) {
    /* error ya está puesto */
  } else {
    unsigned char kek[F_CRYPTO_KEY_LEN];
    int rc = argon2id_hash_raw((uint32_t)t, (uint32_t)m, (uint32_t)p,
                               password, strlen(password), salt, sizeof salt,
                               kek, sizeof kek);
    if (rc != ARGON2_OK) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Argon2id: %s",
                  argon2_error_message(rc));
    } else {
      unsigned char key[F_CRYPTO_KEY_LEN];
      unsigned long long key_length = 0;
      if (crypto_aead_xchacha20poly1305_ietf_decrypt(
              key, &key_length, NULL, wrapped, sizeof wrapped, NULL, 0, nonce,
              kek) != 0 ||
          key_length != F_CRYPTO_KEY_LEN) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    "contraseña incorrecta o keyring corrupto");
      } else {
        cipher = g_new0(FCipher, 1);
        memcpy(cipher->key, key, sizeof key);
        sodium_memzero(key, sizeof key);
      }
    }
    sodium_memzero(kek, sizeof kek);
  }
  json_object_put(root);
  return cipher;
}

static void encode_b64(json_object *root, const char *field, const void *data,
                       gsize length) {
  char *encoded = g_base64_encode(data, length);
  json_object_object_add(root, field, json_object_new_string(encoded));
  g_free(encoded);
}

char *f_cipher_create_keyring(const char *vault_root, const char *password,
                              GError **error) {
  ensure_sodium();
  unsigned char key[F_CRYPTO_KEY_LEN];
  unsigned char salt[F_CRYPTO_SALT_LEN];
  unsigned char nonce[F_CRYPTO_NONCE_LEN];
  unsigned char kek[F_CRYPTO_KEY_LEN];
  unsigned char wrapped[F_CRYPTO_KEY_LEN + F_CRYPTO_TAG_LEN];
  randombytes_buf(key, sizeof key);
  randombytes_buf(salt, sizeof salt);
  randombytes_buf(nonce, sizeof nonce);
  guint32 m = 65536, t = 3, p = 4;
  int rc = argon2id_hash_raw(t, m, p, password, strlen(password), salt,
                             sizeof salt, kek, sizeof kek);
  if (rc != ARGON2_OK) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Argon2id: %s",
                argon2_error_message(rc));
    return NULL;
  }
  unsigned long long wrapped_length = 0;
  if (crypto_aead_xchacha20poly1305_ietf_encrypt(
          wrapped, &wrapped_length, key, sizeof key, NULL, 0, NULL, nonce,
          kek) != 0) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                "no se pudo envolver la clave");
    sodium_memzero(kek, sizeof kek);
    return NULL;
  }
  sodium_memzero(kek, sizeof kek);

  json_object *root = json_object_new_object();
  json_object_object_add(root, "version", json_object_new_int(1));
  json_object_object_add(root, "kdf", json_object_new_string("argon2id"));
  encode_b64(root, "salt", salt, sizeof salt);
  json_object_object_add(root, "m", json_object_new_int((int32_t)m));
  json_object_object_add(root, "t", json_object_new_int((int32_t)t));
  json_object_object_add(root, "p", json_object_new_int((int32_t)p));
  encode_b64(root, "nonce", nonce, sizeof nonce);
  encode_b64(root, "wrapped_key", wrapped, wrapped_length);
  char *hex = f_blake3_hex(key, sizeof key);
  gsize hash_length = 0;
  guchar *hash = g_malloc(32);
  for (int i = 0; i < 32; i++) {
    unsigned int byte = 0;
    sscanf(hex + i * 2, "%2x", &byte);
    hash[i] = (guchar)byte;
  }
  g_free(hex);
  encode_b64(root, "recovery_hash", hash, 32);
  g_free(hash);
  (void)hash_length;
  char *recovery = f_bip39_from_entropy(key, sizeof key);
  sodium_memzero(key, sizeof key);

  const char *serialized = json_object_to_json_string_ext(
      root, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED |
                JSON_C_TO_STRING_NOSLASHESCAPE);
  char *text = g_strdup_printf("%s\n", serialized);
  json_object_put(root);
  char *dir = g_build_filename(vault_root, ".folio", NULL);
  GError *local = NULL;
  if (!f_ensure_dir(dir, &local)) {
    g_propagate_error(error, local);
    g_free(dir);
    g_free(text);
    g_free(recovery);
    return false;
  }
  char *path = g_build_filename(dir, "keyring.json", NULL);
  g_free(dir);
  bool ok = f_atomic_write_string(path, text, error);
  if (ok) {
    chmod(path, 0600);
  }
  g_free(path);
  g_free(text);
  if (!ok) {
    g_free(recovery);
    return NULL;
  }
  return recovery;
}

FCipher *f_cipher_from_recovery(const char *vault_root, const char *phrase,
                                GError **error) {
  ensure_sodium();
  unsigned char entropy[F_CRYPTO_KEY_LEN];
  gsize length = 0;
  if (!f_bip39_to_entropy(phrase, entropy, sizeof entropy, &length, error)) {
    return NULL;
  }
  if (length != F_CRYPTO_KEY_LEN) {
    sodium_memzero(entropy, sizeof entropy);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                "la frase no contiene 32 bytes de entropía");
    return NULL;
  }
  FCipher *cipher = g_new0(FCipher, 1);
  memcpy(cipher->key, entropy, sizeof cipher->key);
  sodium_memzero(entropy, sizeof entropy);
  unsigned char expected[32];
  bool present = false;
  if (!read_recovery_hash(vault_root, expected, &present)) {
    f_cipher_free(cipher);
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "keyring ilegible");
    return NULL;
  }
  if (present) {
    unsigned char actual[32];
    key_hash_bytes(cipher, actual);
    if (memcmp(expected, actual, sizeof actual) != 0) {
      f_cipher_free(cipher);
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "la frase de recuperación no corresponde a esta bóveda");
      return NULL;
    }
  }
  return cipher;
}

char *f_cipher_recovery_phrase(FCipher *cipher) {
  if (cipher == NULL) {
    return NULL;
  }
  return f_bip39_from_entropy(cipher->key, sizeof cipher->key);
}

static void key_hash_bytes(const FCipher *cipher, unsigned char out[32]) {
  char *hex = f_blake3_hex(cipher->key, sizeof cipher->key);
  for (int i = 0; i < 32; i++) {
    unsigned int byte = 0;
    sscanf(hex + i * 2, "%2x", &byte);
    out[i] = (unsigned char)byte;
  }
  g_free(hex);
}

/* Reads the keyring recovery hash. *present is false when the keyring has no
 * hash: the original Rust format treats it as optional. Returns false only
 * when the keyring cannot be read at all. */
static bool read_recovery_hash(const char *vault_root, unsigned char out[32],
                               bool *present) {
  *present = false;
  char *path = g_build_filename(vault_root, ".folio", "keyring.json", NULL);
  gsize length = 0;
  char *bytes = f_read_file(path, &length, NULL);
  g_free(path);
  if (bytes == NULL) {
    return false;
  }
  json_object *root = json_tokener_parse(bytes);
  g_free(bytes);
  if (root == NULL || !json_object_is_type(root, json_type_object)) {
    if (root != NULL) {
      json_object_put(root);
    }
    return false;
  }
  json_object *value = NULL;
  if (json_object_object_get_ex(root, "recovery_hash", &value) &&
      value != NULL && json_object_is_type(value, json_type_string)) {
    gsize expected_length = 0;
    guchar *expected =
        g_base64_decode(json_object_get_string(value), &expected_length);
    if (expected != NULL && expected_length == 32) {
      memcpy(out, expected, 32);
      *present = true;
    }
    g_free(expected);
  }
  json_object_put(root);
  return true;
}

bool f_cipher_matches_keyring(FCipher *cipher, const char *vault_root) {
  if (cipher == NULL) {
    return false;
  }
  unsigned char expected[32];
  bool present = false;
  if (!read_recovery_hash(vault_root, expected, &present) || !present) {
    return false;
  }
  unsigned char actual[32];
  key_hash_bytes(cipher, actual);
  return memcmp(expected, actual, sizeof actual) == 0;
}
