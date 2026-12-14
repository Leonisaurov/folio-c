#include <gtk/gtk.h>

#include "core/model.h"
#include "store/repository.h"
#include "store/vault.h"
#include "ui/canvas.h"
#include "ui/editor.h"

/* Canvas operations on a real widget and a real vault: selection, alignment,
 * zoom, undo/redo, deletion, and persistence of every block kind. */

static FBlock *find_block(FNote *note, const char *id) {
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    if (strcmp(block->id, id) == 0) {
      return block;
    }
  }
  return NULL;
}

/* Finds the first widget in the subtree satisfying `pred`. */
static GtkWidget *find_widget(GtkWidget *root,
                              bool (*pred)(GtkWidget *, gpointer),
                              gpointer data) {
  if (pred(root, data)) {
    return root;
  }
  for (GtkWidget *child = gtk_widget_get_first_child(root); child != NULL;
       child = gtk_widget_get_next_sibling(child)) {
    GtkWidget *found = find_widget(child, pred, data);
    if (found != NULL) {
      return found;
    }
  }
  return NULL;
}

static bool is_entry_widget(GtkWidget *widget, gpointer data) {
  (void)data;
  return GTK_IS_EDITABLE(widget);
}

static bool is_text_view(GtkWidget *widget, gpointer data) {
  (void)data;
  return GTK_IS_TEXT_VIEW(widget);
}

static bool button_label_is(GtkWidget *widget, gpointer data) {
  return GTK_IS_BUTTON(widget) &&
         g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)),
                   (const char *)data) == 0;
}

static bool is_red_swatch(GtkWidget *widget, gpointer data) {
  (void)data;
  return GTK_IS_BUTTON(widget) &&
         GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "folio-hex")) == 1;
}

static void pump_frames(int count) {
  for (int i = 0; i < count; i++) {
    while (g_main_context_pending(NULL)) {
      g_main_context_iteration(NULL, FALSE);
    }
    g_usleep(5000);
  }
}

static void test_fit_all_includes_free_blocks(void) {
  FNote *note = f_note_new("Encuadre global");
  FDocumentRegion *region = f_document_region_new(-240.0, -120.0, 480.0);
  FBlock *flow = f_block_text("Documento principal");
  g_ptr_array_add(region->block_ids, g_strdup(flow->id));
  g_ptr_array_add(note->blocks, flow);
  g_ptr_array_add(note->regions, region);
  FBlock *free = f_block_text("Objeto libre");
  f_placement_clear(&free->placement);
  free->placement = f_placement_free(1380.0, -420.0, 320.0, 144.0);
  g_ptr_array_add(note->blocks, free);

  FCanvas *canvas = f_canvas_new();
  f_canvas_set_note(canvas, note);
  GtkWidget *window = gtk_window_new();
  gtk_window_set_default_size(GTK_WINDOW(window), 900, 700);
  gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(canvas));
  gtk_window_present(GTK_WINDOW(window));
  pump_frames(8);
  f_canvas_fit_all(canvas);
  pump_frames(2);

  int width = gtk_widget_get_width(GTK_WIDGET(canvas));
  int height = gtk_widget_get_height(GTK_WIDGET(canvas));
  double zoom = 0.0;
  double offset_x = 0.0;
  double offset_y = 0.0;
  f_canvas_view(canvas, &zoom, &offset_x, &offset_y);
  g_assert_cmpint(width, >, 0);
  g_assert_cmpint(height, >, 0);
  g_assert_cmpfloat(zoom, >, 0.0);
  g_assert_cmpfloat(offset_x, <=, free->placement.x);
  g_assert_cmpfloat(offset_x + width / zoom, >=,
                    free->placement.x + free->placement.w);
  g_assert_cmpfloat(offset_y, <=, free->placement.y);
  g_assert_cmpfloat(offset_y + height / zoom, >=,
                    free->placement.y + free->placement.h);

  f_canvas_set_note(canvas, NULL);
  gtk_window_destroy(GTK_WINDOW(window));
  f_note_free(note);
}

static void test_composed_editor_hides_pixels_not_text(void) {
  FBlock *block = f_block_text("Texto visible continúa");
  FEditor *editor = f_editor_new(NULL, NULL);
  GtkWidget *scroll = f_editor_widget(editor);
  GtkWidget *toolbar = f_editor_toolbar_widget(editor);
  GtkWidget *window = gtk_window_new();
  GtkWidget *host = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_default_size(GTK_WINDOW(window), 480, 200);
  gtk_window_set_child(GTK_WINDOW(window), host);
  gtk_box_append(GTK_BOX(host), toolbar);
  gtk_box_append(GTK_BOX(host), scroll);
  gtk_window_present(GTK_WINDOW(window));
  pump_frames(2);
  f_editor_begin(editor, block, 1.0);
  f_editor_set_composed_preview(editor, true);

  GtkWidget *view =
      gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
  GtkTextIter start;
  GtkTextIter end;
  gtk_text_buffer_get_bounds(buffer, &start, &end);
  char *visual = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
  char *logical = gtk_text_buffer_get_text(buffer, &start, &end, TRUE);
  g_assert_cmpstr(visual, ==, "");
  g_assert_cmpstr(logical, ==, "Texto visible continúa");
  g_assert_cmpuint(f_editor_word_count(editor), ==, 3);
  g_free(visual);
  g_free(logical);

  gtk_text_buffer_get_end_iter(buffer, &end);
  gtk_text_buffer_insert(buffer, &end, " texto", -1);
  g_assert_cmpuint(f_editor_word_count(editor), ==, 4);
  FTextContent *collected = f_editor_collect(editor);
  g_assert_nonnull(collected);
  char *plain = f_text_content_plain_text(collected);
  g_assert_cmpstr(plain, ==, "Texto visible continúa texto");
  g_free(plain);
  f_text_content_free(collected);
  g_free(collected);

  f_editor_set_composed_preview(editor, false);
  gtk_text_buffer_get_bounds(buffer, &start, &end);
  visual = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
  g_assert_cmpstr(visual, ==, "Texto visible continúa texto");
  g_free(visual);
  f_editor_cancel(editor);
  f_editor_free(editor);
  gtk_window_destroy(GTK_WINDOW(window));
  f_block_free(block);
}

int main(int argc, char **argv) {
  gtk_init();
  test_composed_editor_hides_pixels_not_text();
  test_fit_all_includes_free_blocks();
  GError *error = NULL;
  char *dir = g_dir_make_tmp("folio-canvas-XXXXXX", &error);
  g_assert_no_error(error);
  g_assert_nonnull(dir);
  FVault *vault = f_vault_init(dir, "Canvas", &error);
  g_assert_no_error(error);
  FBook *book = f_vault_create_book(vault, "Ops", "manual", NULL, NULL, &error);
  g_assert_no_error(error);
  char *book_id = g_strdup(book->id);
  f_book_free(book);
  f_vault_free(vault);

  FRepository *repository = f_repository_open(dir, &error);
  g_assert_no_error(error);
  FNote *created =
      f_repository_create_note(repository, book_id, "Operaciones", &error);
  g_assert_no_error(error);
  char *note_id = g_strdup(created->id);
  f_note_free(created);
  FNote *note = f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  g_assert_cmpuint(note->regions->len, ==, 1);
  FDocumentRegion *document = g_ptr_array_index(note->regions, 0);
  g_assert_cmpuint(document->block_ids->len, ==, 1);
  double original_region_width = document->width;

  FCanvas *canvas = f_canvas_new();
  f_canvas_set_note(canvas, note);
  g_assert_true(f_canvas_adjust_document_width(canvas, 80.0));
  document = g_ptr_array_index(note->regions, 0);
  g_assert_cmpfloat(document->width, ==, original_region_width + 80.0);
  g_assert_cmpfloat(note->layout.flow_width, ==,
                    original_region_width + 80.0 - 48.0);
  f_canvas_undo(canvas);
  document = g_ptr_array_index(note->regions, 0);
  g_assert_cmpfloat(document->width, ==, original_region_width);
  f_canvas_redo(canvas);
  document = g_ptr_array_index(note->regions, 0);
  g_assert_cmpfloat(document->width, ==, original_region_width + 80.0);
  f_canvas_undo(canvas);
  document = g_ptr_array_index(note->regions, 0);
  FBlock *original_region_text =
      find_block(note, g_ptr_array_index(document->block_ids, 0));
  FBlock *source_region_image = f_block_new("image");
  source_region_image->has_composition = true;
  source_region_image->composition.mode = F_COMPOSITION_FLOAT_RIGHT;
  source_region_image->composition.position = F_COMPOSITION_RELATIVE;
  source_region_image->composition.layer = F_COMPOSITION_NORMAL;
  source_region_image->composition.has_anchor = true;
  source_region_image->composition.anchor.block_id =
      g_strdup(original_region_text->id);
  source_region_image->composition.anchor.extra = json_object_new_object();
  source_region_image->composition.extra = json_object_new_object();
  source_region_image->composition.width = 160.0;
  source_region_image->composition.height = 96.0;
  source_region_image->composition.min_width = 80.0;
  source_region_image->composition.min_height = 48.0;
  source_region_image->composition.exclusion_margin = 8.0;
  g_ptr_array_add(document->block_ids, g_strdup(source_region_image->id));
  g_ptr_array_add(note->blocks, source_region_image);
  GPtrArray *source_group_members = g_ptr_array_new();
  g_ptr_array_add(source_group_members, original_region_text->id);
  g_ptr_array_add(source_group_members, source_region_image->id);
  char *source_group_id = f_note_create_group(note, source_group_members);
  g_ptr_array_unref(source_group_members);
  g_assert_nonnull(source_group_id);
  FDocumentRegion *second_region =
      f_document_region_new(920.0, -180.0, 560.0);
  FBlock *second_region_text = f_block_text("Documento espacial dos");
  char *second_region_text_id = g_strdup(second_region_text->id);
  g_ptr_array_add(second_region->block_ids,
                  g_strdup(second_region_text->id));
  g_ptr_array_add(note->blocks, second_region_text);
  g_ptr_array_add(note->regions, second_region);
  f_canvas_set_note(canvas, note);
  double first_region_width = document->width;
  double second_region_width = second_region->width;
  g_assert_cmpfloat(second_region->x, ==, 920.0);
  g_assert_cmpfloat(second_region->y, ==, -180.0);
  FDocumentRegion *main_region = g_ptr_array_index(note->regions, 0);
  g_assert_true(f_canvas_navigate_region(canvas, 1));
  g_assert_true(f_canvas_align_active_region_y(canvas));
  g_assert_cmpfloat(second_region->y, ==, main_region->y);
  g_assert_true(f_canvas_align_active_region_x(canvas));
  g_assert_cmpfloat(second_region->x, ==, main_region->x);
  g_assert_cmpfloat(main_region->x, ==, 0.0);
  g_assert_true(f_canvas_navigate_region(canvas, -1));
  g_assert_true(f_canvas_adjust_document_width(canvas, 80.0));
  g_assert_cmpfloat(document->width, ==, first_region_width + 80.0);
  g_assert_cmpfloat(second_region->width, ==, second_region_width);
  g_assert_true(f_canvas_duplicate_active_document_region(canvas));
  g_assert_cmpuint(note->regions->len, ==, 3);
  FDocumentRegion *duplicate_region = g_ptr_array_index(note->regions, 2);
  FBlock *duplicate_region_text =
      find_block(note, g_ptr_array_index(duplicate_region->block_ids, 0));
  FBlock *duplicate_image =
      find_block(note, g_ptr_array_index(duplicate_region->block_ids, 1));
  g_assert_cmpstr(duplicate_region->id, !=, document->id);
  g_assert_cmpfloat(duplicate_region->x,
                    >=, document->x + document->width + 96.0);
  g_assert_cmpfloat(duplicate_region->y, ==, document->y);
  g_assert_cmpstr(g_ptr_array_index(duplicate_region->block_ids, 0), !=,
                  g_ptr_array_index(document->block_ids, 0));
  g_assert_cmpstr(duplicate_region_text->id, !=, original_region_text->id);
  g_assert_cmpint(duplicate_image->kind, ==, F_BLOCK_IMAGE);
  g_assert_cmpstr(duplicate_image->id, !=, source_region_image->id);
  g_assert_cmpstr(duplicate_image->composition.anchor.block_id, ==,
                  duplicate_region_text->id);
  g_assert_cmpstr(duplicate_image->composition.anchor.block_id, !=,
                  original_region_text->id);
  FGroup *duplicate_group =
      f_note_group_for_block(note, duplicate_region_text->id);
  FGroup *original_group = f_note_group_for_block(note,
                                                 original_region_text->id);
  g_assert_nonnull(duplicate_group);
  g_assert_nonnull(original_group);
  g_assert_cmpstr(duplicate_group->id, !=, source_group_id);
  g_assert_cmpuint(duplicate_group->block_ids->len, ==, 2);
  g_assert_cmpstr(g_ptr_array_index(duplicate_group->block_ids, 0), !=,
                  original_region_text->id);
  char *duplicate_text = f_block_plain_text(duplicate_region_text);
  char *original_text = f_block_plain_text(original_region_text);
  g_assert_cmpstr(duplicate_text, ==, original_text);
  g_free(duplicate_text);
  g_free(original_text);
  g_assert_true(f_canvas_delete_active_document_region(canvas));
  g_assert_cmpuint(note->regions->len, ==, 2);
  g_assert_cmpuint(note->groups->len, ==, 1);
  g_assert_true(f_canvas_can_undo(canvas));
  f_canvas_undo(canvas);
  g_assert_cmpuint(note->regions->len, ==, 3);
  g_assert_cmpuint(note->groups->len, ==, 2);
  f_canvas_redo(canvas);
  g_assert_cmpuint(note->regions->len, ==, 2);
  g_assert_cmpuint(note->groups->len, ==, 1);
  (void)f_canvas_active_document_region(canvas);
  second_region = g_ptr_array_index(note->regions, 1);
  g_assert_true(f_canvas_navigate_region(canvas, 1));
  g_assert_cmpstr(f_canvas_active_document_region(canvas)->id, ==,
                  second_region->id);
  g_assert_true(f_canvas_navigate_region(canvas, -1));
  main_region = g_ptr_array_index(note->regions, 0);
  g_assert_cmpstr(f_canvas_active_document_region(canvas)->id, ==,
                  main_region->id);
  g_assert_true(f_canvas_fit_main_region(canvas));
  f_canvas_fit_all(canvas);
  double region_zoom = 0.0;
  double region_x = 0.0;
  double region_y = 0.0;
  f_canvas_view(canvas, &region_zoom, &region_x, &region_y);
  g_assert_true(isfinite(region_zoom) && region_zoom > 0.0);
  g_assert_true(isfinite(region_x) && isfinite(region_y));
  g_assert_true(f_canvas_create_free_text(canvas, 1380.0, -420.0));
  FBlock *free_text = g_ptr_array_index(note->blocks, note->blocks->len - 1);
  g_assert_cmpint(free_text->placement.kind, ==, F_PLACEMENT_FREE);
  g_assert_null(f_note_region_for_block(note, free_text->id));
  g_assert_cmpfloat(free_text->placement.x, ==, 1380.0);
  g_assert_cmpfloat(free_text->placement.y, ==, -420.0);
  g_ptr_array_remove_index(note->regions, 1);
  FBlock *remaining_second_text = find_block(note, second_region_text_id);
  guint remaining_second_text_index = 0;
  g_assert_true(g_ptr_array_find(note->blocks, remaining_second_text,
                                 &remaining_second_text_index));
  g_ptr_array_remove_index(note->blocks, remaining_second_text_index);
  f_canvas_set_note(canvas, note);
  document = g_ptr_array_index(note->regions, 0);
  g_assert_true(f_note_remove_group(note, source_group_id));
  g_free(source_group_id);
  g_free(second_region_text_id);
  /* The note starts with an empty block; this test wants a known set. */
  g_ptr_array_set_size(note->blocks, 0);
  g_ptr_array_set_size(document->block_ids, 0);

  FBlock *text = f_block_text("texto uno");
  f_placement_clear(&text->placement);
  text->placement = f_placement_free(10, 10, 200, 90);
  char *text_id = g_strdup(text->id);
  f_canvas_add_block(canvas, text);

  FBlock *table = f_block_new("table");
  table->content.table = *f_table_new(2, 2);
  f_table_set_cell(&table->content.table, 0, 0, "a1");
  f_table_set_cell(&table->content.table, 1, 1, "b2");
  f_placement_clear(&table->placement);
  table->placement = f_placement_free(300, 10, 240, 120);
  char *table_id = g_strdup(table->id);
  f_canvas_add_block(canvas, table);

  FBlock *drawing = f_block_new("drawing");
  FStroke *stroke = f_stroke_new("pen", "#112233", 2.5);
  f_stroke_add_point(stroke, 1, 2, 1.0, 0, 2);
  f_stroke_add_point(stroke, 30, 40, 1.0, 0, 2);
  g_ptr_array_add(drawing->content.drawing.strokes, stroke);
  f_placement_clear(&drawing->placement);
  drawing->placement = f_placement_free(10, 200, 220, 140);
  char *drawing_id = g_strdup(drawing->id);
  f_canvas_add_block(canvas, drawing);

  g_assert_cmpuint(note->blocks->len, ==, 3);
  f_canvas_select_all(canvas);
  GPtrArray *selected = f_canvas_selected_ids(canvas);
  g_assert_cmpuint(selected->len, ==, 3);
  g_ptr_array_unref(selected);
  g_assert_true(f_canvas_fit_selection(canvas));
  f_canvas_view(canvas, &region_zoom, &region_x, &region_y);
  g_assert_true(isfinite(region_zoom) && region_zoom > 0.0);

  /* Alignment moves free blocks and can be undone. */
  f_canvas_align_selection(canvas, F_ALIGN_LEFT);
  FBlock *table_block = find_block(note, table_id);
  double aligned_x = table_block->placement.x;
  g_assert_cmpfloat(table_block->placement.x, ==, 10);
  f_canvas_push_undo(canvas);
  f_canvas_align_selection(canvas, F_ALIGN_RIGHT);
  g_assert_cmpfloat(find_block(note, text_id)->placement.x, >, aligned_x);
  f_canvas_undo(canvas);
  g_assert_cmpfloat(find_block(note, text_id)->placement.x, ==, aligned_x);

  /* Zoom is clamped to the supported range and restored. */
  f_canvas_set_zoom(canvas, 2.0);
  g_assert_cmpfloat(f_canvas_zoom(canvas), ==, 2.0);
  f_canvas_set_zoom(canvas, 0.01);
  g_assert_cmpfloat(f_canvas_zoom(canvas), >=, 0.25);
  double zoom = 0;
  double offset_x = 0;
  double offset_y = 0;
  f_canvas_view(canvas, &zoom, &offset_x, &offset_y);
  f_canvas_restore_view(canvas, 1.0, 0, 0);
  g_assert_cmpfloat(f_canvas_zoom(canvas), ==, 1.0);
  (void)zoom;
  (void)offset_x;
  (void)offset_y;

  /* Deleting the selection is undoable and redoable. */
  f_canvas_select(canvas, table_id);
  f_canvas_delete_selection(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 2);
  g_assert_true(f_canvas_can_undo(canvas));
  f_canvas_undo(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 3);
  g_assert_true(f_canvas_can_redo(canvas));
  f_canvas_redo(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 2);
  f_canvas_undo(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 3);

  /* Everything survives a save and reload through the vault. */
  g_assert_true(f_repository_save_note(repository, book_id, note, &error));
  g_assert_no_error(error);
  FNote *reloaded =
      f_repository_load_note(repository, book_id, note_id, &error);
  g_assert_no_error(error);
  g_assert_nonnull(reloaded);
  g_assert_cmpuint(reloaded->blocks->len, ==, 3);
  bool saw_table = false;
  bool saw_drawing = false;
  bool saw_text = false;
  for (guint i = 0; i < reloaded->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(reloaded->blocks, i);
    if (block->kind == F_BLOCK_TABLE) {
      saw_table = true;
      FTableCell *cell = f_table_cell(&block->content.table, 1, 1);
      g_assert_nonnull(cell);
      char *plain = f_paragraph_plain_text(g_ptr_array_index(cell->paragraphs, 0));
      g_assert_cmpstr(plain, ==, "b2");
      g_free(plain);
    } else if (block->kind == F_BLOCK_DRAWING) {
      saw_drawing = true;
      g_assert_cmpuint(block->content.drawing.strokes->len, ==, 1);
      FStroke *first =
          g_ptr_array_index(block->content.drawing.strokes, 0);
      g_assert_cmpuint(first->points->len, ==, 2);
      g_assert_cmpstr(first->color, ==, "#112233");
    } else if (block->kind == F_BLOCK_TEXT) {
      saw_text = true;
      char *plain = f_text_content_plain_text(&block->content.text);
      g_assert_nonnull(strstr(plain, "texto uno"));
      g_free(plain);
    }
  }
  g_assert_true(saw_table);
  g_assert_true(saw_drawing);
  g_assert_true(saw_text);

  /* Duplicating a whole group mirrors it as a new independent group with
   * fresh ids; undo/redo and ungrouping behave per group. */
  f_canvas_select_all(canvas);
  g_assert_true(f_canvas_group_selection(canvas));
  g_assert_cmpuint(note->groups->len, ==, 1);
  char *orig_gid =
      g_strdup(((FGroup *)g_ptr_array_index(note->groups, 0))->id);
  f_canvas_duplicate_selection(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 6);
  g_assert_cmpuint(note->groups->len, ==, 2);
  FGroup *mirror = g_ptr_array_index(note->groups, 1);
  g_assert_cmpstr(mirror->id, !=, orig_gid);
  g_assert_cmpuint(mirror->block_ids->len, ==, 3);
  for (guint i = 0; i < mirror->block_ids->len; i++) {
    const char *copy_id = g_ptr_array_index(mirror->block_ids, i);
    g_assert_nonnull(f_note_block_by_id(note, copy_id));
    g_assert_cmpstr(copy_id, !=, text_id);
    g_assert_cmpstr(copy_id, !=, table_id);
    g_assert_cmpstr(copy_id, !=, drawing_id);
  }
  char *mirror_member0 = g_strdup(g_ptr_array_index(mirror->block_ids, 0));
  f_canvas_undo(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 3);
  g_assert_cmpuint(note->groups->len, ==, 1);
  f_canvas_redo(canvas);
  g_assert_cmpuint(note->blocks->len, ==, 6);
  g_assert_cmpuint(note->groups->len, ==, 2);
  /* Selecting a copy expands to the mirror group; ungrouping removes only
   * that group, then the original group is ungrouped too (a11y below). */
  f_canvas_select(canvas, mirror_member0);
  g_assert_true(f_canvas_selection_is_group(canvas));
  g_assert_true(f_canvas_ungroup_selection(canvas));
  g_assert_cmpuint(note->groups->len, ==, 1);
  f_canvas_select(canvas, text_id);
  g_assert_true(f_canvas_selection_is_group(canvas));
  g_assert_true(f_canvas_ungroup_selection(canvas));
  g_assert_cmpuint(note->groups->len, ==, 0);
  g_free(mirror_member0);
  g_free(orig_gid);

  f_note_free(reloaded);

  /* Deleting an anchor keeps its unselected composition object as a free
   * object at its last laid-out geometry instead of leaving a dangling ref. */
  FNote *anchor_note = f_note_new("Anclaje");
  FBlock *anchor_text = f_block_text("Texto con anclaje.");
  FBlock *anchored_image = f_block_new("image");
  anchored_image->has_composition = true;
  anchored_image->composition.mode = F_COMPOSITION_FLOAT_RIGHT;
  anchored_image->composition.position = F_COMPOSITION_RELATIVE;
  anchored_image->composition.has_anchor = true;
  anchored_image->composition.anchor.block_id = g_strdup(anchor_text->id);
  anchored_image->composition.width = 120.0;
  anchored_image->composition.height = 90.0;
  anchored_image->composition.extra = json_object_new_object();
  json_object_object_add(anchored_image->composition.extra, "future_field",
                         json_object_new_string("retained"));
  anchored_image->composition.anchor.extra = json_object_new_object();
  json_object_object_add(anchored_image->composition.anchor.extra,
                         "future_anchor_field",
                         json_object_new_string("retained"));
  g_ptr_array_add(anchor_note->blocks, anchor_text);
  g_ptr_array_add(anchor_note->blocks, anchored_image);
  f_canvas_set_note(canvas, anchor_note);
  f_canvas_select(canvas, anchored_image->id);
  json_object *extra_value = NULL;
  g_assert_true(f_canvas_set_composition_mode(canvas, F_COMPOSITION_FREE));
  g_assert_cmpint(anchored_image->composition.mode, ==, F_COMPOSITION_FREE);
  g_assert_cmpint(anchored_image->composition.position, ==,
                  F_COMPOSITION_ABSOLUTE);
  g_assert_true(anchored_image->composition.has_anchor);
  g_assert_true(json_object_object_get_ex(anchored_image->composition.extra,
                                          "future_field", &extra_value));
  g_assert_true(f_canvas_set_composition_mode(canvas,
                                               F_COMPOSITION_FLOAT_RIGHT));
  g_assert_true(
      f_canvas_set_composition_mode(canvas, F_COMPOSITION_FULL_WIDTH));
  g_assert_true(anchored_image->composition.has_anchor);
  g_assert_true(json_object_object_get_ex(anchored_image->composition.extra,
                                          "future_field", &extra_value));
  g_assert_cmpstr(json_object_get_string(extra_value), ==, "retained");
  g_assert_true(json_object_object_get_ex(
      anchored_image->composition.anchor.extra, "future_anchor_field",
      &extra_value));
  g_assert_cmpstr(json_object_get_string(extra_value), ==, "retained");
  g_assert_true(
      f_canvas_set_composition_mode(canvas, F_COMPOSITION_FLOAT_RIGHT));
  f_canvas_select(canvas, anchor_text->id);
  f_canvas_delete_selection(canvas);
  g_assert_cmpuint(anchor_note->blocks->len, ==, 1);
  g_assert_cmpint(anchored_image->composition.mode, ==, F_COMPOSITION_FREE);
  g_assert_false(anchored_image->composition.has_anchor);
  g_assert_cmpint(anchored_image->placement.kind, ==, F_PLACEMENT_FREE);
  g_assert_cmpfloat(anchored_image->placement.w, ==, 120.0);
  g_assert_cmpfloat(anchored_image->placement.h, ==, 90.0);
  g_assert_true(json_object_object_get_ex(anchored_image->composition.extra,
                                          "future_field", &extra_value));
  g_assert_cmpstr(json_object_get_string(extra_value), ==, "retained");
  f_canvas_undo(canvas);
  g_assert_cmpuint(anchor_note->blocks->len, ==, 2);
  FBlock *restored_image = g_ptr_array_index(anchor_note->blocks, 1);
  g_assert_true(restored_image->composition.has_anchor);
  g_assert_true(json_object_object_get_ex(
      restored_image->composition.anchor.extra, "future_anchor_field",
      &extra_value));
  g_assert_cmpstr(json_object_get_string(extra_value), ==, "retained");
  f_canvas_set_note(canvas, NULL);
  f_note_free(anchor_note);

  /* The per-block accessible mirror is real: a list with one row per visible
   * block, activatable from assistive technology. */
  f_canvas_set_note(canvas, note);
  GtkWidget *window = gtk_window_new();
  gtk_window_set_default_size(GTK_WINDOW(window), 900, 700);
  gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(canvas));
  gtk_window_present(GTK_WINDOW(window));
  GtkWidget *a11y_list = NULL;
  guint a11y_rows = 0;
  for (int i = 0; i < 400 && a11y_rows < 3; i++) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(5000);
    if (a11y_list == NULL) {
      for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(canvas));
           child != NULL; child = gtk_widget_get_next_sibling(child)) {
        if (!GTK_IS_OVERLAY(child)) {
          continue;
        }
        for (GtkWidget *overlay_child = gtk_widget_get_first_child(child);
             overlay_child != NULL;
             overlay_child = gtk_widget_get_next_sibling(overlay_child)) {
          if (GTK_IS_LIST_BOX(overlay_child)) {
            a11y_list = overlay_child;
            break;
          }
        }
      }
    }
    if (a11y_list != NULL) {
      a11y_rows = 0;
      for (GtkWidget *row = gtk_widget_get_first_child(a11y_list);
           row != NULL; row = gtk_widget_get_next_sibling(row)) {
        a11y_rows++;
      }
    }
  }
  g_assert_nonnull(a11y_list);
  g_assert_cmpuint(a11y_rows, >=, 3);
  g_signal_emit_by_name(a11y_list, "row-activated",
                        gtk_widget_get_first_child(a11y_list));
  GPtrArray *a11y_selected = f_canvas_selected_ids(canvas);
  g_assert_cmpuint(a11y_selected->len, ==, 1);
  g_ptr_array_unref(a11y_selected);

  /* Rich-text editing through the real widgets: select all in the inline
   * editor, apply red via the color swatch and a link via the popover
   * entry, then insert a character inside the styled range. Link and
   * color must survive the commit in the model. */
  f_canvas_begin_edit(canvas, text_id);
  pump_frames(10);
  GtkWidget *text_view =
      find_widget(GTK_WIDGET(canvas), is_text_view, NULL);
  g_assert_nonnull(text_view);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
  {
    GtkTextIter sel_start;
    GtkTextIter sel_end;
    gtk_text_buffer_get_bounds(buffer, &sel_start, &sel_end);
    gtk_text_buffer_select_range(buffer, &sel_start, &sel_end);
  }
  GtkWidget *red = find_widget(GTK_WIDGET(canvas), is_red_swatch, NULL);
  g_assert_nonnull(red);
  g_signal_emit_by_name(red, "clicked");
  GtkWidget *entry = find_widget(GTK_WIDGET(canvas), is_entry_widget, NULL);
  g_assert_nonnull(entry);
  gtk_editable_set_text(GTK_EDITABLE(entry), "https://example.org/docs");
  GtkWidget *apply = find_widget(GTK_WIDGET(canvas), button_label_is,
                                 "Aplicar enlace");
  g_assert_nonnull(apply);
  g_signal_emit_by_name(apply, "clicked");
  /* Insert inside the styled range, then commit. */
  GtkTextIter insert_at;
  gtk_text_buffer_get_start_iter(buffer, &insert_at);
  gtk_text_iter_forward_chars(&insert_at, 2);
  gtk_text_buffer_place_cursor(buffer, &insert_at);
  gtk_text_buffer_insert_at_cursor(buffer, "X", -1);
  size_t saved_words = f_note_word_count(note);
  size_t live_words = f_canvas_word_count(canvas);
  gtk_text_buffer_get_end_iter(buffer, &insert_at);
  gtk_text_buffer_insert(buffer, &insert_at, " liveword", -1);
  g_assert_cmpuint(f_canvas_word_count(canvas), ==, live_words + 1);
  g_assert_cmpuint(f_note_word_count(note), ==, saved_words);
  f_canvas_commit_edit(canvas);
  g_assert_cmpuint(f_canvas_word_count(canvas), ==, saved_words + 1);
  pump_frames(5);
  {
    FBlock *text_block = find_block(note, text_id);
    g_assert_nonnull(text_block);
    bool saw_link = false, saw_color = false, saw_x = false;
    for (guint p = 0; p < text_block->content.text.paragraphs->len; p++) {
      FParagraph *pg =
          g_ptr_array_index(text_block->content.text.paragraphs, p);
      for (guint s = 0; s < pg->spans->len; s++) {
        FSpan *span = g_ptr_array_index(pg->spans, s);
        saw_link = saw_link || (span->link != NULL &&
                                strcmp(span->link, "https://example.org/docs") == 0);
        saw_color = saw_color ||
                    (span->color != NULL && strcmp(span->color, "#e01b24") == 0);
        saw_x = saw_x || strstr(span->text, "X") != NULL;
      }
    }
    g_assert_true(saw_color);
    g_assert_true(saw_link);
    g_assert_true(saw_x);
  }

  FNote *container_note = f_note_new("Layouts del canvas");
  FBlock *container_text = f_block_text("Texto dentro");
  FBlock *container_image = f_block_new("image");
  f_placement_clear(&container_text->placement);
  container_text->placement = f_placement_free(80.0, 60.0, 140.0, 54.0);
  f_placement_clear(&container_image->placement);
  container_image->placement = f_placement_free(250.0, 70.0, 120.0, 90.0);
  FDocumentRegion *container_region =
      f_document_region_new(0.0, 0.0, 500.0);
  g_ptr_array_add(container_region->block_ids, g_strdup(container_text->id));
  g_ptr_array_add(container_region->block_ids, g_strdup(container_image->id));
  g_ptr_array_add(container_note->blocks, container_text);
  g_ptr_array_add(container_note->blocks, container_image);
  g_ptr_array_add(container_note->regions, container_region);
  f_canvas_set_note(canvas, container_note);
  f_canvas_select_all(canvas);
  g_assert_true(f_canvas_create_container(canvas, F_CONTAINER_HORIZONTAL,
                                          0.0, 0.0));
  g_assert_cmpuint(container_note->blocks->len, ==, 3);
  FBlock *container = g_ptr_array_index(container_note->blocks, 2);
  g_assert_cmpint(container->kind, ==, F_BLOCK_CONTAINER);
  g_assert_cmpuint(container->content.container.child_ids->len, ==, 2);
  g_assert_cmpstr(g_ptr_array_index(container->content.container.child_ids, 0),
                  ==, container_text->id);
  g_assert_cmpstr(g_ptr_array_index(container->content.container.child_ids, 1),
                  ==, container_image->id);
  GError *container_error = NULL;
  g_assert_true(
      f_note_validate_containers(container_note, &container_error));
  g_assert_no_error(container_error);

  g_assert_true(f_canvas_create_container(canvas, F_CONTAINER_SCROLL,
                                          0.0, 0.0));
  container = g_ptr_array_index(container_note->blocks, 2);
  g_assert_cmpint(container->content.container.flow, ==, F_CONTAINER_SCROLL);
  f_canvas_undo(canvas);
  container = g_ptr_array_index(container_note->blocks, 2);
  g_assert_cmpint(container->content.container.flow, ==,
                  F_CONTAINER_HORIZONTAL);
  f_canvas_redo(canvas);
  container = g_ptr_array_index(container_note->blocks, 2);
  g_assert_cmpint(container->content.container.flow, ==, F_CONTAINER_SCROLL);
  char *original_container_id = g_strdup(container->id);
  char *original_first_child =
      g_strdup(g_ptr_array_index(container->content.container.child_ids, 0));
  char *original_second_child =
      g_strdup(g_ptr_array_index(container->content.container.child_ids, 1));
  f_canvas_select(canvas, original_container_id);
  f_canvas_duplicate_selection(canvas);
  g_assert_cmpuint(container_note->blocks->len, ==, 6);
  GPtrArray *duplicated_selection = f_canvas_selected_ids(canvas);
  g_assert_cmpuint(duplicated_selection->len, ==, 1);
  char *duplicated_container_id =
      g_strdup(g_ptr_array_index(duplicated_selection, 0));
  g_ptr_array_unref(duplicated_selection);
  FBlock *duplicated_container =
      find_block(container_note, duplicated_container_id);
  g_assert_nonnull(duplicated_container);
  g_assert_cmpint(duplicated_container->kind, ==, F_BLOCK_CONTAINER);
  g_assert_cmpstr(duplicated_container->id, !=, original_container_id);
  g_assert_cmpuint(duplicated_container->content.container.child_ids->len, ==,
                   2);
  const char *duplicated_first_child =
      g_ptr_array_index(duplicated_container->content.container.child_ids, 0);
  const char *duplicated_second_child =
      g_ptr_array_index(duplicated_container->content.container.child_ids, 1);
  g_assert_cmpstr(duplicated_first_child, !=, original_first_child);
  g_assert_cmpstr(duplicated_second_child, !=, original_second_child);
  g_assert_nonnull(find_block(container_note, duplicated_first_child));
  g_assert_nonnull(find_block(container_note, duplicated_second_child));
  g_assert_true(
      f_note_validate_containers(container_note, &container_error));
  g_assert_no_error(container_error);
  container_region = g_ptr_array_index(container_note->regions, 0);
  g_assert_cmpuint(container_region->block_ids->len, ==, 2);
  f_canvas_undo(canvas);
  g_assert_cmpuint(container_note->blocks->len, ==, 3);
  container_region = g_ptr_array_index(container_note->regions, 0);
  g_assert_cmpuint(container_region->block_ids->len, ==, 1);
  f_canvas_redo(canvas);
  g_assert_cmpuint(container_note->blocks->len, ==, 6);
  container_region = g_ptr_array_index(container_note->regions, 0);
  g_assert_cmpuint(container_region->block_ids->len, ==, 2);
  g_assert_nonnull(find_block(container_note, duplicated_container_id));
  g_free(original_container_id);
  g_free(original_first_child);
  g_free(original_second_child);
  g_free(duplicated_container_id);
  char *container_json = f_note_to_pretty_json(container_note);
  FNote *container_copy =
      f_note_parse(container_json, -1, &container_error);
  g_assert_no_error(container_error);
  g_assert_nonnull(container_copy);
  g_assert_true(f_note_validate_containers(container_copy, &container_error));
  g_assert_no_error(container_error);
  FBlock *copied_container = g_ptr_array_index(container_copy->blocks, 2);
  g_assert_cmpint(copied_container->content.container.flow, ==,
                  F_CONTAINER_SCROLL);
  g_assert_cmpuint(copied_container->content.container.child_ids->len, ==, 2);
  f_note_free(container_copy);
  g_free(container_json);
  f_canvas_set_note(canvas, NULL);
  f_note_free(container_note);

  FNote *free_container_note = f_note_new("Layout libre");
  FBlock *free_layout_text = f_block_text("Primero");
  FBlock *free_image = f_block_new("image");
  f_placement_clear(&free_layout_text->placement);
  free_layout_text->placement = f_placement_free(40.0, 50.0, 110.0, 60.0);
  f_placement_clear(&free_image->placement);
  free_image->placement = f_placement_free(220.0, 80.0, 100.0, 70.0);
  char *free_text_id = g_strdup(free_layout_text->id);
  char *free_image_id = g_strdup(free_image->id);
  g_ptr_array_add(free_container_note->blocks, free_layout_text);
  g_ptr_array_add(free_container_note->blocks, free_image);
  f_canvas_set_note(canvas, free_container_note);
  f_canvas_select_all(canvas);
  g_assert_true(f_canvas_create_container(canvas, F_CONTAINER_FREE, 0.0, 0.0));
  g_assert_cmpuint(free_container_note->blocks->len, ==, 3);
  FBlock *free_container =
      g_ptr_array_index(free_container_note->blocks, 2);
  g_assert_cmpint(free_container->kind, ==, F_BLOCK_CONTAINER);
  g_assert_true(find_block(free_container_note, free_text_id)->has_composition);
  g_assert_true(find_block(free_container_note, free_image_id)->has_composition);
  f_canvas_undo(canvas);
  g_assert_cmpuint(free_container_note->blocks->len, ==, 2);
  g_assert_false(find_block(free_container_note, free_text_id)->has_composition);
  g_assert_false(find_block(free_container_note, free_image_id)->has_composition);
  f_canvas_redo(canvas);
  g_assert_cmpuint(free_container_note->blocks->len, ==, 3);
  FBlock *restored_container =
      g_ptr_array_index(free_container_note->blocks, 2);
  g_assert_cmpint(restored_container->kind, ==, F_BLOCK_CONTAINER);
  f_canvas_set_note(canvas, NULL);
  f_note_free(free_container_note);
  g_free(free_text_id);
  g_free(free_image_id);

  /* The window owns the canvas: destroying it releases both. */
  gtk_window_destroy(GTK_WINDOW(window));
  f_note_free(note);
  f_repository_free(repository);
  g_free(text_id);
  g_free(table_id);
  g_free(drawing_id);
  g_free(note_id);
  g_free(book_id);
  g_free(dir);
  return 0;
}
