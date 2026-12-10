/* Formal fuzz targets for Folio's parsers.
 *
 * One entry point, selected by the first input byte:
 *   0 note JSON (parse + validate + serialize round-trip)
 *   1 TOML (parse + free)
 *   2 Markdown import
 *   3 note filename ("<key>_<uuid>.json")
 *   4 BIP39 phrase acceptance (pure function, no crash allowed)
 *
 * The standalone main (STANDALONE_FUZZER_MAIN) mutates the corpus files in a
 * directory deterministically — the same entry point libFuzzer would drive
 * with clang (`-fsanitize=fuzzer,address`, kept for environments that have
 * clang). Build with ASan/UBSan for the meaningful runs; see scripts/fuzz.sh.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "core/import.h"
#include "core/model.h"
#include "core/toml.h"
#include "store/bip39.h"
#include "store/repository.h"

static void run_one(const uint8_t *data, size_t size) {
  if (size == 0) {
    return;
  }
  uint8_t target = data[0] % 5;
  const char *payload = (const char *)data + 1;
  gsize length = size - 1;
  GError *error = NULL;
  switch (target) {
    case 0: {
      FNote *note = f_note_parse(payload, (gssize)length, &error);
      if (note != NULL) {
        GError *local = NULL;
        (void)f_note_validate(note, &local);
        g_clear_error(&local);
        char *json = f_note_to_pretty_json(note);
        g_free(json);
        f_note_free(note);
      }
      g_clear_error(&error);
      break;
    }
    case 1: {
      char *text = g_strndup(payload, length);
      FToml *toml = f_toml_parse(text, &error);
      if (toml != NULL) {
        f_toml_free(toml);
      }
      g_clear_error(&error);
      g_free(text);
      break;
    }
    case 2: {
      char *text = g_strndup(payload, length);
      FNote *note = f_import_markdown(text, "fuzz");
      if (note != NULL) {
        f_note_free(note);
      }
      g_free(text);
      break;
    }
    case 3: {
      char *text = g_strndup(payload, length);
      char *key = NULL;
      char *id = NULL;
      (void)f_note_filename_parse(text, &key, &id);
      g_free(key);
      g_free(id);
      g_free(text);
      break;
    }
    default: {
      /* case 4 */
      char *text = g_strndup(payload, length);
      unsigned char entropy[32];
      gsize out_length = 0;
      bool ok = f_bip39_to_entropy(text, entropy, sizeof entropy, &out_length,
                                   &error);
      (void)ok;
      g_clear_error(&error);
      g_free(text);
      break;
    }
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  run_one(data, size);
  return 0;
}

#ifdef STANDALONE_FUZZER_MAIN

static char *read_whole(const char *path, gsize *length_out) {
  char *data = NULL;
  gsize length = 0;
  if (!g_file_get_contents(path, &data, &length, NULL)) {
    return NULL;
  }
  *length_out = length;
  return data;
}

/* One mutation step: byte flip, insert, delete, truncate or dictionary-ish
 * token splice from another corpus file. */
static void byte_array_insert(GByteArray *array, guint index,
                              const guint8 *data, guint count) {
  guint old_length = array->len;
  g_byte_array_set_size(array, old_length + count);
  memmove(array->data + index + count, array->data + index, old_length - index);
  memcpy(array->data + index, data, count);
}

static void mutate(GRand *rand, GByteArray *input, GByteArray *donor) {
  int op = (int)g_rand_int_range(rand, 0, 6);
  if (input->len == 0) {
    op = 1;
  }
  switch (op) {
    case 0: { /* flip a few bytes */
      guint flips = 1 + (guint)g_rand_int_range(rand, 0, 8);
      for (guint i = 0; i < flips && input->len > 0; i++) {
        guint at = (guint)g_rand_int_range(rand, 0, (gint32)input->len);
        input->data[at] ^= (guint8)(1u << g_rand_int_range(rand, 0, 8));
      }
      break;
    }
    case 1: { /* insert random bytes */
      guint at = (guint)g_rand_int_range(rand, 0, (gint32)input->len + 1);
      guint8 bytes[32];
      guint count = (guint)g_rand_int_range(rand, 1, sizeof bytes + 1);
      for (guint i = 0; i < count; i++) {
        bytes[i] = (guint8)g_rand_int_range(rand, 0, 256);
      }
      byte_array_insert(input, at, bytes, count);
      break;
    }
    case 2: /* delete a slice */
      if (input->len > 1) {
        guint at = (guint)g_rand_int_range(rand, 0, (gint32)input->len - 1);
        guint count =
            (guint)g_rand_int_range(rand, 1, (gint32)(input->len - at) + 1);
        g_byte_array_remove_range(input, at, count);
      }
      break;
    case 3: /* truncate */
      if (input->len > 0) {
        input->len = (guint)g_rand_int_range(rand, 0, (gint32)input->len + 1);
        g_byte_array_set_size(input, input->len);
      }
      break;
    case 4: /* grow with repeats */
      if (input->len > 0 && input->len < 65536) {
        guint at = (guint)g_rand_int_range(rand, 0, (gint32)input->len);
        guint8 byte = input->data[at];
        guint count = (guint)g_rand_int_range(rand, 1, 512);
        guint8 chunk[512];
        memset(chunk, byte, count);
        byte_array_insert(input, at, chunk, count);
      }
      break;
    default: /* splice from a donor corpus file */
      if (donor->len > 0 && input->len > 0) {
        guint at = (guint)g_rand_int_range(rand, 0, (gint32)input->len);
        guint from = (guint)g_rand_int_range(rand, 0, (gint32)donor->len);
        guint count = (guint)g_rand_int_range(
            rand, 1, (gint32)(donor->len - from) + 1);
        /* The first byte picks the target; keep it stable across splices. */
        byte_array_insert(input, at, donor->data + from, count);
      } else {
        g_byte_array_append(input, donor->data, donor->len);
      }
      break;
  }
  if (input->len > 1u << 20) {
    g_byte_array_set_size(input, 1u << 20);
  }
}

int main(int argc, char **argv) {
  /* folio_fuzz <corpus-dir> <iterations> <seed> */
  if (argc < 4) {
    g_printerr("uso: folio_fuzz <dir-corpus> <iteraciones> <semilla>\n");
    return 2;
  }
  const char *corpus_dir = argv[1];
  long iterations = strtol(argv[2], NULL, 10);
  guint32 seed = (guint32)strtoul(argv[3], NULL, 10);
  GDir *dir = g_dir_open(corpus_dir, 0, NULL);
  if (dir == NULL) {
    g_printerr("no se pudo abrir el corpus: %s\n", corpus_dir);
    return 2;
  }
  GPtrArray *seeds = g_ptr_array_new_with_free_func(g_free);
  const char *name = NULL;
  while ((name = g_dir_read_name(dir)) != NULL) {
    char *path = g_build_filename(corpus_dir, name, NULL);
    gsize length = 0;
    char *data = read_whole(path, &length);
    g_free(path);
    if (data != NULL) {
      GByteArray *entry = g_byte_array_new();
      g_byte_array_append(entry, (const guint8 *)data, length);
      g_ptr_array_add(seeds, entry);
      g_free(data);
    }
  }
  g_dir_close(dir);
  if (seeds->len == 0) {
    g_printerr("corpus vacío\n");
    return 2;
  }
  GRand *rand = g_rand_new_with_seed(seed);
  for (long i = 0; i < iterations; i++) {
    GByteArray *base = g_ptr_array_index(
        seeds, (guint)g_rand_int_range(rand, 0, (gint32)seeds->len));
    GByteArray *donor = g_ptr_array_index(
        seeds, (guint)g_rand_int_range(rand, 0, (gint32)seeds->len));
    GByteArray *input = g_byte_array_new();
    g_byte_array_append(input, base->data, base->len);
    /* The other files are payloads for other targets; prepend a selector
     * round-robin so every target gets exercised. */
    if (input->len > 0) {
      input->data[0] = (guint8)(i % 5);
    }
    guint steps = 1 + (guint)g_rand_int_range(rand, 0, 4);
    for (guint s = 0; s < steps; s++) {
      mutate(rand, input, donor);
    }
    if (input->len == 0) {
      g_byte_array_append(input, (const guint8 *)"\0", 1);
    }
    /* Keep the selector byte: mutations may have changed it, restore the
     * round-robin target for this iteration. */
    input->data[0] = (guint8)(i % 5);
    run_one(input->data, input->len);
    g_byte_array_unref(input);
    if ((i + 1) % 10000 == 0) {
      g_printerr("... %ld iteraciones\n", i + 1);
    }
  }
  g_printerr("fuzz completado: %ld iteraciones sin fallos (semilla %u)\n",
             iterations, seed);
  g_rand_free(rand);
  g_ptr_array_unref(seeds);
  return 0;
}

#endif
