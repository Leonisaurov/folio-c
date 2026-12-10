#include <glib.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "core/model.h"
#include "diagnostics/diagnostics.h"
#include "core/time.h"
#include "store/doctor.h"
#include "store/repository.h"
#include "store/vault.h"
#include "ui/app.h"
#include "ui/export.h"

#define FOLIO_VERSION "1.0.0-c1"

static void print_help(void) {
  g_print(
      "Folio %s - notas libres sobre un lienzo infinito (C11)\n\n"
      "Uso:\n"
      "  folio [--vault RUTA]              Abre la interfaz gráfica\n"
      "  folio vault init RUTA [--name N] [--encrypt]  Crea una bóveda\n"
      "  folio vault encrypt --vault RUTA  Cifra una bóveda existente\n"
      "  folio vault decrypt --vault RUTA  Descifra una bóveda\n"
      "  folio vault recovery --vault RUTA  Muestra la frase de recuperación\n"
      "  folio daily backfill --vault RUTA --from AAAA-MM-DD --to AAAA-MM-DD\n"
      "               [--timezone ZONA] [--title-format FMT]  Crea los libros\n"
      "               diarios que falten en el rango (sin duplicados)\n"
      "  folio doctor --vault RUTA [--repair]  Valida la bóveda y, con\n"
      "                               --repair, pone las notas corruptas en cuarentena\n"
      "  folio index --vault RUTA         Reconstruye el índice de búsqueda\n"
      "  folio search --vault RUTA TEXTO  Busca notas\n"
      "  folio export --vault RUTA --out ARCHIVO [--format md|html|pdf]\n"
      "               [--note ID] [--book ID]\n"
      "  folio --version                  Muestra la versión\n",
      FOLIO_VERSION);
}

static char *read_password(void) {
  const char *env = g_getenv("FOLIO_PASSWORD");
  if (env != NULL) {
    return g_strdup(env);
  }
  if (!isatty(STDIN_FILENO)) {
    return NULL;
  }
  char *password = getpass("Contraseña: ");
  return password == NULL ? NULL : g_strdup(password);
}

static FRepository *open_repository_cli(const char *path, GError **error) {
  FVault *probe = f_vault_open(path, error);
  if (probe == NULL) {
    return NULL;
  }
  bool encrypted = f_vault_is_encrypted(probe);
  f_vault_free(probe);
  const char *recovery = g_getenv("FOLIO_RECOVERY");
  char *password = encrypted ? read_password() : NULL;
  if (encrypted && password == NULL && recovery == NULL) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_ACCES,
                "bóveda cifrada: define FOLIO_PASSWORD o ejecuta en una terminal");
    return NULL;
  }
  FRepository *repository =
      encrypted && recovery != NULL
          ? f_repository_open_with_recovery(path, recovery, error)
          : f_repository_open_with_password(path, password, error);
  g_free(password);
  return repository;
}

static const char *value_of(int argc, char **argv, const char *name) {
  for (int i = 0; i + 1 < argc; i++) {
    if (strcmp(argv[i], name) == 0) {
      return argv[i + 1];
    }
  }
  return NULL;
}

static char *positional_after(int argc, char **argv, int start) {
  for (int i = start; i < argc; i++) {
    if (argv[i][0] != '-') {
      return g_strdup(argv[i]);
    }
    if (argv[i][1] == '-' && i + 1 < argc) {
      i++;
    }
  }
  return NULL;
}

static int command_vault_init(int argc, char **argv) {
  char *path = positional_after(argc, argv, 3);
  if (path == NULL) {
    g_printerr("falta la ruta de la bóveda\n");
    return 2;
  }
  char *owned_name = NULL;
  const char *name = value_of(argc, argv, "--name");
  if (name == NULL) {
    owned_name = g_path_get_basename(path);
    name = owned_name;
  }
  GError *error = NULL;
  FVault *vault = f_vault_init(path, name, &error);
  if (vault == NULL) {
    g_printerr("error: %s\n", error == NULL ? "desconocido" : error->message);
    g_clear_error(&error);
    g_free(path);
    return 1;
  }
  bool encrypt = FALSE;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--encrypt") == 0) {
      encrypt = TRUE;
    }
  }
  if (encrypt) {
    char *password = read_password();
    if (password == NULL) {
      g_printerr("define FOLIO_PASSWORD o ejecuta en una terminal para cifrar\n");
      f_vault_free(vault);
      g_free(path);
      return 1;
    }
    char *recovery = NULL;
    if (!f_vault_encrypt_in_place_with_recovery(vault, password, &recovery,
                                               &error)) {
      g_printerr("error al cifrar: %s\n", error == NULL ? "?" : error->message);
      g_clear_error(&error);
      g_free(password);
      f_vault_free(vault);
      g_free(path);
      return 1;
    }
    g_free(password);
    g_print("Bóveda cifrada creada en %s (id %s)\n", f_vault_root(vault), vault->id);
    g_print("Frase de recuperación (guárdala en un lugar seguro):\n  %s\n",
            recovery == NULL ? "(no disponible)" : recovery);
    g_free(recovery);
  } else {
    g_print("Bóveda lista en %s (id %s)\n", f_vault_root(vault), vault->id);
  }
  f_vault_free(vault);
  g_free(owned_name);
  g_free(path);
  return 0;
}

static int command_vault_convert(int argc, char **argv, bool encrypt) {
  const char *path = value_of(argc, argv, "--vault");
  if (path == NULL) {
    g_printerr("uso: folio vault %s --vault RUTA\n", encrypt ? "encrypt" : "decrypt");
    return 2;
  }
  GError *error = NULL;
  FVault *vault = f_vault_open(path, &error);
  if (vault == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    return 1;
  }
  char *password = read_password();
  if (password == NULL) {
    g_printerr("define FOLIO_PASSWORD o ejecuta en una terminal\n");
    f_vault_free(vault);
    return 1;
  }
  char *recovery = NULL;
  bool ok = encrypt ? f_vault_encrypt_in_place_with_recovery(vault, password,
                                                             &recovery, &error)
                    : f_vault_decrypt_in_place(vault, password, &error);
  g_free(password);
  if (!ok) {
    g_printerr("error: %s\n", error == NULL ? "?" : error->message);
    g_clear_error(&error);
    f_vault_free(vault);
    return 1;
  }
  g_print("Bóveda %s: %s\n", encrypt ? "cifrada" : "descifrada", path);
  if (recovery != NULL) {
    g_print("Frase de recuperación (guárdala en un lugar seguro):\n  %s\n",
            recovery);
    g_free(recovery);
  }
  f_vault_free(vault);
  return 0;
}

static int command_vault_recovery(int argc, char **argv) {
  const char *path = value_of(argc, argv, "--vault");
  if (path == NULL) {
    g_printerr("uso: folio vault recovery --vault RUTA\n");
    return 2;
  }
  GError *error = NULL;
  FVault *vault = f_vault_open(path, &error);
  if (vault == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    return 1;
  }
  if (!f_vault_is_encrypted(vault)) {
    g_printerr("la bóveda no está cifrada: no tiene frase de recuperación\n");
    f_vault_free(vault);
    return 1;
  }
  char *password = read_password();
  if (password == NULL || !f_vault_unlock_cipher(vault, password, &error)) {
    g_printerr("error: %s\n",
               error == NULL ? "define FOLIO_PASSWORD" : error->message);
    g_clear_error(&error);
    g_free(password);
    f_vault_free(vault);
    return 1;
  }
  g_free(password);
  char *phrase = f_cipher_recovery_phrase(f_vault_cipher(vault));
  if (phrase == NULL) {
    g_printerr("no se pudo generar la frase\n");
    f_vault_free(vault);
    return 1;
  }
  g_print("%s\n", phrase);
  g_free(phrase);
  f_vault_free(vault);
  return 0;
}

static int command_daily_backfill(int argc, char **argv) {
  const char *path = value_of(argc, argv, "--vault");
  const char *from = value_of(argc, argv, "--from");
  const char *to = value_of(argc, argv, "--to");
  const char *timezone = value_of(argc, argv, "--timezone");
  const char *title_format = value_of(argc, argv, "--title-format");
  if (path == NULL || from == NULL || to == NULL) {
    g_printerr(
        "uso: folio daily backfill --vault RUTA --from AAAA-MM-DD --to "
        "AAAA-MM-DD [--timezone ZONA] [--title-format FMT]\n");
    return 2;
  }
  GError *error = NULL;
  FRepository *repository = open_repository_cli(path, &error);
  if (repository == NULL) {
    g_printerr("error: %s\n",
               error == NULL ? "(sin detalle)" : error->message);
    g_clear_error(&error);
    return 1;
  }
  GPtrArray *created = f_repository_backfill_daily(
      repository, from, to, timezone, title_format, &error);
  if (created == NULL) {
    g_printerr("error: %s\n",
               error == NULL ? "(sin detalle)" : error->message);
    g_clear_error(&error);
    f_repository_free(repository);
    return 1;
  }
  g_print("creados %u libros diarios\n", created->len);
  for (guint i = 0; i < created->len; i++) {
    g_print("%s\n", (const char *)g_ptr_array_index(created, i));
  }
  g_ptr_array_unref(created);
  f_repository_free(repository);
  return 0;
}

static int command_doctor(int argc, char **argv) {
  const char *vault_path = value_of(argc, argv, "--vault");
  if (vault_path == NULL) {
    g_printerr("falta --vault RUTA\n");
    return 2;
  }
  GError *error = NULL;
  FVault *vault = f_vault_open(vault_path, &error);
  if (vault == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    return 1;
  }
  if (f_vault_is_encrypted(vault)) {
    char *password = read_password();
    if (password == NULL ||
        !f_vault_unlock_cipher(vault, password, &error)) {
      g_printerr("bóveda cifrada: %s\n",
                 error == NULL ? "define FOLIO_PASSWORD" : error->message);
      g_clear_error(&error);
      g_free(password);
      f_vault_free(vault);
      return 1;
    }
    g_free(password);
  }
  bool repair = false;
  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--repair") == 0) {
      repair = true;
    }
  }
  if (repair) {
    FDoctorReport *report = f_doctor_scan(vault, TRUE, &error);
    if (report == NULL) {
      g_printerr("error: %s\n",
                 error == NULL ? "?" : error->message);
      g_clear_error(&error);
      f_vault_free(vault);
      return 1;
    }
    for (guint i = 0; i < report->quarantined->len; i++) {
      g_print("cuarentena: %s\n",
              (const char *)g_ptr_array_index(report->quarantined, i));
    }
    for (guint i = 0; i < report->orphan_tmps->len; i++) {
      g_print("temporal huérfano (conservado): %s\n",
              (const char *)g_ptr_array_index(report->orphan_tmps, i));
    }
    g_print("Bóveda: %s\nLibros: %u\nNotas válidas: %u\nCorruptas en "
            "cuarentena: %u\n",
            f_vault_root(vault), report->books, report->notes_ok,
            report->corrupt);
    guint quarantined = report->quarantined->len;
    guint corrupt = report->corrupt;
    f_doctor_report_free(report);
    f_vault_free(vault);
    return quarantined == corrupt ? 0 : 1;
  }
  GPtrArray *books = f_vault_list_books(vault, &error);
  guint notes = 0;
  guint broken = 0;
  for (guint b = 0; b < books->len; b++) {
    FBook *book = g_ptr_array_index(books, b);
    char *notes_dir = f_book_notes_dir(book);
    GDir *dir = g_dir_open(notes_dir, 0, NULL);
    if (dir != NULL) {
      const char *name = NULL;
      while ((name = g_dir_read_name(dir)) != NULL) {
        if (!g_str_has_suffix(name, ".json") || name[0] == '.') {
          continue;
        }
        notes++;
        char *path = g_build_filename(notes_dir, name, NULL);
        gsize length = 0;
        char *bytes = f_vault_read_bytes(vault, path, &length, NULL);
        if (bytes == NULL) {
          g_printerr("ilegible: %s\n", path);
          broken++;
        } else {
          GError *local = NULL;
          FNote *note = f_note_parse(bytes, (gssize)length, &local);
          if (note == NULL || !f_note_validate(note, &local)) {
            g_printerr("inválida: %s (%s)\n", path,
                       local == NULL ? "?" : local->message);
            broken++;
          }
          g_clear_error(&local);
          if (note != NULL) {
            f_note_free(note);
          }
          g_free(bytes);
        }
        g_free(path);
      }
      g_dir_close(dir);
    }
    g_free(notes_dir);
  }
  g_print("Bóveda: %s\nLibros: %u\nNotas: %u\nCon problemas: %u\n",
          f_vault_root(vault), books->len, notes, broken);
  g_ptr_array_unref(books);
  f_vault_free(vault);
  return broken == 0 ? 0 : 1;
}

static int command_index(int argc, char **argv) {
  const char *vault_path = value_of(argc, argv, "--vault");
  if (vault_path == NULL) {
    g_printerr("falta --vault RUTA\n");
    return 2;
  }
  GError *error = NULL;
  FRepository *repository = open_repository_cli(vault_path, &error);
  if (repository == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    return 1;
  }
  int status = 0;
  if (!f_repository_rebuild_index(repository, &error)) {
    g_printerr("error: %s\n", error == NULL ? "?" : error->message);
    g_clear_error(&error);
    status = 1;
  } else {
    g_print("Índice reconstruido en %s\n", vault_path);
  }
  f_repository_free(repository);
  return status;
}

static int command_search(int argc, char **argv) {
  const char *vault_path = value_of(argc, argv, "--vault");
  char *query = NULL;
  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--vault") == 0) {
      i++;
      continue;
    }
    query = g_strdup(argv[i]);
    break;
  }
  if (vault_path == NULL || query == NULL) {
    g_printerr("uso: folio search --vault RUTA TEXTO\n");
    g_free(query);
    return 2;
  }
  GError *error = NULL;
  FRepository *repository = open_repository_cli(vault_path, &error);
  if (repository == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    g_free(query);
    return 1;
  }
  if (f_index_is_empty(f_repository_index(repository))) {
    f_repository_rebuild_index(repository, NULL);
  }
  GPtrArray *hits = f_repository_search(repository, query, 50);
  for (guint i = 0; i < hits->len; i++) {
    FSearchHit *hit = g_ptr_array_index(hits, i);
    g_print("%s\t%s\t%s\n", hit->note_id, hit->title,
            hit->snippet == NULL ? "" : hit->snippet);
  }
  g_print("%u resultado(s)\n", hits->len);
  g_ptr_array_unref(hits);
  f_repository_free(repository);
  g_free(query);
  return 0;
}

static int command_export(int argc, char **argv) {
  const char *vault_path = value_of(argc, argv, "--vault");
  const char *out = value_of(argc, argv, "--out");
  const char *format_text = value_of(argc, argv, "--format");
  const char *note_id = value_of(argc, argv, "--note");
  const char *book_id = value_of(argc, argv, "--book");
  FExportFormat format = F_EXPORT_MARKDOWN;
  if (format_text != NULL && !f_export_parse_format(format_text, &format)) {
    g_printerr("formato desconocido: %s\n", format_text);
    return 2;
  }
  if (vault_path == NULL || out == NULL) {
    g_printerr("uso: folio export --vault RUTA --out ARCHIVO [--format md|html|pdf]\n");
    return 2;
  }
  GError *error = NULL;
  FRepository *repository = open_repository_cli(vault_path, &error);
  if (repository == NULL) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    return 1;
  }
  GPtrArray *books = f_repository_books(repository);
  if (books->len == 0) {
    g_printerr("la bóveda no tiene libros\n");
    f_repository_free(repository);
    return 1;
  }
  FBook *book = NULL;
  if (book_id != NULL) {
    book = f_repository_book(repository, book_id);
  }
  if (book == NULL) {
    book = g_ptr_array_index(books, 0);
  }
  GPtrArray *notes = f_repository_notes(repository, book->id, &error);
  if (notes->len == 0) {
    g_printerr("el libro no tiene notas\n");
    g_ptr_array_unref(notes);
    f_repository_free(repository);
    return 1;
  }
  FNoteSummary *chosen = NULL;
  for (guint i = 0; i < notes->len; i++) {
    FNoteSummary *summary = g_ptr_array_index(notes, i);
    if (note_id == NULL || strcmp(summary->note_id, note_id) == 0) {
      chosen = summary;
      break;
    }
  }
  if (chosen == NULL) {
    g_printerr("nota no encontrada: %s\n", note_id);
    g_ptr_array_unref(notes);
    f_repository_free(repository);
    return 1;
  }
  FNote *note = f_repository_load_note(repository, chosen->book_id,
                                       chosen->note_id, &error);
  int status = 0;
  if (note == NULL) {
    g_printerr("error: %s\n", error == NULL ? "?" : error->message);
    g_clear_error(&error);
    status = 1;
  } else if (!f_export_note(note, format, out, f_repository_vault(repository),
                            &error)) {
    g_printerr("error: %s\n", error == NULL ? "?" : error->message);
    g_clear_error(&error);
    status = 1;
  } else {
    g_print("Exportado a %s\n", out);
  }
  if (note != NULL) {
    f_note_free(note);
  }
  g_ptr_array_unref(notes);
  f_repository_free(repository);
  return status;
}

int main(int argc, char **argv) {
  f_diag_startup_mark();
  setlocale(LC_ALL, "");
  if (argc > 1 && strcmp(argv[1], "--version") == 0) {
    g_print("folio %s (C11, GTK4)\n", FOLIO_VERSION);
    return 0;
  }
  if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
    print_help();
    return 0;
  }
  if (argc > 2 && strcmp(argv[1], "vault") == 0 &&
      strcmp(argv[2], "init") == 0) {
    return command_vault_init(argc, argv);
  }
  if (argc > 2 && strcmp(argv[1], "vault") == 0 &&
      strcmp(argv[2], "encrypt") == 0) {
    return command_vault_convert(argc, argv, true);
  }
  if (argc > 2 && strcmp(argv[1], "vault") == 0 &&
      strcmp(argv[2], "decrypt") == 0) {
    return command_vault_convert(argc, argv, false);
  }
  if (argc > 2 && strcmp(argv[1], "vault") == 0 &&
      strcmp(argv[2], "recovery") == 0) {
    return command_vault_recovery(argc, argv);
  }
  if (argc > 2 && strcmp(argv[1], "daily") == 0 &&
      strcmp(argv[2], "backfill") == 0) {
    return command_daily_backfill(argc, argv);
  }
  if (argc > 1 && strcmp(argv[1], "doctor") == 0) {
    return command_doctor(argc, argv);
  }
  if (argc > 1 && strcmp(argv[1], "index") == 0) {
    return command_index(argc, argv);
  }
  if (argc > 1 && strcmp(argv[1], "search") == 0) {
    return command_search(argc, argv);
  }
  if (argc > 1 && strcmp(argv[1], "export") == 0) {
    return command_export(argc, argv);
  }
  if (argc > 1 && argv[1][0] != '-') {
    g_printerr("comando desconocido: %s\n\n", argv[1]);
    print_help();
    return 2;
  }

  char *vault_path = NULL;
  gboolean show_help = FALSE;
  GOptionEntry entries[] = {
      {"vault", 'v', 0, G_OPTION_ARG_FILENAME, &vault_path,
       "Bóveda a abrir", "RUTA"},
      {"help", 'h', 0, G_OPTION_ARG_NONE, &show_help, "Muestra la ayuda", NULL},
      {NULL, 0, 0, 0, NULL, NULL, NULL}};
  GOptionContext *context = g_option_context_new(NULL);
  g_option_context_add_main_entries(context, entries, NULL);
  GError *error = NULL;
  if (!g_option_context_parse(context, &argc, &argv, &error)) {
    g_printerr("error: %s\n", error->message);
    g_clear_error(&error);
    g_option_context_free(context);
    g_free(vault_path);
    return 2;
  }
  g_option_context_free(context);
  if (show_help) {
    print_help();
    g_free(vault_path);
    return 0;
  }

  FolioApp *app = folio_app_new();
  if (vault_path != NULL) {
    folio_app_set_initial_vault(app, vault_path);
  }
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  g_free(vault_path);
  return status;
}
