#include <glib.h>
#include <glib/gstdio.h>
#include <sodium.h>

#include "core/blake3.h"
#include "plugins/plugin.h"
#include "store/vault.h"

static const char *wasm_fixture(void) {
  const char *dir = g_getenv("FOLIO_WASM_FIXTURE");
  g_assert_nonnull(dir);
  return dir;
}

static void write_file(const char *path, const char *text, gssize length) {
  GError *error = NULL;
  g_assert_true(g_file_set_contents(path, text, length, &error));
  g_assert_no_error(error);
}

static char *read_file(const char *path, gsize *length) {
  char *bytes = NULL;
  GError *error = NULL;
  g_assert_true(g_file_get_contents(path, &bytes, length, &error));
  g_assert_no_error(error);
  return bytes;
}

static char *manifest_text(const char *id, const char *signature) {
  GString *text = g_string_new(NULL);
  g_string_append_printf(
      text,
      "schema = 1\nid = \"%s\"\nname = \"Firmado\"\nversion = \"1.0.0\"\n"
      "api = 1\nentry = \"plugin.wasm\"\nenabled = true\n"
      "language = \"wasm\"\n\n[permissions]\nnetwork = true\n\n"
      "[[blocks]]\nid = \"saludo\"\nname = \"Saludo\"\n",
      id);
  if (signature != NULL) {
    g_string_append_printf(text,
                           "\n[signature]\nkey_id = \"%s\"\n"
                           "ed25519 = \"%s\"\n",
                           id, signature);
  }
  return g_string_free(text, FALSE);
}

/* Same canonical message the host verifies. */
static char *sign_message(const char *id, const char *wasm_path,
                          unsigned char *secret_key) {
  gsize length = 0;
  char *wasm = read_file(wasm_path, &length);
  char *hash = f_blake3_hex(wasm, length);
  g_free(wasm);
  char *message = g_strdup_printf("folio-plugin-v1\n%s\n%s\n%s\n%d%d%d\n%s", id,
                                  "1.0.0", "plugin.wasm", 1, 0, 0, hash);
  g_free(hash);
  unsigned char signature[crypto_sign_BYTES];
  unsigned long long signature_length = 0;
  crypto_sign_detached(signature, &signature_length,
                       (unsigned char *)message, strlen(message), secret_key);
  g_free(message);
  return g_base64_encode(signature, sizeof signature);
}

static void setup_plugin(const char *vault_dir, const char *folder,
                        const char *id, const char *wasm_source, bool sign,
                        bool tamper_wasm) {
  char *plugin_dir = g_build_filename(vault_dir, "plugins", folder, NULL);
  g_assert_cmpint(g_mkdir_with_parents(plugin_dir, 0700), ==, 0);
  char *wasm_target = g_build_filename(plugin_dir, "plugin.wasm", NULL);
  gsize length = 0;
  char *wasm = read_file(wasm_source, &length);
  write_file(wasm_target, wasm, (gssize)length);
  g_free(wasm);

  unsigned char public_key[crypto_sign_PUBLICKEYBYTES];
  unsigned char secret_key[crypto_sign_SECRETKEYBYTES];
  crypto_sign_keypair(public_key, secret_key);
  char *signature =
      sign ? sign_message(id, wasm_target, secret_key) : NULL;
  if (tamper_wasm) {
    char *tampered = read_file(wasm_target, &length);
    tampered[length / 2] ^= 0x01;
    write_file(wasm_target, tampered, (gssize)length);
    g_free(tampered);
  }
  char *manifest_path = g_build_filename(plugin_dir, "manifest.toml", NULL);
  char *text = manifest_text(id, signature);
  write_file(manifest_path, text, -1);
  g_free(text);
  g_free(manifest_path);

  char *keys_dir = g_build_filename(vault_dir, "keys", NULL);
  g_assert_cmpint(g_mkdir_with_parents(keys_dir, 0700), ==, 0);
  char *keys_path = g_build_filename(keys_dir, "trusted_keys.toml", NULL);
  GString *keys_text = g_string_new("[keys]\n");
  if (g_file_test(keys_path, G_FILE_TEST_EXISTS)) {
    gsize existing_length = 0;
    char *existing = read_file(keys_path, &existing_length);
    g_string_append(keys_text, existing);
    g_free(existing);
  }
  char *encoded_key = g_base64_encode(public_key, sizeof public_key);
  g_string_append_printf(keys_text, "%s = \"%s\"\n", id, encoded_key);
  write_file(keys_path, keys_text->str, -1);
  g_string_free(keys_text, TRUE);
  g_free(encoded_key);
  g_free(keys_path);
  g_free(keys_dir);
  g_free(signature);
  g_free(wasm_target);
  g_free(plugin_dir);
}

static void test_signature_policy(void) {
  g_assert_cmpint(sodium_init(), >=, 0);
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-signed-XXXXXX", &error);
  g_assert_no_error(error);
  char *wasm_source =
      g_build_filename(wasm_fixture(), "plugin.wasm", NULL);
  setup_plugin(dir, "signed", "org.test.signed", wasm_source, true, false);
  setup_plugin(dir, "unsigned", "org.test.unsigned", wasm_source, false, false);
  setup_plugin(dir, "tampered", "org.test.tampered", wasm_source, true, true);

  char *keys_path = g_build_filename(dir, "keys", "trusted_keys.toml", NULL);
  g_setenv("FOLIO_TRUSTED_KEYS", keys_path, TRUE);
  g_setenv("FOLIO_REQUIRE_SIGNED_PLUGINS", "1", TRUE);

  FVault *vault = f_vault_init(dir, "Firmas", &error);
  g_assert_no_error(error);
  g_assert_nonnull(vault);

  FPluginRegistry *registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  g_assert_nonnull(f_plugins_block(registry, "org.test.signed", "saludo"));
  FLoadedPlugin *signed_plugin =
      f_plugins_find(registry, "org.test.signed");
  g_assert_true(signed_plugin->signed_ok);
  g_assert_true(signed_plugin->perm_network);

  FLoadedPlugin *unsigned_plugin =
      f_plugins_find(registry, "org.test.unsigned");
  g_assert_nonnull(unsigned_plugin);
  g_assert_false(unsigned_plugin->signed_ok);
  g_assert_false(unsigned_plugin->perm_network);
  g_assert_nonnull(unsigned_plugin->error);
  g_assert_null(f_plugins_block(registry, "org.test.unsigned", "saludo"));

  FLoadedPlugin *tampered_plugin =
      f_plugins_find(registry, "org.test.tampered");
  g_assert_nonnull(tampered_plugin);
  g_assert_false(tampered_plugin->signed_ok);
  g_assert_nonnull(tampered_plugin->error);
  g_assert_null(f_plugins_block(registry, "org.test.tampered", "saludo"));
  f_plugins_free(registry);

  /* Outside strict mode an unsigned plugin loads, but gets no permissions. */
  g_unsetenv("FOLIO_REQUIRE_SIGNED_PLUGINS");
  registry = f_plugins_load(vault, true, &error);
  g_assert_no_error(error);
  unsigned_plugin = f_plugins_find(registry, "org.test.unsigned");
  g_assert_null(unsigned_plugin->error);
  g_assert_false(unsigned_plugin->perm_network);
  g_assert_nonnull(f_plugins_block(registry, "org.test.unsigned", "saludo"));
  f_plugins_free(registry);

  g_unsetenv("FOLIO_TRUSTED_KEYS");
  f_vault_free(vault);
  g_free(keys_path);
  g_free(wasm_source);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/plugins/signature-policy", test_signature_policy);
  return g_test_run();
}
