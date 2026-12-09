#include "index.h"

#include <sqlite3.h>
#include <errno.h>
#include <string.h>

#include "core/time.h"

struct FIndex {
  sqlite3 *db;
  bool ready;
};

void f_search_hit_free(FSearchHit *hit) {
  if (hit == NULL) {
    return;
  }
  g_free(hit->note_id);
  g_free(hit->book_id);
  g_free(hit->path);
  g_free(hit->title);
  g_free(hit->snippet);
  g_free(hit->updated_at);
  g_free(hit);
}

static bool exec_sql(sqlite3 *db, const char *sql, GError **error) {
  char *message = NULL;
  if (sqlite3_exec(db, sql, NULL, NULL, &message) != SQLITE_OK) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                message == NULL ? sqlite3_errmsg(db) : message);
    sqlite3_free(message);
    return false;
  }
  return true;
}

static bool prepare(sqlite3 *db, const char *sql, sqlite3_stmt **statement,
                    GError **error) {
  if (sqlite3_prepare_v2(db, sql, -1, statement, NULL) != SQLITE_OK) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(db));
    return false;
  }
  return true;
}

static bool create_schema(FIndex *index, GError **error) {
  const char *sql =
      "PRAGMA journal_mode=WAL;"
      "PRAGMA synchronous=NORMAL;"
      "PRAGMA busy_timeout=5000;"
      "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
      "CREATE TABLE IF NOT EXISTS notes ("
      " id TEXT PRIMARY KEY,"
      " book_id TEXT NOT NULL,"
      " path TEXT NOT NULL,"
      " order_key TEXT NOT NULL,"
      " title TEXT NOT NULL,"
      " text TEXT NOT NULL,"
      " updated_at TEXT NOT NULL"
      ");"
      "CREATE VIRTUAL TABLE IF NOT EXISTS notes_fts USING fts5("
      " id UNINDEXED, title, text, tokenize='unicode61 remove_diacritics 2');";
  if (!exec_sql(index->db, sql, error)) {
    return false;
  }
  sqlite3_stmt *statement = NULL;
  if (!prepare(index->db, "SELECT value FROM meta WHERE key='schema';", &statement,
               error)) {
    return false;
  }
  bool needs_reset = true;
  if (sqlite3_step(statement) == SQLITE_ROW) {
    needs_reset = strcmp((const char *)sqlite3_column_text(statement, 0), "1") != 0;
  }
  sqlite3_finalize(statement);
  if (needs_reset) {
    const char *reset =
        "DELETE FROM notes; DELETE FROM notes_fts;"
        "INSERT OR REPLACE INTO meta(key,value) VALUES('schema','1');";
    if (!exec_sql(index->db, reset, error)) {
      return false;
    }
  }
  index->ready = true;
  return true;
}

FIndex *f_index_open(const char *path, GError **error) {
  FIndex *index = g_new0(FIndex, 1);
  char *dir = g_path_get_dirname(path);
  if (g_mkdir_with_parents(dir, 0755) != 0) {
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
                "no se pudo crear %s", dir);
    g_free(dir);
    g_free(index);
    return NULL;
  }
  g_free(dir);
  if (sqlite3_open_v2(path, &index->db,
                     SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) !=
      SQLITE_OK) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(index->db));
    sqlite3_close(index->db);
    g_free(index);
    return NULL;
  }
  if (!create_schema(index, error)) {
    sqlite3_close(index->db);
    g_free(index);
    return NULL;
  }
  return index;
}

void f_index_close(FIndex *index) {
  if (index == NULL) {
    return;
  }
  if (index->db != NULL) {
    sqlite3_close(index->db);
  }
  g_free(index);
}

bool f_index_is_ready(const FIndex *index) {
  return index != NULL && index->ready;
}

bool f_index_is_empty(FIndex *index) {
  if (index == NULL || !index->ready) {
    return true;
  }
  sqlite3_stmt *statement = NULL;
  bool empty = true;
  if (sqlite3_prepare_v2(index->db, "SELECT COUNT(*) FROM notes;", -1,
                        &statement, NULL) == SQLITE_OK) {
    if (sqlite3_step(statement) == SQLITE_ROW) {
      empty = sqlite3_column_int64(statement, 0) == 0;
    }
    sqlite3_finalize(statement);
  }
  return empty;
}

static bool insert_note_rows(FIndex *index, const char *book_id,
                             const char *path, const char *order_key,
                             const FNote *note, GError **error) {
  sqlite3_stmt *statement = NULL;
  if (!prepare(index->db,
               "INSERT OR REPLACE INTO notes(id,book_id,path,order_key,title,"
               "text,updated_at) VALUES(?,?,?,?,?,?,?);",
               &statement, error)) {
    return false;
  }
  char *title = f_note_display_title(note);
  char *text = f_note_plain_text(note);
  sqlite3_bind_text(statement, 1, note->id, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 2, book_id, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 3, path, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 4, order_key, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 5, title, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 6, text, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 7, note->updated_at, -1, SQLITE_TRANSIENT);
  g_free(title);
  g_free(text);
  bool ok = sqlite3_step(statement) == SQLITE_DONE;
  sqlite3_finalize(statement);
  if (!ok) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(index->db));
    return false;
  }
  if (!prepare(index->db,
               "INSERT INTO notes_fts(id,title,text) VALUES(?,?,?);", &statement,
               error)) {
    return false;
  }
  title = f_note_display_title(note);
  text = f_note_plain_text(note);
  sqlite3_bind_text(statement, 1, note->id, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 2, title, -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(statement, 3, text, -1, SQLITE_TRANSIENT);
  g_free(title);
  g_free(text);
  ok = sqlite3_step(statement) == SQLITE_DONE;
  sqlite3_finalize(statement);
  if (!ok) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(index->db));
  }
  return ok;
}

static bool delete_note_rows(FIndex *index, const char *note_id,
                             GError **error);

bool f_index_upsert_note(FIndex *index, const char *book_id, const char *path,
                         const char *order_key, const FNote *note,
                         GError **error) {
  if (index == NULL || !index->ready) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "índice no disponible");
    return false;
  }
  if (!exec_sql(index->db, "BEGIN IMMEDIATE;", error)) {
    return false;
  }
  bool ok = delete_note_rows(index, note->id, error) &&
            insert_note_rows(index, book_id, path, order_key, note, error);
  if (ok && !exec_sql(index->db, "COMMIT;", error)) {
    ok = false;
  }
  if (!ok) {
    exec_sql(index->db, "ROLLBACK;", NULL);
  }
  return ok;
}

static bool delete_note_rows(FIndex *index, const char *note_id,
                             GError **error) {
  sqlite3_stmt *statement = NULL;
  if (!prepare(index->db, "DELETE FROM notes WHERE id=?;", &statement, error)) {
    return false;
  }
  sqlite3_bind_text(statement, 1, note_id, -1, SQLITE_TRANSIENT);
  bool ok = sqlite3_step(statement) == SQLITE_DONE;
  sqlite3_finalize(statement);
  if (!ok) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(index->db));
    return false;
  }
  if (!prepare(index->db, "DELETE FROM notes_fts WHERE id=?;", &statement,
               error)) {
    return false;
  }
  sqlite3_bind_text(statement, 1, note_id, -1, SQLITE_TRANSIENT);
  ok = sqlite3_step(statement) == SQLITE_DONE;
  sqlite3_finalize(statement);
  if (!ok) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "sqlite: %s",
                sqlite3_errmsg(index->db));
  }
  return ok;
}

bool f_index_remove_note(FIndex *index, const char *note_id, GError **error) {
  if (index == NULL || !index->ready) {
    return true;
  }
  return delete_note_rows(index, note_id, error);
}

bool f_index_rebuild(FIndex *index, FVault *vault, GError **error) {
  if (index == NULL || !index->ready) {
    g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "índice no disponible");
    return false;
  }
  if (!exec_sql(index->db, "BEGIN IMMEDIATE;", error)) {
    return false;
  }
  if (!exec_sql(index->db, "DELETE FROM notes; DELETE FROM notes_fts;", error)) {
    exec_sql(index->db, "ROLLBACK;", NULL);
    return false;
  }
  GPtrArray *books = f_vault_list_books(vault, error);
  bool ok = true;
  for (guint b = 0; b < books->len && ok; b++) {
    FBook *book = g_ptr_array_index(books, b);
    char *notes_dir = f_book_notes_dir(book);
    GDir *dir = g_dir_open(notes_dir, 0, NULL);
    if (dir != NULL) {
      const char *name = NULL;
      while ((name = g_dir_read_name(dir)) != NULL && ok) {
        if (!g_str_has_suffix(name, ".json") || name[0] == '.') {
          continue;
        }
        const char *underscore = strchr(name, '_');
        if (underscore == NULL) {
          continue;
        }
        char *order_key = g_strndup(name, (gsize)(underscore - name));
        char *path = g_build_filename(notes_dir, name, NULL);
        char *bytes = NULL;
        gsize length = 0;
        if (g_file_get_contents(path, &bytes, &length, NULL)) {
          GError *local = NULL;
          FNote *note = f_note_parse(bytes, (gssize)length, &local);
          if (note != NULL) {
            ok = insert_note_rows(index, book->id, path, order_key, note, error);
            f_note_free(note);
          } else {
            g_clear_error(&local);
          }
          g_free(bytes);
        }
        g_free(path);
        g_free(order_key);
      }
      g_dir_close(dir);
    }
    g_free(notes_dir);
  }
  g_ptr_array_unref(books);
  if (ok) {
    char *now = f_time_now_utc();
    sqlite3_stmt *statement = NULL;
    if (prepare(index->db,
                "INSERT OR REPLACE INTO meta(key,value) VALUES('rebuilt_at',?);",
                &statement, error)) {
      sqlite3_bind_text(statement, 1, now, -1, SQLITE_TRANSIENT);
      if (sqlite3_step(statement) != SQLITE_DONE) {
        ok = false;
      }
      sqlite3_finalize(statement);
    } else {
      ok = false;
    }
    g_free(now);
  }
  if (ok) {
    ok = exec_sql(index->db, "COMMIT;", error);
  }
  if (!ok) {
    exec_sql(index->db, "ROLLBACK;", NULL);
  }
  return ok;
}

static char *build_match_query(const char *query) {
  if (query == NULL) {
    return NULL;
  }
  char **tokens = g_strsplit_set(query, " \t\n\r", -1);
  GString *match = g_string_new(NULL);
  for (char **token = tokens; *token != NULL; token++) {
    char *trimmed = g_strstrip(*token);
    if (*trimmed == '\0') {
      continue;
    }
    if (match->len > 0) {
      g_string_append_c(match, ' ');
    }
    g_string_append_c(match, '"');
    for (const char *p = trimmed; *p != '\0'; p++) {
      if (*p == '"') {
        g_string_append(match, "\"\"");
      } else {
        g_string_append_c(match, *p);
      }
    }
    g_string_append(match, "\"*");
  }
  g_strfreev(tokens);
  if (match->len == 0) {
    g_string_free(match, TRUE);
    return NULL;
  }
  return g_string_free(match, FALSE);
}

GPtrArray *f_index_search(FIndex *index, const char *query, guint limit) {
  GPtrArray *hits = g_ptr_array_new_with_free_func((GDestroyNotify)f_search_hit_free);
  if (index == NULL || !index->ready) {
    return hits;
  }
  char *match = build_match_query(query);
  if (match == NULL) {
    return hits;
  }
  sqlite3_stmt *statement = NULL;
  const char *sql =
      "SELECT n.id, n.book_id, n.path, n.title,"
      " snippet(notes_fts, 2, '«', '»', '…', 12), n.updated_at"
      " FROM notes_fts f JOIN notes n ON n.id = f.id"
      " WHERE notes_fts MATCH ? ORDER BY rank LIMIT ?;";
  if (sqlite3_prepare_v2(index->db, sql, -1, &statement, NULL) == SQLITE_OK) {
    sqlite3_bind_text(statement, 1, match, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(statement, 2, limit == 0 ? 100 : (int)limit);
    while (sqlite3_step(statement) == SQLITE_ROW) {
      FSearchHit *hit = g_new0(FSearchHit, 1);
      hit->note_id = g_strdup((const char *)sqlite3_column_text(statement, 0));
      hit->book_id = g_strdup((const char *)sqlite3_column_text(statement, 1));
      hit->path = g_strdup((const char *)sqlite3_column_text(statement, 2));
      hit->title = g_strdup((const char *)sqlite3_column_text(statement, 3));
      hit->snippet = g_strdup((const char *)sqlite3_column_text(statement, 4));
      hit->updated_at = g_strdup((const char *)sqlite3_column_text(statement, 5));
      g_ptr_array_add(hits, hit);
    }
  }
  sqlite3_finalize(statement);
  g_free(match);
  return hits;
}
