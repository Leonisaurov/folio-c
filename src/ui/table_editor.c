#include "table_editor.h"

#include <string.h>

typedef struct {
  GtkWidget *window;
  GtkWidget *grid;
  GtkWidget *header_check;
  FCanvas *canvas;
  FBlock *block;
  GPtrArray *entries; /* GtkWidget*, owned by the grid */
  guint rows;
  guint cols;
} TableEditor;

static void apply(TableEditor *editor);

static void on_entry_changed(GtkEditable *editable, TableEditor *editor) {
  apply(editor);
}

static void on_header_toggled(GtkCheckButton *button, TableEditor *editor) {
  editor->block->content.table.header =
      gtk_check_button_get_active(button);
}

static char *cell_text(FTableCell *cell) {
  GString *out = g_string_new(NULL);
  if (cell != NULL) {
    for (guint i = 0; i < cell->paragraphs->len; i++) {
      char *text =
          f_paragraph_plain_text(g_ptr_array_index(cell->paragraphs, i));
      if (i > 0) {
        g_string_append_c(out, '\n');
      }
      g_string_append(out, text);
      g_free(text);
    }
  }
  return g_string_free(out, FALSE);
}

static void entries_to_texts(TableEditor *editor, GPtrArray *texts) {
  for (guint row = 0; row < editor->rows; row++) {
    for (guint col = 0; col < editor->cols; col++) {
      GtkWidget *entry =
          g_ptr_array_index(editor->entries, row * editor->cols + col);
      g_ptr_array_add(
          texts, g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry))));
    }
  }
}

static void clear_grid(GtkWidget *grid) {
  GtkWidget *child = gtk_widget_get_first_child(grid);
  while (child != NULL) {
    GtkWidget *next = gtk_widget_get_next_sibling(child);
    gtk_widget_unparent(child);
    child = next;
  }
}

static void rebuild_grid(TableEditor *editor, GPtrArray *texts) {
  clear_grid(editor->grid);
  g_ptr_array_set_size(editor->entries, 0);
  for (guint col = 0; col < editor->cols; col++) {
    char *label = g_strdup_printf("%u", col + 1);
    GtkWidget *head = gtk_label_new(label);
    g_free(label);
    gtk_widget_add_css_class(head, "dim-label");
    gtk_grid_attach(GTK_GRID(editor->grid), head, (int)col + 1, 0, 1, 1);
  }
  for (guint row = 0; row < editor->rows; row++) {
    char *label = g_strdup_printf("%u", row + 1);
    GtkWidget *head = gtk_label_new(label);
    g_free(label);
    gtk_widget_add_css_class(head, "dim-label");
    gtk_grid_attach(GTK_GRID(editor->grid), head, 0, (int)row + 1, 1, 1);
    for (guint col = 0; col < editor->cols; col++) {
      GtkWidget *entry = gtk_entry_new();
      gtk_widget_set_hexpand(entry, TRUE);
      gtk_widget_set_size_request(entry, 110, -1);
      if (texts != NULL) {
        const char *text =
            g_ptr_array_index(texts, row * editor->cols + col);
        gtk_editable_set_text(GTK_EDITABLE(entry), text);
      }
      gtk_grid_attach(GTK_GRID(editor->grid), entry, (int)col + 1,
                      (int)row + 1, 1, 1);
      g_ptr_array_add(editor->entries, entry);
      g_signal_connect(entry, "changed", G_CALLBACK(on_entry_changed),
                       editor);
    }
  }
}

static void collect_and_resize(TableEditor *editor, guint rows, guint cols) {
  GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
  entries_to_texts(editor, texts);
  guint old_rows = editor->rows;
  guint old_cols = editor->cols;
  editor->rows = MAX(rows, 1u);
  editor->cols = MAX(cols, 1u);
  /* Re-index the saved texts into the new shape. */
  GPtrArray *reshaped = g_ptr_array_new_with_free_func(g_free);
  for (guint row = 0; row < editor->rows; row++) {
    for (guint col = 0; col < editor->cols; col++) {
      if (row < old_rows && col < old_cols) {
        g_ptr_array_add(reshaped, g_strdup(
            g_ptr_array_index(texts, row * old_cols + col)));
      } else {
        g_ptr_array_add(reshaped, g_strdup(""));
      }
    }
  }
  g_ptr_array_unref(texts);
  rebuild_grid(editor, reshaped);
  g_ptr_array_unref(reshaped);
}

static void add_row(GtkButton *button, TableEditor *editor) {
  collect_and_resize(editor, editor->rows + 1, editor->cols);
}

static void add_column(GtkButton *button, TableEditor *editor) {
  collect_and_resize(editor, editor->rows, editor->cols + 1);
}

static void remove_row(GtkButton *button, TableEditor *editor) {
  if (editor->rows > 1) {
    collect_and_resize(editor, editor->rows - 1, editor->cols);
  }
}

static void remove_column(GtkButton *button, TableEditor *editor) {
  if (editor->cols > 1) {
    collect_and_resize(editor, editor->rows, editor->cols - 1);
  }
}

/* Writes the entries into the existing table struct: keeps unknown cell
 * fields (extra), widths and metadata of the original. */
static void apply(TableEditor *editor) {
  FTableContent *table = &editor->block->content.table;
  table->rows = editor->rows;
  table->cols = editor->cols;
  table->header = gtk_check_button_get_active(
      GTK_CHECK_BUTTON(editor->header_check));
  while (table->widths->len > editor->cols) {
    g_array_remove_index(table->widths, table->widths->len - 1);
  }
  while (table->widths->len < editor->cols) {
    double width = 180.0;
    g_array_append_val(table->widths, width);
  }
  for (gint i = (gint)table->cells->len - 1; i >= 0; i--) {
    FTableCell *cell = g_ptr_array_index(table->cells, (guint)i);
    if (cell->row >= table->rows || cell->col >= table->cols) {
      g_ptr_array_remove_index(table->cells, (guint)i);
    }
  }
  for (guint row = 0; row < editor->rows; row++) {
    for (guint col = 0; col < editor->cols; col++) {
      GtkWidget *entry =
          g_ptr_array_index(editor->entries, row * editor->cols + col);
      const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
      /* Untouched cells keep their rich paragraphs and unknown fields. */
      FTableCell *existing = f_table_cell(table, row, col);
      if (existing != NULL) {
        char *current = cell_text(existing);
        bool unchanged = strcmp(current, text) == 0;
        g_free(current);
        if (unchanged) {
          continue;
        }
      }
      char **lines = g_strsplit(text, "\n", -1);
      f_table_set_cell(table, row, col, lines[0]);
      FTableCell *cell = f_table_cell(table, row, col);
      for (guint line = 1; lines[line] != NULL; line++) {
        g_ptr_array_add(cell->paragraphs, f_paragraph_body(lines[line]));
      }
      g_strfreev(lines);
    }
  }
}

static void close_clicked(GtkButton *button, TableEditor *editor) {
  gtk_window_destroy(GTK_WINDOW(editor->window));
}

static void editor_free(TableEditor *editor) {
  g_ptr_array_unref(editor->entries);
  g_free(editor);
}

void f_table_editor_open(GtkWindow *parent, FCanvas *canvas, FBlock *block) {
  if (block == NULL || block->kind != F_BLOCK_TABLE) {
    return;
  }
  TableEditor *editor = g_new0(TableEditor, 1);
  editor->canvas = canvas;
  editor->block = block;
  editor->rows = MAX(block->content.table.rows, 1u);
  editor->cols = MAX(block->content.table.cols, 1u);
  editor->entries = g_ptr_array_new();
  f_canvas_push_undo(canvas);

  editor->window = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(editor->window), "Tabla");
  gtk_window_set_modal(GTK_WINDOW(editor->window), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(editor->window), parent);
  gtk_window_set_default_size(GTK_WINDOW(editor->window), 760, 520);
  g_object_set_data_full(G_OBJECT(editor->window), "table-editor", editor,
                         (GDestroyNotify)editor_free);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child(GTK_WINDOW(editor->window), box);

  GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_start(toolbar, 8);
  gtk_widget_set_margin_end(toolbar, 8);
  gtk_widget_set_margin_top(toolbar, 6);
  gtk_widget_set_margin_bottom(toolbar, 6);
  const struct {
    const char *label;
    GCallback callback;
  } operations[] = {
      {"+ Fila", G_CALLBACK(add_row)},
      {"− Fila", G_CALLBACK(remove_row)},
      {"+ Columna", G_CALLBACK(add_column)},
      {"− Columna", G_CALLBACK(remove_column)},
  };
  for (gsize i = 0; i < G_N_ELEMENTS(operations); i++) {
    GtkWidget *button = gtk_button_new_with_label(operations[i].label);
    g_signal_connect(button, "clicked", operations[i].callback, editor);
    gtk_box_append(GTK_BOX(toolbar), button);
  }
  editor->header_check = gtk_check_button_new_with_label("Encabezado");
  gtk_check_button_set_active(GTK_CHECK_BUTTON(editor->header_check),
                              block->content.table.header);
  g_signal_connect(editor->header_check, "toggled",
                   G_CALLBACK(on_header_toggled), editor);
  gtk_box_append(GTK_BOX(toolbar), editor->header_check);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(toolbar), spacer);
  GtkWidget *close = gtk_button_new_with_label("Cerrar");
  g_signal_connect(close, "clicked", G_CALLBACK(close_clicked), editor);
  gtk_box_append(GTK_BOX(toolbar), close);
  gtk_box_append(GTK_BOX(box), toolbar);

  GtkWidget *scrolled = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scrolled, TRUE);
  editor->grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(editor->grid), 4);
  gtk_grid_set_column_spacing(GTK_GRID(editor->grid), 4);
  gtk_widget_set_margin_start(editor->grid, 10);
  gtk_widget_set_margin_end(editor->grid, 10);
  gtk_widget_set_margin_top(editor->grid, 6);
  gtk_widget_set_margin_bottom(editor->grid, 10);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), editor->grid);
  gtk_box_append(GTK_BOX(box), scrolled);

  GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
  for (guint row = 0; row < editor->rows; row++) {
    for (guint col = 0; col < editor->cols; col++) {
      g_ptr_array_add(
          texts, cell_text(f_table_cell(&block->content.table, row, col)));
    }
  }
  rebuild_grid(editor, texts);
  g_ptr_array_unref(texts);

  g_signal_connect_swapped(editor->window, "destroy",
                           G_CALLBACK(f_canvas_note_modified), canvas);
  gtk_window_present(GTK_WINDOW(editor->window));
}
