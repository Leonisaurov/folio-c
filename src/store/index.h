#pragma once

#include <glib.h>
#include <stdbool.h>

#include "core/model.h"
#include "store/vault.h"

/* Reconstructible SQLite/FTS5 index. The JSON vault is always the source of
 * truth: losing or corrupting this file only costs a rebuild. */

typedef struct FIndex FIndex;

typedef struct {
  char *note_id;
  char *book_id;
  char *path;
  char *title;
  char *snippet;
  char *updated_at;
} FSearchHit;

void f_search_hit_free(FSearchHit *hit);

FIndex *f_index_open(const char *path, GError **error);
void f_index_close(FIndex *index);

bool f_index_rebuild(FIndex *index, FVault *vault, GError **error);
bool f_index_upsert_note(FIndex *index, const char *book_id, const char *path,
                         const char *order_key, const FNote *note,
                         GError **error);
bool f_index_remove_note(FIndex *index, const char *note_id, GError **error);

/* Returns FSearchHit*; empty when the query has no usable tokens. */
GPtrArray *f_index_search(FIndex *index, const char *query, guint limit);

bool f_index_is_ready(const FIndex *index);
bool f_index_is_empty(FIndex *index);
