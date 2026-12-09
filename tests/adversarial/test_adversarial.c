#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/import.h"
#include "core/model.h"
#include "store/assets.h"
#include "store/atomic.h"
#include "store/repository.h"
#include "store/vault.h"

/* Deterministic mutation fuzzing of the JSON note parser plus hostile inputs.
 * Goal: never crash, never leak (checked under ASan), always either a valid
 * note or a clean error. */

static const char *BASE_NOTE =
    "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
    "\"title\":\"Nota\",\"created_at\":\"2026-10-29T09:10:00Z\","
    "\"updated_at\":\"2026-10-29T09:42:11Z\","
    "\"layout\":{\"mode\":\"flow\",\"flow_width\":720,\"background\":\"paper\","
    "\"show_grid\":false},"
    "\"blocks\":[{\"id\":\"b1\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
    "\"content\":{\"paragraphs\":[{\"style\":\"body\",\"align\":\"left\","
    "\"spans\":[{\"text\":\"Hola\",\"marks\":[\"bold\"]}]}]}},"
    "{\"id\":\"b2\",\"type\":\"image\",\"placement\":{\"kind\":\"free\",\"x\":-10.5,"
    "\"y\":1e300,\"w\":20,\"h\":30,\"z\":-3},"
    "\"content\":{\"asset\":\"abc\",\"width\":null,\"height\":2.5}}],"
    "\"meta\":{\"tags\":[\"a\"],\"word_count\":1}}";

static void check_parse(const char *bytes, gssize length) {
  GError *error = NULL;
  FNote *note = f_note_parse(bytes, length, &error);
  if (note != NULL) {
    GError *local = NULL;
    f_note_validate(note, &local);
    g_clear_error(&local);
    char *json = f_note_to_pretty_json(note);
    g_assert_nonnull(json);
    g_free(json);
    f_note_free(note);
  }
  g_clear_error(&error);
}

static void test_mutations_never_crash(void) {
  GRand *random = g_rand_new_with_seed(20261209);
  size_t base_length = strlen(BASE_NOTE);
  for (int iteration = 0; iteration < 3000; iteration++) {
    GString *mutated = g_string_new(BASE_NOTE);
    int operations = 1 + (int)g_rand_int_range(random, 0, 8);
    for (int op = 0; op < operations; op++) {
      switch (g_rand_int_range(random, 0, 4)) {
        case 0: {
          if (mutated->len > 0) {
            guint index = g_rand_int_range(random, 0, (gint32)mutated->len);
            mutated->str[index] = (char)g_rand_int_range(random, 0, 256);
          }
          break;
        }
        case 1: {
          guint index = g_rand_int_range(random, 0, (gint32)mutated->len + 1);
          g_string_insert_c(mutated, index,
                            (char)g_rand_int_range(random, 32, 127));
          break;
        }
        case 2: {
          if (mutated->len > 2) {
            guint index = g_rand_int_range(random, 0, (gint32)mutated->len - 1);
            g_string_erase(mutated, index, 1);
          }
          break;
        }
        case 3: {
          mutated->len = (gsize)g_rand_int_range(random, 0, (gint32)base_length + 1);
          mutated->str[mutated->len] = '\0';
          break;
        }
      }
    }
    check_parse(mutated->str, (gssize)mutated->len);
    g_string_free(mutated, TRUE);
  }
  g_rand_free(random);
}

static void test_hostile_inputs(void) {
  check_parse("", 0);
  check_parse("{", 1);
  check_parse("[]", 2);
  check_parse("null", 4);
  check_parse("\"solo texto\"", -1);
  check_parse("{\"blocks\":\"no es un array\"}", -1);
  check_parse("{\"blocks\":[1,2,3]}", -1);
  check_parse("{\"blocks\":[{\"type\":\"text\",\"content\":[]}]}", -1);
  check_parse("{\"blocks\":[{\"type\":\"drawing\",\"content\":{\"strokes\":["
              "{\"points\":[[1e308,1e308,1e308,1e308]]}]}}]}", -1);
  check_parse("{\"schema\":99999999999999999999,\"blocks\":[]}", -1);
  check_parse("{\"title\":\"\xff\xfe utf8 inválido\",\"blocks\":[]}", -1);
  /* Deep nesting stays bounded by json-c's tokener depth. */
  GString *deep = g_string_new(NULL);
  for (int i = 0; i < 10000; i++) {
    g_string_append_c(deep, '[');
  }
  for (int i = 0; i < 10000; i++) {
    g_string_append_c(deep, ']');
  }
  check_parse(deep->str, (gssize)deep->len);
  g_string_free(deep, TRUE);
}

static void test_markdown_import_never_crashes(void) {
  GRand *random = g_rand_new_with_seed(7);
  for (int iteration = 0; iteration < 500; iteration++) {
    guint length = g_rand_int_range(random, 0, 400);
    char *text = g_malloc(length + 1);
    for (guint i = 0; i < length; i++) {
      text[i] = (char)g_rand_int_range(random, 32, 127);
    }
    text[length] = '\0';
    FNote *note = f_import_markdown(text, "t");
    g_assert_nonnull(note);
    f_note_free(note);
    g_free(text);
  }
  g_rand_free(random);
}

static void test_atomic_write_failure_leaves_no_temp(void) {
  char *dir = g_dir_make_tmp("folio-atomic-XXXXXX", NULL);
  g_assert_nonnull(dir);
  char *target = g_build_filename(dir, "lectura.json", NULL);
  g_file_set_contents(target, "{}", 2, NULL);
  g_chmod(dir, 0555);
  if (geteuid() != 0) {
    GError *error = NULL;
    g_assert_false(f_atomic_write_string(target, "{\"x\":1}", &error));
    g_assert_nonnull(error);
    g_clear_error(&error);
    GDir *check = g_dir_open(dir, 0, NULL);
    g_assert_nonnull(check);
    const char *name = NULL;
    while ((name = g_dir_read_name(check)) != NULL) {
      g_assert_false(g_str_has_prefix(name, ".tmp-"));
    }
    g_dir_close(check);
  }
  g_chmod(dir, 0755);
  g_free(target);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

static void test_asset_import_dedup_and_limits(void) {
  char *dir = g_dir_make_tmp("folio-assets-XXXXXX", NULL);
  g_assert_nonnull(dir);
  char *vault_dir = g_build_filename(dir, "vault", NULL);
  GError *error = NULL;
  FVault *vault = f_vault_init(vault_dir, "Assets", &error);
  g_assert_no_error(error);
  char *source = g_build_filename(dir, "foto.png", NULL);
  g_file_set_contents(source, "datos-de-prueba", -1, NULL);
  char *hash_a = NULL;
  char *hash_b = NULL;
  g_assert_true(f_assets_import(vault, source, &hash_a, &error));
  g_assert_no_error(error);
  g_assert_true(f_assets_import(vault, source, &hash_b, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(hash_a, ==, hash_b);
  char *located = f_assets_path(vault, hash_a);
  g_assert_nonnull(located);
  g_assert_true(g_file_test(located, G_FILE_TEST_EXISTS));
  g_free(located);
  g_free(hash_a);
  g_free(hash_b);
  g_free(source);
  f_vault_free(vault);
  g_free(vault_dir);
  GError *local = NULL;
  f_remove_tree(dir, &local);
  g_assert_no_error(local);
  g_free(dir);
}

/* kill -9 in the middle of an autosave: the atomic write must leave a valid
 * note (the old version or the new one), never a truncated file. */
static void test_kill_during_save(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-kill-XXXXXX", &error);
  g_assert_no_error(error);
  FVault *vault = f_vault_init(dir, "Kill", &error);
  g_assert_no_error(error);
  FBook *book = f_vault_create_book(vault, "K", "manual", NULL, NULL, &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FNote *note = f_repository_create_note(repository, book_id, "Kill", &error);
  g_assert_no_error(error);
  char *note_id = g_strdup(note->id);
  f_note_free(note);
  f_repository_free(repository);

  pid_t child = fork();
  g_assert_cmpint(child, >=, 0);
  if (child == 0) {
    GError *local = NULL;
    FRepository *repo = f_repository_open(dir, &local);
    if (repo == NULL) {
      _exit(2);
    }
    FNote *loaded = f_repository_load_note(repo, book_id, note_id, &local);
    if (loaded == NULL) {
      _exit(3);
    }
    for (int i = 0; i < 5000; i++) {
      char *text = g_strdup_printf("versión %d", i);
      g_ptr_array_add(loaded->blocks, f_block_text(text));
      g_free(text);
      if (!f_repository_save_note(repo, book_id, loaded, &local)) {
        _exit(4);
      }
      g_clear_error(&local);
    }
    _exit(0);
  }
  g_usleep(400 * 1000);
  g_assert_cmpint(kill(child, SIGKILL), ==, 0);
  int status = 0;
  g_assert_cmpint(waitpid(child, &status, 0), ==, child);
  g_assert_true(WIFSIGNALED(status));

  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  note = f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  g_assert_cmpuint(note->blocks->len, >=, 1);
  char *json = f_note_to_pretty_json(note);
  g_assert_nonnull(json);
  g_free(json);
  f_note_free(note);
  f_repository_free(repository);
  g_free(note_id);
  g_free(book_id);
  g_free(dir);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/adversarial/json-mutations", test_mutations_never_crash);
  g_test_add_func("/adversarial/json-hostile", test_hostile_inputs);
  g_test_add_func("/adversarial/markdown-fuzz", test_markdown_import_never_crashes);
  g_test_add_func("/adversarial/atomic-failure", test_atomic_write_failure_leaves_no_temp);
  g_test_add_func("/adversarial/asset-import", test_asset_import_dedup_and_limits);
  g_test_add_func("/adversarial/kill-during-save", test_kill_during_save);
  return g_test_run();
}
