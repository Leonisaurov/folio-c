#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>

#include "core/model.h"
#include "store/assets.h"
#include "store/repository.h"
#include "store/vault.h"

/* Sustained-use test: hundreds of vault/note cycles must not grow memory.
 * It is not a leak proof by itself (Valgrind covers that), but it catches
 * accumulation that a single run would hide. */

static long resident_kb(void) {
  char *contents = NULL;
  if (!g_file_get_contents("/proc/self/status", &contents, NULL, NULL)) {
    return -1;
  }
  long kb = -1;
  char *line = strstr(contents, "VmRSS:");
  if (line != NULL) {
    sscanf(line, "VmRSS: %ld", &kb);
  }
  g_free(contents);
  return kb;
}

static FNote *seed_note(void) {
  FNote *note = f_note_new("Nota de larga duración");
  for (int i = 0; i < 20; i++) {
    char *text = g_strdup_printf("párrafo %d con contenido estable", i);
    FBlock *block = f_block_text(text);
    g_free(text);
    if (i % 5 == 0) {
      f_placement_clear(&block->placement);
      block->placement =
          f_placement_free((double)i * 30.0, (double)i * 20.0, 240.0, 100.0);
    }
    g_ptr_array_add(note->blocks, block);
  }
  FBlock *table = f_block_new("table");
  table->content.table = *f_table_new(4, 3);
  for (guint row = 0; row < 4; row++) {
    for (guint col = 0; col < 3; col++) {
      char *cell = g_strdup_printf("r%u c%u", row, col);
      f_table_set_cell(&table->content.table, row, col, cell);
      g_free(cell);
    }
  }
  g_ptr_array_add(note->blocks, table);
  return note;
}

int main(void) {
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-soak-XXXXXX", &error);
  g_assert_no_error(error);
  g_assert_nonnull(dir);
  FVault *vault = f_vault_init(dir, "Soak", &error);
  g_assert_no_error(error);
  g_assert_nonnull(vault);
  FBook *book = f_vault_create_book(vault, "Soak", "manual", NULL, NULL, &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FNote *note = f_repository_create_note(repository, book_id, "Soak", &error);
  g_assert_no_error(error);
  char *note_id = g_strdup(note->id);
  f_note_free(note);
  note = seed_note();
  g_free(note->id);
  note->id = g_strdup(note_id);
  g_assert_true(f_repository_save_note(repository, book_id, note, &error));
  g_assert_no_error(error);
  f_note_free(note);
  f_repository_free(repository);

  char *asset_source = g_build_filename(dir, "asset-source.txt", NULL);
  g_assert_true(g_file_set_contents(asset_source, "asset de prueba", -1, NULL));

  const int warmup = 20;
  const int cycles = 300;
  long baseline = -1;
  long after = -1;
  gint64 start = g_get_monotonic_time();
  for (int i = 0; i < warmup + cycles; i++) {
    repository = f_repository_open(dir, &error);
    g_assert_no_error(error);
    FNote *loaded =
        f_repository_load_note(repository, book_id, note_id, &error);
    g_assert_no_error(error);
    g_assert_nonnull(loaded);
    char *text = g_strdup_printf("ciclo %d", i);
    g_ptr_array_add(loaded->blocks, f_block_text(text));
    g_free(text);
    g_assert_true(f_repository_save_note(repository, book_id, loaded, &error));
    g_assert_no_error(error);
    f_note_free(loaded);
    char *hash = NULL;
    FVault *opened = f_repository_vault(repository);
    g_assert_true(f_assets_import(opened, asset_source, &hash, &error));
    g_assert_no_error(error);
    g_free(hash);
    f_repository_free(repository);
    if (i == warmup - 1) {
      baseline = resident_kb();
    }
  }
  after = resident_kb();
  gint64 end = g_get_monotonic_time();
  printf("ciclos=%d rss_inicial=%ld KB rss_final=%ld KB crecimiento=%ld KB "
         "media=%.2f ms\n",
         cycles, baseline, after, after - baseline,
         (double)(end - start) / 1000.0 / (warmup + cycles));
#if defined(__SANITIZE_ADDRESS__)
  /* ASan's quarantine retains freed blocks (default 256 MB): RSS growth
   * there is allocator retention, not a leak (verified: with a 16 MB
   * quarantine the same run grows < 32 MB). Real leaks are checked with
   * Valgrind on the normal build. */
  g_assert_cmpint(after - baseline, <, 512 * 1024);
#else
  g_assert_cmpint(after - baseline, <, 32 * 1024);
#endif

  /* The asset was deduplicated: exactly one file in assets. */
  repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  char *assets_dir = f_vault_assets_dir(f_repository_vault(repository));
  GDir *assets = g_dir_open(assets_dir, 0, NULL);
  g_assert_nonnull(assets);
  guint files = 0;
  while (g_dir_read_name(assets) != NULL) {
    files++;
  }
  g_dir_close(assets);
  g_assert_cmpuint(files, ==, 1);
  f_repository_free(repository);

  g_free(assets_dir);
  g_free(asset_source);
  g_free(note_id);
  g_free(book_id);
  g_free(dir);
  return 0;
}
