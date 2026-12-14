#include "window.h"

#include <string.h>

#include <glib/gstdio.h>

#include <gdk-pixbuf/gdk-pixbuf.h>

#include "canvas.h"
#include "core/blake3.h"
#include "core/import.h"
#include "core/time.h"
#include "diagnostics/diagnostics.h"
#include "drawing_editor.h"
#include "table_editor.h"
#include "export.h"
#include "plugins/plugin.h"
#include "store/assets.h"
#include "store/atomic.h"
#include "store/backup.h"
#include "store/doctor.h"
#include "store/repository.h"
#include "store/watcher.h"

struct _FWindow {
  GtkApplicationWindow parent_instance;

  FolioApp *app;
  FSettings *settings;
  FState *state;
  FRepository *repository;
  FPluginRegistry *plugins;
  FVaultWatcher *watcher;
  FNote *note;
  char *note_disk_hash;

  char *book_id;
  char *note_id;

  bool dirty;
  bool conflict_pending;
  bool loading_title;
  bool rebuilding_rows;
  bool searching;
  guint save_timeout;
  guint state_timeout;
  guint backup_timeout;
  bool backup_running;

  GtkWidget *stack;
  GtkWidget *welcome;
  GtkWidget *workspace;
  GtkWidget *book_list;
  GtkWidget *note_list;
  GtkWidget *search_entry;
  GtkWidget *notes_header;
  GtkWidget *notes_empty;
  GtkWidget *title_entry;
  GtkWidget *delete_button;
  GtkWidget *canvas_widget;
  FCanvas *canvas;
  GtkWidget *status_label;
  GtkWidget *save_label;
  GtkWidget *zoom_label;
  GtkWidget *grid_button;
  GtkWidget *snap_button;
  GtkWidget *align_button;
  GtkWidget *align_popover;
  GtkWidget *group_button;
  GtkWidget *ungroup_button;
  GtkWidget *plugin_button;
  GtkWidget *creation_controls;
  GtkWidget *composition_controls;
  GtkWidget *main_menu_button;
  GtkWidget *toolbar;
  GtkWidget *editor_stack;
  GtkWidget *editor_empty_hint;
};

G_DEFINE_FINAL_TYPE(FWindow, f_window, GTK_TYPE_APPLICATION_WINDOW)

static void build_window(FWindow *self);
static void set_accessible_label(GtkWidget *widget, const char *label);
static void on_new_book(GSimpleAction *action, GVariant *parameter, gpointer data);
static void on_today(GSimpleAction *action, GVariant *parameter, gpointer data);
static void on_quit(GSimpleAction *action, GVariant *parameter, gpointer data);
static void refresh_books(FWindow *self);
static void refresh_notes(FWindow *self);
static void mark_active_row(GtkListBox *box, GtkListBoxRow *row);
static void open_note(FWindow *self, const char *book_id, const char *note_id);
static void flush_save(FWindow *self);
static void schedule_save(FWindow *self);
static void start_watcher(FWindow *self);
static void stop_watcher(FWindow *self);
static gboolean backup_tick(gpointer data);
static char *current_note_hash(FWindow *self);
static void save_window_state(FWindow *self);
static void apply_theme(FWindow *self);
static void update_status(FWindow *self);
static void show_error(FWindow *self, const char *message);

/* --------------------------------------------------------------- helpers */

static char *resolve_asset(gpointer user_data, const char *hash) {
  FWindow *self = user_data;
  if (self->repository == NULL) {
    return NULL;
  }
  FVault *vault = f_repository_vault(self->repository);
  char *path = f_assets_display_path(vault, hash, NULL);
  if (path != NULL) {
    return path;
  }
  return f_repository_asset_path(self->repository, hash);
}

static bool plugin_render_cb(gpointer user_data, const char *plugin_id,
                             const char *block_type, const char *block_id,
                             const char *state_json, cairo_t *cr,
                             FRect rect, char **error) {
  FWindow *self = user_data;
  return f_plugins_render_async(self->plugins, plugin_id, block_type, block_id,
                               state_json, cr, rect, error);
}

static void plugin_changed_cb(gpointer user_data, gpointer unused) {
  (void)unused;
  FWindow *self = user_data;
  if (self->canvas != NULL) {
    f_canvas_queue_draw(self->canvas);
  }
}

static void plugin_event_done_cb(gpointer data, const char *block_id,
                                 char *state, char *error) {
  FWindow *self = data;
  f_canvas_plugin_event_done(self->canvas, block_id, state, error);
  g_free(state);
  g_free(error);
}

static bool plugin_event_async_cb(gpointer user_data, const char *plugin_id,
                                  const char *block_type, const char *block_id,
                                  const char *state_json,
                                  const char *event_json, char **error) {
  FWindow *self = user_data;
  f_plugins_event_async(self->plugins, plugin_id, block_type, block_id,
                        state_json, event_json, plugin_event_done_cb, self,
                        error);
  return true;
}

static char *plugin_hit_cb(gpointer user_data, const char *plugin_id,
                           const char *block_type, const char *block_id,
                           const char *state_json, double x, double y) {
  FWindow *self = user_data;
  char *event_json = NULL;
  if (f_plugins_hit(self->plugins, plugin_id, block_type, block_id, state_json,
                    x, y, &event_json)) {
    return event_json;
  }
  return NULL;
}

static char *plugin_event_cb(gpointer user_data, const char *plugin_id,
                             const char *block_type, const char *block_id,
                             const char *state_json, const char *event_json,
                             char **error) {
  FWindow *self = user_data;
  return f_plugins_event(self->plugins, plugin_id, block_type, block_id,
                         state_json, event_json, error);
}

static void rebuild_plugin_menu(FWindow *self) {
  if (self->plugin_button == NULL) {
    return;
  }
  GMenu *menu = g_menu_new();
  guint available = 0;
  if (self->plugins != NULL) {
    GPtrArray *plugins = f_plugins_plugins(self->plugins);
    for (guint i = 0; i < plugins->len; i++) {
      FLoadedPlugin *plugin = g_ptr_array_index(plugins, i);
      if (plugin->error != NULL) {
        continue;
      }
      for (guint b = 0; b < plugin->blocks->len; b++) {
        FLoadedBlock *block = g_ptr_array_index(plugin->blocks, b);
        if (block->vt == NULL && plugin->language != F_PLUGIN_LANGUAGE_LUA) {
          continue;
        }
        char *target = g_strdup_printf("%s:%s", plugin->id, block->type);
        char *label = g_strdup_printf("%s · %s", plugin->name, block->name);
        GMenuItem *item = g_menu_item_new(label, NULL);
        g_menu_item_set_action_and_target(item, "win.insert-plugin", "s",
                                          target);
        g_menu_append_item(menu, item);
        g_object_unref(item);
        g_free(label);
        g_free(target);
        available++;
      }
    }
  }
  if (available == 0) {
    g_menu_append(menu, "No hay plugins instalados", NULL);
  }
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->plugin_button),
                                 G_MENU_MODEL(menu));
  g_object_unref(menu);
}

static void set_status(FWindow *self, const char *text) {
  gtk_label_set_text(GTK_LABEL(self->status_label), text);
}

static void show_error(FWindow *self, const char *message) {
  GtkAlertDialog *alert = gtk_alert_dialog_new("%s", message);
  gtk_alert_dialog_show(alert, GTK_WINDOW(self));
  g_object_unref(alert);
  set_status(self, message);
}

static FBlock *current_block(FWindow *self, const char *block_id) {
  return self->note == NULL ? NULL : f_note_block_by_id(self->note, block_id);
}

static void update_zoom_label(FWindow *self) {
  if (self->canvas == NULL) {
    return;
  }
  char *text = g_strdup_printf("%d %%", (int)(f_canvas_zoom(self->canvas) * 100));
  gtk_label_set_text(GTK_LABEL(self->zoom_label), text);
  g_free(text);
}

static void update_title_entry(FWindow *self) {
  self->loading_title = true;
  if (self->note != NULL) {
    gtk_editable_set_text(GTK_EDITABLE(self->title_entry), self->note->title);
  } else {
    gtk_editable_set_text(GTK_EDITABLE(self->title_entry), "");
  }
  gtk_widget_set_sensitive(self->title_entry, self->note != NULL);
  gtk_widget_set_sensitive(self->delete_button, self->note != NULL);
  gtk_widget_set_sensitive(self->toolbar, self->note != NULL);
  if (self->editor_stack != NULL) {
    gtk_stack_set_visible_child_name(GTK_STACK(self->editor_stack),
                                     self->note != NULL ? "canvas" : "empty");
  }
  self->loading_title = false;
}

static void update_status(FWindow *self) {
  if (self->note == NULL) {
    set_status(self, "Sin nota");
    return;
  }
  const char *mode =
      strcmp(self->note->layout.mode, "flow") == 0 ? "flujo" : "libre";
  size_t word_count = self->canvas != NULL
                          ? f_canvas_word_count(self->canvas)
                          : f_note_word_count(self->note);
  char *text = g_strdup_printf("%u bloques · %zu palabras · %s",
                              self->note->blocks->len, word_count, mode);
  set_status(self, text);
  g_free(text);
}

/* ------------------------------------------------------------ row building */

static char *friendly_date(const char *iso) {
  if (iso == NULL || *iso == '\0') {
    return g_strdup("");
  }
  GDateTime *date = g_date_time_new_from_iso8601(iso, NULL);
  if (date == NULL) {
    return g_strdup(iso);
  }
  GDateTime *now = g_date_time_new_now_local();
  char *text = NULL;
  if (g_date_time_get_year(date) == g_date_time_get_year(now) &&
      g_date_time_get_day_of_year(date) == g_date_time_get_day_of_year(now)) {
    text = g_date_time_format(date, "%H:%M");
  } else if (g_date_time_get_year(date) == g_date_time_get_year(now)) {
    text = g_date_time_format(date, "%d %b");
  } else {
    text = g_date_time_format(date, "%d %b %Y");
  }
  g_date_time_unref(now);
  g_date_time_unref(date);
  return text;
}

static GtkWidget *make_row(const char *title, const char *subtitle,
                           const char *book_id, const char *note_id) {
  GtkWidget *row = gtk_list_box_row_new();
  GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_start(outer, 10);
  gtk_widget_set_margin_end(outer, 10);
  gtk_widget_set_margin_top(outer, 6);
  gtk_widget_set_margin_bottom(outer, 6);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_hexpand(box, TRUE);
  GtkWidget *title_label = gtk_label_new(title);
  gtk_label_set_xalign(GTK_LABEL(title_label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(title_label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_tooltip_text(title_label, title);
  gtk_widget_add_css_class(title_label, "heading");
  gtk_box_append(GTK_BOX(box), title_label);
  if (subtitle != NULL && *subtitle != '\0') {
    GtkWidget *subtitle_label = gtk_label_new(subtitle);
    gtk_label_set_xalign(GTK_LABEL(subtitle_label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(subtitle_label), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(subtitle_label, "caption");
    gtk_box_append(GTK_BOX(box), subtitle_label);
  }
  gtk_box_append(GTK_BOX(outer), box);
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), outer);
  g_object_set_data_full(G_OBJECT(row), "title-text", g_strdup(title), g_free);
  g_object_set_data(G_OBJECT(row), "title-label", title_label);
  if (book_id != NULL) {
    g_object_set_data_full(G_OBJECT(row), "book-id", g_strdup(book_id), g_free);
  }
  if (note_id != NULL) {
    g_object_set_data_full(G_OBJECT(row), "note-id", g_strdup(note_id), g_free);
  }
  return row;
}

static void refresh_books(FWindow *self) {
  self->rebuilding_rows = true;
  gtk_list_box_remove_all(GTK_LIST_BOX(self->book_list));
  if (self->repository != NULL) {
    GPtrArray *books = f_repository_books(self->repository);
    for (guint i = 0; i < books->len; i++) {
      FBook *book = g_ptr_array_index(books, i);
      const char *subtitle = book->daily_date != NULL
                                 ? "Diario"
                                 : (book->pinned ? "Fijado" : "Libro");
      GtkWidget *row = make_row(book->title, subtitle, book->id, NULL);
      gtk_list_box_append(GTK_LIST_BOX(self->book_list), row);
      if (self->book_id != NULL && strcmp(book->id, self->book_id) == 0) {
        gtk_list_box_select_row(GTK_LIST_BOX(self->book_list),
                                GTK_LIST_BOX_ROW(row));
        mark_active_row(GTK_LIST_BOX(self->book_list), GTK_LIST_BOX_ROW(row));
      }
    }
  }
  self->rebuilding_rows = false;
}

static void append_placeholder(FWindow *self, const char *message) {
  GtkWidget *row = gtk_list_box_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
  GtkWidget *label = gtk_label_new(message);
  gtk_widget_set_margin_start(label, 10);
  gtk_widget_set_margin_end(label, 10);
  gtk_widget_set_margin_top(label, 10);
  gtk_widget_set_margin_bottom(label, 10);
  gtk_label_set_wrap(GTK_LABEL(label), TRUE);
  gtk_widget_add_css_class(label, "caption");
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
  gtk_list_box_append(GTK_LIST_BOX(self->note_list), row);
}

static GdkContentProvider *note_drag_prepare(GtkDragSource *source, double x,
                                            double y, FWindow *self) {
  GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
  const char *note_id = g_object_get_data(G_OBJECT(row), "note-id");
  const char *book_id = g_object_get_data(G_OBJECT(row), "book-id");
  if (note_id == NULL || book_id == NULL) {
    return NULL;
  }
  GValue value = G_VALUE_INIT;
  g_value_init(&value, G_TYPE_STRING);
  g_value_take_string(&value, g_strdup_printf("%s\n%s", book_id, note_id));
  GdkContentProvider *provider = gdk_content_provider_new_for_value(&value);
  g_value_unset(&value);
  return provider;
}

static gboolean note_drop(GtkDropTarget *target, const GValue *value, double x,
                          double y, FWindow *self) {
  if (!G_VALUE_HOLDS(value, G_TYPE_STRING) || self->repository == NULL) {
    return FALSE;
  }
  const char *payload = g_value_get_string(value);
  if (payload == NULL) {
    return FALSE;
  }
  char **parts = g_strsplit(payload, "\n", 2);
  if (parts[0] == NULL || parts[1] == NULL) {
    g_strfreev(parts);
    return FALSE;
  }
  GtkWidget *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
  const char *target_id = g_object_get_data(G_OBJECT(row), "note-id");
  const char *target_book = g_object_get_data(G_OBJECT(row), "book-id");
  if (target_id == NULL || g_strcmp0(parts[1], target_id) == 0) {
    g_strfreev(parts);
    return FALSE;
  }
  GError *error = NULL;
  bool ok;
  if (g_strcmp0(parts[0], target_book) != 0) {
    ok = f_repository_move_note(self->repository, parts[0], parts[1],
                                target_book, &error);
  } else {
    ok = f_repository_reorder_note(self->repository, target_book, parts[1],
                                   target_id, NULL, &error);
  }
  if (!ok && error != NULL) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  g_strfreev(parts);
  if (ok) {
    refresh_books(self);
    refresh_notes(self);
  }
  return ok;
}

static void attach_note_dnd(GtkWidget *row, FWindow *self) {
  GtkDragSource *drag = gtk_drag_source_new();
  gtk_drag_source_set_actions(drag, GDK_ACTION_MOVE);
  g_signal_connect(drag, "prepare", G_CALLBACK(note_drag_prepare), self);
  gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drag));
  GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_MOVE);
  g_signal_connect(drop, "drop", G_CALLBACK(note_drop), self);
  gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drop));
}

static void refresh_notes(FWindow *self) {
  self->rebuilding_rows = true;
  gtk_list_box_remove_all(GTK_LIST_BOX(self->note_list));
  if (self->repository == NULL || self->book_id == NULL) {
    gtk_label_set_text(GTK_LABEL(self->notes_header), "Notas");
    self->rebuilding_rows = false;
    return;
  }
  GError *error = NULL;
  GPtrArray *notes = f_repository_notes(self->repository, self->book_id, &error);
  if (error != NULL) {
    g_clear_error(&error);
  }
  char *header = g_strdup_printf("Notas (%u)", notes->len);
  gtk_label_set_text(GTK_LABEL(self->notes_header), header);
  g_free(header);
  for (guint i = 0; i < notes->len; i++) {
    FNoteSummary *summary = g_ptr_array_index(notes, i);
    char *when = friendly_date(summary->updated_at);
    GtkWidget *row = make_row(summary->title, when,
                              summary->book_id, summary->note_id);
    g_free(when);
    attach_note_dnd(row, self);
    gtk_list_box_append(GTK_LIST_BOX(self->note_list), row);
    if (self->note_id != NULL && strcmp(summary->note_id, self->note_id) == 0) {
      gtk_list_box_select_row(GTK_LIST_BOX(self->note_list),
                              GTK_LIST_BOX_ROW(row));
      mark_active_row(GTK_LIST_BOX(self->note_list), GTK_LIST_BOX_ROW(row));
    }
  }
  if (notes->len == 0) {
    append_placeholder(self, "Este libro aún no tiene notas");
  }
  if (self->editor_empty_hint != NULL) {
    gtk_label_set_text(
        GTK_LABEL(self->editor_empty_hint),
        notes->len == 0
            ? "Crea la primera nota de este libro con «Nueva nota»."
            : "Selecciona una nota del panel central o crea una nueva.");
  }
  g_ptr_array_unref(notes);
  self->rebuilding_rows = false;
}

static void refresh_search(FWindow *self, const char *query) {
  self->rebuilding_rows = true;
  gtk_list_box_remove_all(GTK_LIST_BOX(self->note_list));
  GPtrArray *hits = f_repository_search(self->repository, query, 100);
  char *header = g_strdup_printf("Resultados (%u)", hits->len);
  gtk_label_set_text(GTK_LABEL(self->notes_header), header);
  g_free(header);
  for (guint i = 0; i < hits->len; i++) {
    FSearchHit *hit = g_ptr_array_index(hits, i);
    GtkWidget *row = make_row(hit->title,
                              hit->snippet == NULL ? "" : hit->snippet,
                              hit->book_id, hit->note_id);
    gtk_list_box_append(GTK_LIST_BOX(self->note_list), row);
  }
  if (hits->len == 0) {
    append_placeholder(self, "No encontramos resultados");
  }
  g_ptr_array_unref(hits);
  self->rebuilding_rows = false;
}

/* -------------------------------------------------------------- note flow */

static void save_view(FWindow *self) {
  if (self->canvas == NULL || self->note_id == NULL || self->state == NULL) {
    return;
  }
  double zoom = 1;
  double x = 0;
  double y = 0;
  f_canvas_view(self->canvas, &zoom, &x, &y);
  f_state_set_view(self->state, self->note_id, zoom, x, y);
}

static void flush_save(FWindow *self) {
  if (!self->dirty || self->note == NULL || self->book_id == NULL ||
      self->repository == NULL) {
    return;
  }
  GError *error = NULL;
  if (f_repository_save_note(self->repository, self->book_id, self->note,
                             &error)) {
    self->dirty = false;
    f_vault_clear_recovery(f_repository_vault(self->repository),
                           self->note->id);
    g_free(self->note_disk_hash);
    self->note_disk_hash = current_note_hash(self);
    char *stamp = f_time_now_rfc3339();
    char *clock = g_strndup(stamp + 11, 8);
    char *label = g_strdup_printf("Guardado %s", clock);
    gtk_label_set_text(GTK_LABEL(self->save_label), label);
    g_free(label);
    g_free(clock);
    g_free(stamp);
    /* Refresh the row title in place. */
    for (GtkWidget *row = gtk_widget_get_first_child(self->note_list);
         row != NULL; row = gtk_widget_get_next_sibling(row)) {
      const char *note_id = g_object_get_data(G_OBJECT(row), "note-id");
      if (note_id != NULL && strcmp(note_id, self->note_id) == 0) {
        GtkWidget *title = g_object_get_data(G_OBJECT(row), "title-label");
        if (title != NULL && GTK_IS_LABEL(title)) {
          char *display = f_note_display_title(self->note);
          bool active = gtk_widget_has_css_class(row, "folio-active");
          char *marked =
              active ? g_strdup_printf("●  %s", display) : g_strdup(display);
          gtk_label_set_text(GTK_LABEL(title), marked);
          g_free(marked);
          g_object_set_data_full(G_OBJECT(row), "title-text",
                                 g_strdup(display), g_free);
          g_free(display);
        }
        break;
      }
    }
  } else {
    gtk_label_set_text(GTK_LABEL(self->save_label), "Error al guardar");
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
  }
}

static gboolean save_timeout_cb(gpointer data) {
  FWindow *self = data;
  self->save_timeout = 0;
  flush_save(self);
  return G_SOURCE_REMOVE;
}

static gboolean state_timeout_cb(gpointer data) {
  FWindow *self = data;
  self->state_timeout = 0;
  save_window_state(self);
  return G_SOURCE_REMOVE;
}

static void schedule_save(FWindow *self) {
  self->dirty = true;
  /* Immediate recovery snapshot: if the process dies before the autosave,
   * the edit is offered again when the note is reopened. */
  if (self->note != NULL && self->repository != NULL) {
    (void)f_vault_write_recovery(f_repository_vault(self->repository),
                                 self->note, NULL);
  }
  gtk_label_set_text(GTK_LABEL(self->save_label), "Editando…");
  int64_t delay = f_settings_int(self->settings, "editor.autosave_ms", 800);
  if (delay < 100) {
    delay = 100;
  }
  if (self->save_timeout != 0) {
    g_source_remove(self->save_timeout);
  }
  self->save_timeout = g_timeout_add((guint)delay, save_timeout_cb, self);
}

static void schedule_state_save(FWindow *self) {
  if (self->state_timeout != 0) {
    g_source_remove(self->state_timeout);
  }
  self->state_timeout = g_timeout_add(500, state_timeout_cb, self);
}

static void save_window_state(FWindow *self) {
  if (self->state == NULL) {
    return;
  }
  save_view(self);
  int width = gtk_widget_get_width(GTK_WIDGET(self));
  int height = gtk_widget_get_height(GTK_WIDGET(self));
  if (width > 0 && height > 0) {
    bool maximized = gtk_window_is_maximized(GTK_WINDOW(self));
    f_state_set_window(self->state, width, height, maximized);
  }
  if (self->book_id != NULL && self->note_id != NULL) {
    f_state_set_last_location(self->state, self->book_id, self->note_id);
  }
  f_state_save(self->state);
}

static void open_note(FWindow *self, const char *book_id, const char *note_id) {
  if (book_id == NULL || note_id == NULL || self->repository == NULL) {
    return;
  }
  if (self->note_id != NULL && strcmp(self->note_id, note_id) == 0 &&
      self->book_id != NULL && strcmp(self->book_id, book_id) == 0) {
    return;
  }
  flush_save(self);
  save_view(self);
  GError *error = NULL;
  FNote *note = f_repository_load_note(self->repository, book_id, note_id, &error);
  if (note == NULL) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
    return;
  }
  /* A newer recovery snapshot wins over the last saved version. */
  bool recovered = false;
  {
    GError *recovery_error = NULL;
    FNote *recovery = f_vault_read_recovery(
        f_repository_vault(self->repository), note_id, &recovery_error);
    g_clear_error(&recovery_error);
    if (recovery != NULL) {
      if (g_strcmp0(recovery->updated_at, note->updated_at) > 0) {
        f_note_free(note);
        note = recovery;
        recovered = true;
      } else {
        f_note_free(recovery);
      }
    }
  }
  f_note_free(self->note);
  self->note = note;
  /* Duplicate before freeing: callers pass self->book_id/self->note_id,
   * which the free would leave dangling (use-after-free on the new copy). */
  char *new_book_id = g_strdup(book_id);
  char *new_note_id = g_strdup(note_id);
  g_free(self->book_id);
  self->book_id = new_book_id;
  g_free(self->note_id);
  self->note_id = new_note_id;
  f_canvas_set_note(self->canvas, note);
  double zoom = 1;
  double x = 0;
  double y = 0;
  bool known = false;
  f_state_view(self->state, self->note_id, &zoom, &x, &y, &known);
  if (known) {
    f_canvas_restore_view(self->canvas, zoom, x, y);
  } else {
    f_canvas_schedule_fit_all(self->canvas);
  }
  update_title_entry(self);
  update_zoom_label(self);
  update_status(self);
  self->dirty = false;
  g_free(self->note_disk_hash);
  self->note_disk_hash = current_note_hash(self);
  gtk_label_set_text(GTK_LABEL(self->save_label), "Guardado");
  if (recovered) {
    set_status(self, "Recuperada una edición no guardada");
    schedule_save(self);
  }
  /* Keep the note list in sync: the opened note must be the selected row. */
  for (GtkWidget *row = gtk_widget_get_first_child(self->note_list);
       row != NULL; row = gtk_widget_get_next_sibling(row)) {
    const char *id = g_object_get_data(G_OBJECT(row), "note-id");
    if (id != NULL && strcmp(id, self->note_id) == 0) {
      gtk_list_box_select_row(GTK_LIST_BOX(self->note_list),
                              GTK_LIST_BOX_ROW(row));
      break;
    }
  }
  f_state_set_last_location(self->state, self->book_id, self->note_id);
  schedule_state_save(self);
}

/* ------------------------------------------------- external changes/conflicts */

static char *current_note_hash(FWindow *self) {
  if (self->repository == NULL || self->book_id == NULL ||
      self->note_id == NULL) {
    return NULL;
  }
  char *path =
      f_repository_note_path(self->repository, self->book_id, self->note_id);
  if (path == NULL) {
    return NULL;
  }
  gsize length = 0;
  char *data = f_read_file(path, &length, NULL);
  g_free(path);
  if (data == NULL) {
    return NULL;
  }
  char *hash = f_blake3_hex(data, length);
  g_free(data);
  return hash;
}

static void reload_current_note(FWindow *self) {
  if (self->repository == NULL || self->book_id == NULL ||
      self->note_id == NULL) {
    return;
  }
  GError *error = NULL;
  FNote *note = f_repository_load_note(self->repository, self->book_id,
                                      self->note_id, &error);
  if (note == NULL) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
    return;
  }
  f_note_free(self->note);
  self->note = note;
  f_canvas_set_note(self->canvas, note);
  update_title_entry(self);
  update_status(self);
  self->dirty = false;
  gtk_label_set_text(GTK_LABEL(self->save_label), "Recargado del disco");
  g_free(self->note_disk_hash);
  self->note_disk_hash = current_note_hash(self);
}

/* One side of a conflict, kept under .folio/conflicts so a choice never loses
 * data. Written through the vault (encrypted when the vault is). */
static void write_conflict_copy(FWindow *self, const char *side,
                                const char *data, gsize length) {
  FVault *vault = f_repository_vault(self->repository);
  char *folio = f_vault_folio_dir(vault);
  char *dir = g_build_filename(folio, "conflicts", NULL);
  g_free(folio);
  if (!f_ensure_dir(dir, NULL)) {
    g_free(dir);
    return;
  }
  char *stamp = f_time_now_rfc3339();
  for (char *c = stamp; *c != '\0'; c++) {
    if (!g_ascii_isalnum(*c)) {
      *c = '-';
    }
  }
  char *name = g_strdup_printf("%s-%s-%s.json", self->note_id, stamp, side);
  char *path = g_build_filename(dir, name, NULL);
  f_vault_write_bytes(vault, path, data, length, NULL);
  g_free(path);
  g_free(name);
  g_free(stamp);
  g_free(dir);
}

/* The version currently on disk, decrypted when possible; a raw copy is kept
 * if the file is not a valid vault payload. */
static void preserve_external_note(FWindow *self) {
  char *path =
      f_repository_note_path(self->repository, self->book_id, self->note_id);
  if (path == NULL) {
    return;
  }
  gsize length = 0;
  GError *error = NULL;
  char *plain =
      f_vault_read_bytes(f_repository_vault(self->repository), path, &length,
                         &error);
  if (plain != NULL) {
    write_conflict_copy(self, "externo", plain, length);
    g_free(plain);
  } else {
    g_clear_error(&error);
    char *raw = f_read_file(path, &length, NULL);
    if (raw != NULL) {
      FVault *vault = f_repository_vault(self->repository);
      char *folio = f_vault_folio_dir(vault);
      char *dir = g_build_filename(folio, "conflicts", NULL);
      f_ensure_dir(dir, NULL);
      char *name = g_strdup_printf("%s-%" G_GINT64_FORMAT "-externo.raw",
                                  self->note_id, g_get_real_time());
      char *target = g_build_filename(dir, name, NULL);
      f_atomic_write(target, raw, length, NULL);
      g_free(target);
      g_free(name);
      g_free(dir);
      g_free(folio);
      g_free(raw);
    }
  }
  g_free(path);
}

static void on_conflict_choice(GObject *source, GAsyncResult *result,
                               gpointer data) {
  FWindow *self = data;
  self->conflict_pending = false;
  GError *error = NULL;
  int choice =
      gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
  if (error != NULL) {
    g_clear_error(&error);
  }
  if (choice == 1) {
    /* Reload: my unsaved version is preserved first. */
    char *json = f_note_to_pretty_json(self->note);
    if (json != NULL) {
      write_conflict_copy(self, "local", json, strlen(json));
      g_free(json);
    }
    reload_current_note(self);
  } else {
    /* Keep mine: the external version was preserved when the dialog opened. */
    flush_save(self);
  }
}

static void show_conflict_dialog(FWindow *self) {
  if (self->conflict_pending) {
    return;
  }
  self->conflict_pending = true;
  /* No autosave while the user decides: it would overwrite the other side. */
  if (self->save_timeout != 0) {
    g_source_remove(self->save_timeout);
    self->save_timeout = 0;
  }
  preserve_external_note(self);
  GtkAlertDialog *alert =
      gtk_alert_dialog_new("La nota cambió fuera de Folio");
  gtk_alert_dialog_set_detail(
      alert,
      "Tienes cambios sin guardar y el archivo se modificó desde otro "
      "programa. Las dos versiones se conservan en .folio/conflicts.");
  const char *buttons[] = {"Conservar mis cambios", "Recargar del disco",
                           NULL};
  gtk_alert_dialog_set_buttons(alert, buttons);
  gtk_alert_dialog_set_default_button(alert, 0);
  gtk_alert_dialog_set_cancel_button(alert, 0);
  gtk_alert_dialog_choose(alert, GTK_WINDOW(self), NULL, on_conflict_choice,
                          self);
  g_object_unref(alert);
}

static void handle_external_note(FWindow *self) {
  char *hash = current_note_hash(self);
  if (hash == NULL) {
    return;
  }
  bool same = self->note_disk_hash != NULL &&
              strcmp(hash, self->note_disk_hash) == 0;
  g_free(hash);
  if (same) {
    return; /* our own save or an already-seen change */
  }
  if (!self->dirty) {
    reload_current_note(self);
    set_status(self, "La nota cambió en disco: recargada");
  } else {
    show_conflict_dialog(self);
  }
}

static void vault_changed(gpointer data, const char *relative) {
  FWindow *self = data;
  if (self->repository == NULL) {
    return;
  }
  FVault *vault = f_repository_vault(self->repository);
  char *full = g_build_filename(vault->root, relative, NULL);
  char *note_path = self->book_id != NULL && self->note_id != NULL
                        ? f_repository_note_path(self->repository,
                                                 self->book_id, self->note_id)
                        : NULL;
  if (note_path != NULL && strcmp(full, note_path) == 0) {
    handle_external_note(self);
  } else if (self->book_id != NULL && g_str_has_prefix(relative, "books/")) {
    FBook *book = f_repository_book(self->repository, self->book_id);
    if (book != NULL && book->dir != NULL &&
        g_str_has_prefix(full, book->dir)) {
      refresh_notes(self);
    }
  } else if (strcmp(relative, "vault.toml") == 0 ||
             g_str_has_suffix(relative, "book.toml")) {
    refresh_books(self);
  }
  g_free(note_path);
  g_free(full);
}

static void stop_watcher(FWindow *self) {
  if (self->watcher != NULL) {
    f_vault_watcher_free(self->watcher);
    self->watcher = NULL;
  }
  if (self->backup_timeout != 0) {
    g_source_remove(self->backup_timeout);
    self->backup_timeout = 0;
  }
}

static void start_watcher(FWindow *self) {
  stop_watcher(self);
  if (self->repository == NULL) {
    return;
  }
  self->watcher = f_vault_watcher_new(
      f_repository_vault(self->repository), 300, vault_changed, self, NULL);
  backup_tick(self);
  self->backup_timeout = g_timeout_add_seconds(60, backup_tick, self);
}

static void select_book(FWindow *self, const char *book_id) {
  if (book_id == NULL) {
    return;
  }
  flush_save(self);
  save_view(self);
  g_free(self->book_id);
  self->book_id = g_strdup(book_id);
  g_free(self->note_id);
  self->note_id = NULL;
  refresh_books(self);
  refresh_notes(self);
  /* Reopen the last note of this book when known, otherwise the first one. */
  const char *last_book = NULL;
  const char *last_note = NULL;
  f_state_last_location(self->state, &last_book, &last_note);
  GtkWidget *first = gtk_widget_get_first_child(self->note_list);
  GtkWidget *target = NULL;
  if (last_book != NULL && last_note != NULL &&
      strcmp(last_book, book_id) == 0) {
    for (GtkWidget *row = first; row != NULL; row = gtk_widget_get_next_sibling(row)) {
      const char *note_id = g_object_get_data(G_OBJECT(row), "note-id");
      if (note_id != NULL && strcmp(note_id, last_note) == 0) {
        target = row;
        break;
      }
    }
  }
  if (target == NULL) {
    target = first;
  }
  if (target != NULL) {
    const char *note_id = g_object_get_data(G_OBJECT(target), "note-id");
    open_note(self, book_id, note_id);
  } else {
    f_note_free(self->note);
    self->note = NULL;
    f_canvas_set_note(self->canvas, NULL);
    update_title_entry(self);
    update_status(self);
  }
}

/* --------------------------------------------------------------- actions */

static void on_note_changed(FCanvas *canvas, FWindow *self) {
  schedule_save(self);
  update_status(self);
}

static void on_canvas_content_preview_changed(FCanvas *canvas,
                                              FWindow *self) {
  (void)canvas;
  update_status(self);
}

static void on_selection_changed(FCanvas *canvas, FWindow *self) {
  (void)canvas;
  GPtrArray *selected = f_canvas_selected_ids(self->canvas);
  gtk_widget_set_sensitive(self->align_button, selected->len >= 2);
  gtk_widget_set_sensitive(self->group_button, selected->len >= 2);
  bool has_composable_selection = false;
  if (selected->len == 1 && self->note != NULL) {
    FBlock *block = f_note_block_by_id(self->note,
                                       g_ptr_array_index(selected, 0));
    has_composable_selection = block != NULL && block->kind != F_BLOCK_TEXT;
    if (has_composable_selection) {
      FCompositionMode active_mode = block->has_composition
                                         ? block->composition.mode
                                         : F_COMPOSITION_FLOW;
      for (GtkWidget *child =
               gtk_widget_get_first_child(self->composition_controls);
           child != NULL; child = gtk_widget_get_next_sibling(child)) {
        FCompositionMode child_mode = (FCompositionMode)GPOINTER_TO_INT(
            g_object_get_data(G_OBJECT(child), "composition-mode"));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(child),
                                     child_mode == active_mode);
      }
    }
  }
  gtk_widget_set_sensitive(self->composition_controls,
                           has_composable_selection);
  gtk_widget_set_visible(self->composition_controls,
                         has_composable_selection);
  g_ptr_array_unref(selected);
  /* Desagrupar only exists for a group selection: hidden otherwise instead
   * of a ghosted insensitive icon (visual audit finding). */
  bool is_group = f_canvas_selection_is_group(self->canvas);
  gtk_widget_set_sensitive(self->ungroup_button, is_group);
  gtk_widget_set_visible(self->ungroup_button, is_group);
}

static void on_group_selection(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_group_selection(self->canvas);
}

static void on_ungroup_selection(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_ungroup_selection(self->canvas);
}

static void on_viewport_changed(FCanvas *canvas, FWindow *self) {
  (void)canvas;
  update_zoom_label(self);
  f_plugins_set_scale(f_canvas_zoom(self->canvas));
  schedule_state_save(self);
}

static void on_title_changed(GtkEditable *editable, FWindow *self) {
  if (self->loading_title || self->note == NULL) {
    return;
  }
  const char *text = gtk_editable_get_text(editable);
  g_free(self->note->title);
  self->note->title = g_strdup(text);
  schedule_save(self);
}

static void mark_active_row(GtkListBox *box, GtkListBoxRow *row) {
  for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(box));
       child != NULL; child = gtk_widget_get_next_sibling(child)) {
    gtk_widget_remove_css_class(child, "folio-active");
    GtkWidget *label = g_object_get_data(G_OBJECT(child), "title-label");
    const char *text = g_object_get_data(G_OBJECT(child), "title-text");
    if (label != NULL && text != NULL) {
      if (child == GTK_WIDGET(row)) {
        char *marked = g_strdup_printf("●  %s", text);
        gtk_label_set_text(GTK_LABEL(label), marked);
        g_free(marked);
      } else {
        gtk_label_set_text(GTK_LABEL(label), text);
      }
    }
  }
  if (row != NULL) {
    gtk_widget_add_css_class(GTK_WIDGET(row), "folio-active");
  }
}

static void on_book_row_selected(GtkListBox *box, GtkListBoxRow *row,
                                 FWindow *self) {
  mark_active_row(box, row);
}

static void on_note_row_selected(GtkListBox *box, GtkListBoxRow *row,
                                 FWindow *self) {
  mark_active_row(box, row);
}

static void on_book_activated(GtkListBox *box, GtkListBoxRow *row, FWindow *self) {
  if (self->rebuilding_rows) {
    return;
  }
  const char *book_id = g_object_get_data(G_OBJECT(row), "book-id");
  select_book(self, book_id);
}

static void on_note_activated(GtkListBox *box, GtkListBoxRow *row, FWindow *self) {
  if (self->rebuilding_rows) {
    return;
  }
  const char *book_id = g_object_get_data(G_OBJECT(row), "book-id");
  const char *note_id = g_object_get_data(G_OBJECT(row), "note-id");
  if (book_id == NULL || note_id == NULL) {
    return;
  }
  if (self->book_id == NULL || strcmp(book_id, self->book_id) != 0) {
    g_free(self->book_id);
    self->book_id = g_strdup(book_id);
    refresh_books(self);
  }
  open_note(self, book_id, note_id);
}

static void on_search_changed(GtkSearchEntry *entry, FWindow *self) {
  if (self->repository == NULL) {
    return;
  }
  const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
  if (text == NULL || *text == '\0') {
    self->searching = false;
    refresh_notes(self);
  } else {
    self->searching = true;
    refresh_search(self, text);
  }
}

static void on_new_note(GtkButton *button, FWindow *self) {
  if (self->repository == NULL || self->book_id == NULL) {
    return;
  }
  flush_save(self);
  GError *error = NULL;
  FNote *note = f_repository_create_note(self->repository, self->book_id,
                                         "Nueva nota", &error);
  if (note == NULL) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
    return;
  }
  char *id = g_strdup(note->id);
  char *seeded_block_id = NULL;
  if (note->blocks != NULL && note->blocks->len > 0) {
    FBlock *seeded = g_ptr_array_index(note->blocks, 0);
    if (seeded != NULL) {
      seeded_block_id = g_strdup(seeded->id);
    }
  }
  f_note_free(note);
  refresh_notes(self);
  open_note(self, self->book_id, id);
  if (seeded_block_id != NULL) {
    f_canvas_begin_edit_direct(self->canvas, seeded_block_id);
  }
  g_free(seeded_block_id);
  g_free(id);
}

static void on_delete_note_confirmed(GObject *source, GAsyncResult *result,
                                     gpointer data) {
  FWindow *self = data;
  GError *error = NULL;
  int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result,
                                             &error);
  g_clear_error(&error);
  if (choice != 1 || self->note == NULL) {
    return;
  }
  GError *local = NULL;
  if (f_repository_delete_note(self->repository, self->book_id, self->note_id,
                               &local)) {
    f_note_free(self->note);
    self->note = NULL;
    g_free(self->note_id);
    self->note_id = NULL;
    f_canvas_set_note(self->canvas, NULL);
    update_title_entry(self);
    refresh_notes(self);
    GtkWidget *first = gtk_widget_get_first_child(self->note_list);
    if (first != NULL) {
      const char *next_note = g_object_get_data(G_OBJECT(first), "note-id");
      open_note(self, self->book_id, next_note);
    } else {
      update_status(self);
    }
  } else if (local != NULL) {
    show_error(self, local->message);
    g_clear_error(&local);
  }
}

static void on_delete_note(GtkButton *button, FWindow *self) {
  if (self->note == NULL) {
    return;
  }
  GtkAlertDialog *alert =
      gtk_alert_dialog_new("¿Eliminar «%s»?", self->note->title);
  gtk_alert_dialog_set_detail(alert, "La nota se moverá a la papelera de la bóveda.");
  const char *buttons[] = {"Cancelar", "Eliminar", NULL};
  gtk_alert_dialog_set_buttons(alert, buttons);
  gtk_alert_dialog_set_cancel_button(alert, 0);
  gtk_alert_dialog_set_default_button(alert, 1);
  gtk_alert_dialog_choose(alert, GTK_WINDOW(self), NULL,
                         on_delete_note_confirmed, self);
  g_object_unref(alert);
}

/* --------------------------------------------------------------- dialogs */

static gboolean close_on_escape(GtkEventControllerKey *controller, guint keyval,
                                guint keycode, GdkModifierType state,
                                GtkWidget *window) {
  if (keyval == GDK_KEY_Escape) {
    gtk_window_destroy(GTK_WINDOW(window));
    return TRUE;
  }
  return FALSE;
}

static void attach_escape_close(GtkWidget *window) {
  GtkEventController *key = gtk_event_controller_key_new();
  g_signal_connect(key, "key-pressed", G_CALLBACK(close_on_escape), window);
  gtk_widget_add_controller(window, key);
}

typedef void (*TextCallback)(FWindow *window, const char *text);

typedef struct {
  FWindow *window;
  TextCallback callback;
  GtkWidget *dialog;
  GtkWidget *entry;
} PromptData;

static void prompt_data_free(PromptData *data) {
  g_free(data);
}

static void prompt_accept(GtkWidget *widget, PromptData *data) {
  const char *text = gtk_editable_get_text(GTK_EDITABLE(data->entry));
  char *copy = g_strdup(text);
  TextCallback callback = data->callback;
  FWindow *window = data->window;
  gtk_window_destroy(GTK_WINDOW(data->dialog));
  callback(window, copy);
  g_free(copy);
}

static void show_prompt(FWindow *self, const char *title, const char *label,
                        const char *initial, TextCallback callback) {
  PromptData *data = g_new0(PromptData, 1);
  data->window = self;
  data->callback = callback;
  data->dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(data->dialog), title);
  gtk_window_set_modal(GTK_WINDOW(data->dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(data->dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(data->dialog), 420, -1);
  g_object_set_data_full(G_OBJECT(data->dialog), "prompt-data", data,
                         (GDestroyNotify)prompt_data_free);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start(box, 18);
  gtk_widget_set_margin_end(box, 18);
  gtk_widget_set_margin_top(box, 18);
  gtk_widget_set_margin_bottom(box, 18);
  gtk_window_set_child(GTK_WINDOW(data->dialog), box);
  GtkWidget *caption = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(caption), 0);
  gtk_box_append(GTK_BOX(box), caption);
  data->entry = gtk_entry_new();
  gtk_editable_set_text(GTK_EDITABLE(data->entry), initial == NULL ? "" : initial);
  gtk_box_append(GTK_BOX(box), data->entry);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *cancel = gtk_button_new_with_label("Cancelar");
  g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                           data->dialog);
  GtkWidget *accept = gtk_button_new_with_label("Aceptar");
  gtk_widget_add_css_class(accept, "suggested-action");
  g_signal_connect(accept, "clicked", G_CALLBACK(prompt_accept), data);
  g_signal_connect(data->entry, "activate", G_CALLBACK(prompt_accept), data);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), accept);
  gtk_box_append(GTK_BOX(box), buttons);
  attach_escape_close(data->dialog);
  gtk_window_present(GTK_WINDOW(data->dialog));
  gtk_widget_grab_focus(data->entry);
}

static void create_book_with_title(FWindow *self, const char *title) {
  if (title == NULL || *title == '\0' || self->repository == NULL) {
    return;
  }
  GError *error = NULL;
  FBook *book = f_vault_create_book(f_repository_vault(self->repository),
                                    title, "manual", NULL, NULL, &error);
  if (book == NULL) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
    return;
  }
  char *id = g_strdup(book->id);
  f_book_free(book);
  f_repository_reload_books(self->repository, NULL);
  refresh_books(self);
  select_book(self, id);
  g_free(id);
}

static void on_new_book(GSimpleAction *action, GVariant *parameter,
                        gpointer data) {
  FWindow *self = data;
  show_prompt(self, "Nuevo libro", "Título del libro", "",
              create_book_with_title);
}

static void on_new_book_button(GtkButton *button, FWindow *self) {
  on_new_book(NULL, NULL, self);
}

static void on_today_button(GtkButton *button, FWindow *self) {
  on_today(NULL, NULL, self);
}

static void on_today(GSimpleAction *action, GVariant *parameter, gpointer data) {
  FWindow *self = data;
  if (self->repository == NULL) {
    return;
  }
  if (!f_settings_bool(self->settings, "daily.enabled", TRUE)) {
    show_error(self, "Los libros diarios están desactivados en Preferencias.");
    return;
  }
  int cutoff = (int)f_settings_int(self->settings, "daily.cutoff_hour", 4);
  const char *timezone =
      f_settings_string(self->settings, "daily.timezone", "system");
  const char *title_format =
      f_settings_string(self->settings, "daily.title_format", "%d/%m/%Y");
  const char *zone = strcmp(timezone, "system") == 0 ? NULL : timezone;
  char *date = f_time_logical_date_in_zone(zone, cutoff);
  if (date == NULL) {
    show_error(self, "Zona horaria diaria no válida: comprueba las preferencias.");
    return;
  }
  char *title = f_time_title_for_date(date, title_format);
  if (title == NULL) {
    title = f_time_title_for_date(date, "%d/%m/%Y");
  }
  if (title == NULL) {
    title = g_strdup(date);
  }
  GError *error = NULL;
  FBook *book = f_repository_daily_book(self->repository, date, zone, title,
                                        &error);
  g_free(date);
  g_free(title);
  if (book == NULL) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
    return;
  }
  char *id = g_strdup(book->id);
  refresh_books(self);
  select_book(self, id);
  g_free(id);
}

static void on_new_note_action(GSimpleAction *action, GVariant *parameter,
                               gpointer data) {
  FWindow *self = data;
  on_new_note(NULL, self);
}

static void on_delete_note_action(GSimpleAction *action, GVariant *parameter,
                                  gpointer data) {
  FWindow *self = data;
  on_delete_note(NULL, self);
}

static void on_insert_plugin(GSimpleAction *action, GVariant *parameter,
                             gpointer data) {
  FWindow *self = data;
  if (self->note == NULL || self->plugins == NULL || parameter == NULL) {
    return;
  }
  const char *target = g_variant_get_string(parameter, NULL);
  char **parts = g_strsplit(target, ":", 2);
  if (parts[0] != NULL && parts[1] != NULL) {
    FLoadedBlock *block = f_plugins_block(self->plugins, parts[0], parts[1]);
    if (block != NULL) {
      FBlock *item = f_block_new("plugin");
      g_free(item->content.plugin.plugin);
      item->content.plugin.plugin = g_strdup(parts[0]);
      g_free(item->content.plugin.block);
      item->content.plugin.block = g_strdup(parts[1]);
      item->content.plugin.has_height = true;
      item->content.plugin.height = block->default_height;
      json_object_object_add(item->content.plugin.state, "title",
                             json_object_new_string(block->name));
      f_canvas_add_block(self->canvas, item);
    }
  }
  g_strfreev(parts);
}

static void on_create_container_action(GSimpleAction *action,
                                       GVariant *parameter, gpointer data) {
  (void)action;
  FWindow *self = data;
  if (self->note == NULL || parameter == NULL) {
    return;
  }
  const char *name = g_variant_get_string(parameter, NULL);
  FContainerFlow flow;
  if (g_strcmp0(name, "vertical") == 0) {
    flow = F_CONTAINER_VERTICAL;
  } else if (g_strcmp0(name, "horizontal") == 0) {
    flow = F_CONTAINER_HORIZONTAL;
  } else if (g_strcmp0(name, "free") == 0) {
    flow = F_CONTAINER_FREE;
  } else if (g_strcmp0(name, "scroll") == 0) {
    flow = F_CONTAINER_SCROLL;
  } else {
    return;
  }
  double world_x = 0.0;
  double world_y = 0.0;
  f_canvas_pointer_world(self->canvas, &world_x, &world_y);
  if (!f_canvas_create_container(self->canvas, flow, world_x, world_y)) {
    show_error(self,
               "No se pudo crear el contenedor. Selecciona bloques de una "
               "misma región que no estén dentro de otro contenedor.");
  }
}

static void on_recompose(GtkButton *button, FWindow *self) {
  f_canvas_recompose(self->canvas);
}

static void on_grid_toggled(GtkToggleButton *button, FWindow *self) {
  f_canvas_set_grid(self->canvas, gtk_toggle_button_get_active(button));
  f_settings_set_bool(self->settings, "canvas.show_grid",
                      gtk_toggle_button_get_active(button));
  f_settings_save(self->settings, NULL);
}

static void on_snap_toggled(GtkToggleButton *button, FWindow *self) {
  f_canvas_set_snap(self->canvas, gtk_toggle_button_get_active(button));
  f_settings_set_bool(self->settings, "canvas.snap",
                      gtk_toggle_button_get_active(button));
  f_settings_save(self->settings, NULL);
}

static void on_zoom_in(GtkButton *button, FWindow *self) {
  f_canvas_set_zoom(self->canvas, f_canvas_zoom(self->canvas) * 1.2);
}

static void on_zoom_out(GtkButton *button, FWindow *self) {
  f_canvas_set_zoom(self->canvas, f_canvas_zoom(self->canvas) / 1.2);
}

static void on_fit(GtkButton *button, FWindow *self) {
  f_canvas_fit_flow(self->canvas);
}

static void on_add_region(GtkButton *button, FWindow *self) {
  (void)button;
  FDocumentRegion *active = f_canvas_active_document_region(self->canvas);
  double x = active != NULL ? active->x + active->width + 96.0 : 0.0;
  double y = active != NULL ? active->y : 0.0;
  f_canvas_create_document_region(self->canvas, x, y);
}

static void on_duplicate_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_duplicate_active_document_region(self->canvas);
}

static void on_delete_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_delete_active_document_region(self->canvas);
}

static void on_fit_active_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_fit_active_region(self->canvas);
}

static void on_fit_main_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_fit_main_region(self->canvas);
}

static void on_fit_all(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_fit_all(self->canvas);
}

static void on_fit_selection(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_fit_selection(self->canvas);
}

static void on_previous_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_navigate_region(self->canvas, -1);
}

static void on_next_region(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_navigate_region(self->canvas, 1);
}

static void on_align_region_x(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_align_active_region_x(self->canvas);
}

static void on_align_region_y(GtkButton *button, FWindow *self) {
  (void)button;
  f_canvas_align_active_region_y(self->canvas);
}

static void on_document_width_narrow(GtkButton *button, FWindow *self) {
  f_canvas_adjust_document_width(self->canvas, -80.0);
}

static void on_document_width_wide(GtkButton *button, FWindow *self) {
  f_canvas_adjust_document_width(self->canvas, 80.0);
}

static void on_add_text(GtkButton *button, FWindow *self) {
  if (self->note == NULL) {
    return;
  }
  FBlock *block = f_block_text("");
  f_canvas_add_block(self->canvas, block);
  f_canvas_begin_edit(self->canvas, block->id);
}

static void on_add_free_text(GtkButton *button, FWindow *self) {
  (void)button;
  double world_x = 0.0;
  double world_y = 0.0;
  f_canvas_pointer_world(self->canvas, &world_x, &world_y);
  f_canvas_create_free_text(self->canvas, world_x, world_y);
}

static void on_add_table(GtkButton *button, FWindow *self) {
  if (self->note == NULL) {
    return;
  }
  FBlock *block = f_block_new("table");
  f_table_set_cell(&block->content.table, 0, 0, "A");
  f_canvas_add_block(self->canvas, block);
}

static void on_add_drawing(GtkButton *button, FWindow *self) {
  if (self->note == NULL) {
    return;
  }
  FBlock *block = f_block_new("drawing");
  f_canvas_add_block(self->canvas, block);
  f_drawing_editor_open(GTK_WINDOW(self), self->canvas, block);
}

static void create_web_block(FWindow *self, const char *url) {
  if (url == NULL || *url == '\0' || self->note == NULL) {
    return;
  }
  FBlock *block = f_block_new("web");
  g_free(block->content.web.url);
  block->content.web.url = g_strdup(url);
  g_free(block->content.web.title);
  block->content.web.title = g_strdup(url);
  f_canvas_add_block(self->canvas, block);
}

static void on_add_web(GtkButton *button, FWindow *self) {
  show_prompt(self, "Tarjeta web", "URL", "https://", create_web_block);
}

typedef struct {
  FWindow *window;
  double world_x;
  double world_y;
  bool free_placement;
} ImageRequest;

static bool insert_image_from_path(FWindow *self, const char *path,
                                   bool free_placement, double world_x,
                                   double world_y) {
  if (self->repository == NULL) {
    return false;
  }
  char *hash = NULL;
  GError *local = NULL;
  if (!f_assets_import(f_repository_vault(self->repository), path, &hash,
                       &local)) {
    if (local != NULL) {
      show_error(self, local->message);
      g_clear_error(&local);
    }
    return false;
  }
  FBlock *block = f_block_new("image");
  g_free(block->content.image.asset);
  block->content.image.asset = hash;
  g_free(block->content.image.caption);
  block->content.image.caption = g_path_get_basename(path);
  int width = 0;
  int height = 0;
  if (gdk_pixbuf_get_file_info(path, &width, &height) != NULL && height > 0) {
    block->content.image.has_width = true;
    block->content.image.width = 320.0;
    block->content.image.has_height = true;
    block->content.image.height =
        CLAMP(320.0 * (double)height / (double)width, 60.0, 480.0);
  }
  bool anchored = !free_placement &&
                  f_canvas_anchor_block_to_edit_position(self->canvas, block);
  char *resume_block_id = NULL;
  guint32 resume_paragraph = 0;
  guint64 resume_byte_offset = 0;
  if (anchored) {
    resume_block_id = g_strdup(block->composition.anchor.block_id);
    resume_paragraph = block->composition.anchor.paragraph;
    resume_byte_offset = block->composition.anchor.byte_offset;
  }
  if (free_placement && !anchored) {
    f_placement_clear(&block->placement);
    block->placement =
        f_placement_free(world_x, world_y, 340.0,
                         block->content.image.has_height
                             ? block->content.image.height + 24.0
                             : 240.0);
  }
  f_canvas_add_block(self->canvas, block);
  if (anchored) {
    f_canvas_begin_edit_at_position(self->canvas, resume_block_id,
                                    resume_paragraph, resume_byte_offset);
  }
  g_free(resume_block_id);
  return true;
}

static void on_image_chosen(GObject *source, GAsyncResult *result,
                            gpointer data) {
  ImageRequest *request = data;
  FWindow *self = request->window;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                           &error);
  if (file != NULL) {
    char *path = g_file_get_path(file);
    if (path != NULL) {
      insert_image_from_path(self, path, request->free_placement,
                             request->world_x, request->world_y);
    }
    g_free(path);
    g_object_unref(file);
  } else if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                               GTK_DIALOG_ERROR_DISMISSED)) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  g_object_unref(self);
  g_free(request);
}

static void insert_image_from_texture(FWindow *self, GdkTexture *texture,
                                      bool free_placement, double world_x,
                                      double world_y) {
  char *path = NULL;
  int fd = g_file_open_tmp("folio-paste-XXXXXX.png", &path, NULL);
  if (fd < 0) {
    return;
  }
  g_close(fd, NULL);
  if (gdk_texture_save_to_png(texture, path)) {
    guint blocks_before = self->note == NULL ? 0 : self->note->blocks->len;
    if (insert_image_from_path(self, path, free_placement, world_x, world_y) &&
        self->note != NULL && self->note->blocks->len > blocks_before) {
      FBlock *image =
          g_ptr_array_index(self->note->blocks, self->note->blocks->len - 1);
      if (image->kind == F_BLOCK_IMAGE) {
        g_free(image->content.image.caption);
        image->content.image.caption = NULL;
        f_canvas_rebase_editor_word_count(self->canvas);
        schedule_save(self);
      }
    }
  }
  g_unlink(path);
  g_free(path);
}

typedef struct {
  FWindow *window;
  double world_x;
  double world_y;
  bool free_placement;
} PasteRequest;

static void paste_request_free(PasteRequest *request) {
  g_object_unref(request->window);
  g_free(request);
}

static void on_paste_texture(GObject *source, GAsyncResult *result,
                             gpointer data) {
  PasteRequest *request = data;
  GError *error = NULL;
  GdkTexture *texture = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(source),
                                                         result, &error);
  if (texture != NULL) {
    insert_image_from_texture(request->window, texture,
                              request->free_placement, request->world_x,
                              request->world_y);
    g_object_unref(texture);
  }
  g_clear_error(&error);
  paste_request_free(request);
}

static void on_paste_files(GObject *source, GAsyncResult *result,
                           gpointer data) {
  PasteRequest *request = data;
  GError *error = NULL;
  const GValue *value =
      gdk_clipboard_read_value_finish(GDK_CLIPBOARD(source), result, &error);
  if (value != NULL) {
    GdkFileList *list = g_value_get_boxed(value);
    GSList *files = list != NULL ? gdk_file_list_get_files(list) : NULL;
    double offset = 0;
    for (GSList *item = files; item != NULL; item = item->next) {
      char *path = g_file_get_path(item->data);
      int width = 0;
      int height = 0;
      if (path != NULL && gdk_pixbuf_get_file_info(path, &width, &height) != NULL) {
        insert_image_from_path(request->window, path,
                               request->free_placement,
                               request->world_x + offset,
                               request->world_y + offset);
        request->free_placement = TRUE;
        offset += 30;
      }
      g_free(path);
    }
  }
  g_clear_error(&error);
  paste_request_free(request);
}

static void on_canvas_paste(FCanvas *canvas, GdkClipboard *clipboard,
                            FWindow *self) {
  if (self->repository == NULL) {
    return;
  }
  GdkContentFormats *formats = gdk_clipboard_get_formats(clipboard);
  bool has_texture =
      gdk_content_formats_contain_gtype(formats, GDK_TYPE_TEXTURE);
  bool has_files =
      gdk_content_formats_contain_gtype(formats, GDK_TYPE_FILE_LIST);
  FPoint world = f_canvas_widget_to_world(
      self->canvas, gtk_widget_get_width(GTK_WIDGET(self->canvas)) / 2.0,
      gtk_widget_get_height(GTK_WIDGET(self->canvas)) / 2.0);
  PasteRequest *request = g_new0(PasteRequest, 1);
  request->window = g_object_ref(self);
  request->world_x = world.x;
  request->world_y = world.y;
  request->free_placement = !f_canvas_has_edit_position(self->canvas);
  if (has_texture) {
    gdk_clipboard_read_texture_async(clipboard, NULL, on_paste_texture,
                                    request);
  } else if (has_files) {
    gdk_clipboard_read_value_async(clipboard, GDK_TYPE_FILE_LIST,
                                   G_PRIORITY_DEFAULT, NULL, on_paste_files,
                                   request);
  } else {
    paste_request_free(request);
  }
}

static void pick_image(FWindow *self, bool free_placement, double world_x,
                       double world_y) {
  if (self->repository == NULL) {
    return;
  }
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Insertar imagen");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "Imágenes");
  const char *const suffixes[] = {"png", "jpg", "jpeg", "webp", "gif",
                                  "bmp", "svg", "tif", "tiff", NULL};
  for (const char *const *suffix = suffixes; *suffix != NULL; suffix++) {
    gtk_file_filter_add_suffix(filter, *suffix);
  }
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  ImageRequest *request = g_new0(ImageRequest, 1);
  request->window = g_object_ref(self);
  request->free_placement = free_placement;
  request->world_x = world_x;
  request->world_y = world_y;
  gtk_file_dialog_open(dialog, GTK_WINDOW(self), NULL, on_image_chosen,
                       request);
  g_object_unref(dialog);
  g_object_unref(filters);
  g_object_unref(filter);
}

static void on_add_image(GtkButton *button, FWindow *self) {
  pick_image(self, false, 0, 0);
}

static void on_image_composition_mode(GtkButton *button, FWindow *self) {
  FCompositionMode mode = (FCompositionMode)GPOINTER_TO_INT(
      g_object_get_data(G_OBJECT(button), "composition-mode"));
  f_canvas_set_composition_mode(self->canvas, mode);
  on_selection_changed(self->canvas, self);
}

static GtkWidget *build_composition_controls(FWindow *self) {
  GtkWidget *items = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  const struct {
    const char *label;
    const char *accessible_label;
    FCompositionMode mode;
  } modes[] = {
      {"Izquierda", "Flotar a la izquierda", F_COMPOSITION_FLOAT_LEFT},
      {"Derecha", "Flotar a la derecha", F_COMPOSITION_FLOAT_RIGHT},
      {"Ancho completo", "Ancho completo", F_COMPOSITION_FULL_WIDTH},
      {"En flujo", "En flujo", F_COMPOSITION_FLOW},
      {"Libre", "Libre en el canvas", F_COMPOSITION_FREE}};
  GtkToggleButton *group = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
    GtkToggleButton *item =
        GTK_TOGGLE_BUTTON(gtk_toggle_button_new_with_label(modes[i].label));
    if (group == NULL) {
      group = item;
    } else {
      gtk_toggle_button_set_group(item, group);
    }
    gtk_widget_add_css_class(GTK_WIDGET(item), "flat");
    gtk_widget_set_tooltip_text(GTK_WIDGET(item),
                                modes[i].accessible_label);
    set_accessible_label(GTK_WIDGET(item), modes[i].accessible_label);
    g_object_set_data(G_OBJECT(item), "composition-mode",
                      GINT_TO_POINTER(modes[i].mode));
    g_signal_connect(item, "clicked",
                     G_CALLBACK(on_image_composition_mode), self);
    gtk_box_append(GTK_BOX(items), GTK_WIDGET(item));
  }
  gtk_widget_set_visible(items, FALSE);
  return items;
}

static gboolean on_file_dropped(GtkDropTarget *target, const GValue *value,
                               double x, double y, FWindow *self) {
  if (self->repository == NULL ||
      !G_VALUE_HOLDS(value, G_TYPE_FILE)) {
    return FALSE;
  }
  GFile *file = g_value_get_object(value);
  char *path = file != NULL ? g_file_get_path(file) : NULL;
  if (path == NULL) {
    return FALSE;
  }
  int width = 0;
  int height = 0;
  if (gdk_pixbuf_get_file_info(path, &width, &height) == NULL) {
    g_free(path);
    return FALSE;
  }
  FPoint world = f_canvas_widget_to_world(self->canvas, x, y);
  bool inserted = insert_image_from_path(
      self, path, !f_canvas_has_edit_position(self->canvas), world.x, world.y);
  g_free(path);
  return inserted;
}

static gboolean on_texture_dropped(GtkDropTarget *target, const GValue *value,
                                 double x, double y, FWindow *self) {
  if (self->repository == NULL ||
      !G_VALUE_HOLDS(value, GDK_TYPE_TEXTURE)) {
    return FALSE;
  }
  GdkTexture *texture = g_value_get_object(value);
  FPoint world = f_canvas_widget_to_world(self->canvas, x, y);
  insert_image_from_texture(self, texture,
                            !f_canvas_has_edit_position(self->canvas), world.x,
                            world.y);
  return TRUE;
}

static void on_align_item(GtkButton *button, FWindow *self) {
  int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "align-mode"));
  f_canvas_align_selection(self->canvas, mode);
  gtk_popover_popdown(GTK_POPOVER(self->align_popover));
}

static void on_align(GtkButton *button, FWindow *self) {
  gtk_popover_popup(GTK_POPOVER(self->align_popover));
}

static void on_edit_drawing(FCanvas *canvas, const char *block_id, FWindow *self) {
  FBlock *block = current_block(self, block_id);
  if (block != NULL) {
    f_drawing_editor_open(GTK_WINDOW(self), self->canvas, block);
  }
}

static void on_edit_table(FCanvas *canvas, const char *block_id, FWindow *self) {
  FBlock *block = current_block(self, block_id);
  if (block != NULL) {
    f_table_editor_open(GTK_WINDOW(self), self->canvas, block);
  }
}

static void on_open_web(FCanvas *canvas, const char *block_id, FWindow *self) {
  FBlock *block = current_block(self, block_id);
  if (block == NULL || block->kind != F_BLOCK_WEB ||
      block->content.web.url == NULL || *block->content.web.url == '\0') {
    return;
  }
  if (f_settings_bool(self->settings, "web.enabled", true) &&
      f_canvas_open_web(self->canvas, block_id)) {
    return;
  }
  GError *error = NULL;
  if (!g_app_info_launch_default_for_uri(block->content.web.url, NULL, &error)) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
  }
}

static void media_dialog_destroy(GtkWidget *widget, GtkMediaStream *media) {
  gtk_media_stream_pause(media);
}

static void show_media_player(FWindow *self, const char *path, bool video) {
  GtkWidget *dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(dialog), video ? "Vídeo" : "Audio");
  gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(dialog), video ? 720 : 420,
                              video ? 480 : 120);
  GtkMediaStream *media = gtk_media_file_new_for_filename(path);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(box, 10);
  gtk_widget_set_margin_end(box, 10);
  gtk_widget_set_margin_top(box, 10);
  gtk_widget_set_margin_bottom(box, 10);
  gtk_window_set_child(GTK_WINDOW(dialog), box);
  if (video) {
    GtkWidget *view = gtk_video_new();
    gtk_video_set_media_stream(GTK_VIDEO(view), GTK_MEDIA_STREAM(media));
    gtk_video_set_autoplay(GTK_VIDEO(view), TRUE);
    gtk_widget_set_vexpand(view, TRUE);
    gtk_widget_set_hexpand(view, TRUE);
    gtk_box_append(GTK_BOX(box), view);
  } else {
    GtkWidget *controls = gtk_media_controls_new(GTK_MEDIA_STREAM(media));
    gtk_widget_set_vexpand(controls, TRUE);
    gtk_box_append(GTK_BOX(box), controls);
  }
  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  GtkWidget *close = gtk_button_new_with_label("Cerrar");
  g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                          dialog);
  gtk_box_append(GTK_BOX(bottom), spacer);
  gtk_box_append(GTK_BOX(bottom), close);
  gtk_box_append(GTK_BOX(box), bottom);
  g_signal_connect(dialog, "destroy", G_CALLBACK(media_dialog_destroy), media);
  gtk_media_stream_play(GTK_MEDIA_STREAM(media));
  gtk_window_present(GTK_WINDOW(dialog));
}

static void on_open_asset(FCanvas *canvas, const char *block_id, FWindow *self) {
  FBlock *block = current_block(self, block_id);
  if (block == NULL || self->repository == NULL) {
    return;
  }
  const char *hash = NULL;
  switch (block->kind) {
    case F_BLOCK_IMAGE: hash = block->content.image.asset; break;
    case F_BLOCK_FILE: hash = block->content.file.asset; break;
    case F_BLOCK_AUDIO: hash = block->content.audio.asset; break;
    case F_BLOCK_VIDEO: hash = block->content.video.asset; break;
    default: return;
  }
  char *path = f_repository_asset_path(self->repository, hash);
  if (path == NULL) {
    show_error(self, "No encontramos este archivo");
    return;
  }
  if (block->kind == F_BLOCK_AUDIO || block->kind == F_BLOCK_VIDEO) {
    show_media_player(self, path, block->kind == F_BLOCK_VIDEO);
    g_free(path);
    return;
  }
  char *uri = g_filename_to_uri(path, NULL, NULL);
  GError *error = NULL;
  if (uri != NULL && !g_app_info_launch_default_for_uri(uri, NULL, &error)) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
  }
  g_free(uri);
  g_free(path);
}

/* ---------------------------------------------------------- file dialogs */

typedef enum { PICK_OPEN_VAULT = 0, PICK_CREATE_VAULT } PickKind;

typedef struct {
  FWindow *window;
  PickKind kind;
} PickRequest;

static void on_pick_done(GObject *source, GAsyncResult *result, gpointer data) {
  PickRequest *request = data;
  FWindow *self = request->window;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source),
                                                    result, &error);
  if (file != NULL) {
    char *path = g_file_get_path(file);
    if (request->kind == PICK_OPEN_VAULT) {
      GError *local = NULL;
      if (!f_window_open_vault(self, path, &local)) {
        if (local != NULL) {
          show_error(self, local->message);
          g_clear_error(&local);
        }
      }
    } else {
      GError *local = NULL;
      char *name = g_path_get_basename(path);
      FVault *vault = f_vault_init(path, name, &local);
      g_free(name);
      if (vault == NULL) {
        if (local != NULL) {
          show_error(self, local->message);
          g_clear_error(&local);
        }
      } else {
        f_vault_free(vault);
        if (!f_window_open_vault(self, path, &local)) {
          if (local != NULL) {
            show_error(self, local->message);
            g_clear_error(&local);
          }
        }
      }
    }
    g_free(path);
    g_object_unref(file);
  } else if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                               GTK_DIALOG_ERROR_DISMISSED)) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  g_object_unref(self);
  g_free(request);
}

static void pick_folder(FWindow *self, PickKind kind) {
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, kind == PICK_OPEN_VAULT ? "Abrir bóveda"
                                                            : "Crear bóveda");
  PickRequest *request = g_new0(PickRequest, 1);
  request->window = g_object_ref(self);
  request->kind = kind;
  gtk_file_dialog_select_folder(dialog, GTK_WINDOW(self), NULL, on_pick_done,
                                request);
  g_object_unref(dialog);
}

static void on_open_vault(GSimpleAction *action, GVariant *parameter,
                          gpointer data) {
  FWindow *self = data;
  pick_folder(self, PICK_OPEN_VAULT);
}

static void on_create_vault(GSimpleAction *action, GVariant *parameter,
                            gpointer data) {
  FWindow *self = data;
  pick_folder(self, PICK_CREATE_VAULT);
}

typedef struct {
  FWindow *window;
  FExportFormat format;
} ExportRequest;

static void on_export_done(GObject *source, GAsyncResult *result, gpointer data) {
  ExportRequest *request = data;
  FWindow *self = request->window;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result,
                                           &error);
  if (file != NULL) {
    char *path = g_file_get_path(file);
    flush_save(self);
    GError *local = NULL;
    if (self->note != NULL &&
        f_export_note(self->note, request->format, path,
                      f_repository_vault(self->repository), &local)) {
      char *message = g_strdup_printf("Exportado a %s", path);
      set_status(self, message);
      g_free(message);
    } else if (local != NULL) {
      show_error(self, local->message);
      g_clear_error(&local);
    }
    g_free(path);
    g_object_unref(file);
  } else if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                               GTK_DIALOG_ERROR_DISMISSED)) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  g_object_unref(self);
  g_free(request);
}

static void export_current(FWindow *self, FExportFormat format) {
  if (self->note == NULL) {
    return;
  }
  GtkFileDialog *dialog = gtk_file_dialog_new();
  char *title = f_note_display_title(self->note);
  char *suggested = g_strdup_printf("%s.%s", title, f_export_extension(format));
  g_free(title);
  gtk_file_dialog_set_initial_name(dialog, suggested);
  g_free(suggested);
  gtk_file_dialog_set_title(dialog, "Exportar nota");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, f_export_label(format));
  gtk_file_filter_add_suffix(filter, f_export_extension(format));
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  ExportRequest *request = g_new0(ExportRequest, 1);
  request->window = g_object_ref(self);
  request->format = format;
  gtk_file_dialog_save(dialog, GTK_WINDOW(self), NULL, on_export_done, request);
  g_object_unref(dialog);
  g_object_unref(filters);
  g_object_unref(filter);
}

static void on_export_md(GSimpleAction *action, GVariant *parameter,
                         gpointer data) {
  FWindow *self = data;
  export_current(self, F_EXPORT_MARKDOWN);
}

static void on_export_html(GSimpleAction *action, GVariant *parameter,
                           gpointer data) {
  FWindow *self = data;
  export_current(self, F_EXPORT_HTML);
}

static void on_export_pdf(GSimpleAction *action, GVariant *parameter,
                          gpointer data) {
  FWindow *self = data;
  export_current(self, F_EXPORT_PDF);
}

static void on_import_markdown_chosen(GObject *source, GAsyncResult *result,
                                      gpointer data) {
  FWindow *self = data;
  GError *error = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result,
                                           &error);
  if (file != NULL) {
    char *path = g_file_get_path(file);
    gsize length = 0;
    char *bytes = NULL;
    if (path != NULL &&
        g_file_get_contents(path, &bytes, &length, NULL)) {
      char *title = g_path_get_basename(path);
      FNote *note = f_import_markdown(bytes, title);
      g_free(title);
      g_free(bytes);
      if (self->book_id != NULL) {
        GError *local = NULL;
        if (f_repository_save_note(self->repository, self->book_id, note,
                                   &local)) {
          char *id = g_strdup(note->id);
          f_note_free(note);
          refresh_notes(self);
          open_note(self, self->book_id, id);
          g_free(id);
        } else if (local != NULL) {
          show_error(self, local->message);
          g_clear_error(&local);
          f_note_free(note);
        }
      } else {
        f_note_free(note);
        show_error(self, "Selecciona un libro antes de importar");
      }
    }
    g_free(path);
    g_object_unref(file);
  } else if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                               GTK_DIALOG_ERROR_DISMISSED)) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  g_object_unref(self);
}

static void on_import_markdown(GSimpleAction *action, GVariant *parameter,
                               gpointer data) {
  FWindow *self = data;
  if (self->repository == NULL) {
    return;
  }
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Importar Markdown");
  GtkFileFilter *filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, "Markdown");
  gtk_file_filter_add_suffix(filter, "md");
  gtk_file_filter_add_suffix(filter, "markdown");
  gtk_file_filter_add_suffix(filter, "txt");
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
  gtk_file_dialog_set_default_filter(dialog, filter);
  gtk_file_dialog_open(dialog, GTK_WINDOW(self), NULL,
                       on_import_markdown_chosen, g_object_ref(self));
  g_object_unref(dialog);
  g_object_unref(filters);
  g_object_unref(filter);
}

static void on_rebuild_index(GSimpleAction *action, GVariant *parameter,
                             gpointer data) {
  FWindow *self = data;
  if (self->repository == NULL) {
    return;
  }
  set_status(self, "Reconstruyendo el índice…");
  GError *error = NULL;
  if (f_repository_rebuild_index(self->repository, &error)) {
    set_status(self, "Índice reconstruido");
  } else {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
  }
}

/* ---------------------------------------------------------- preferences */

typedef struct {
  FWindow *window;
  GtkWidget *dialog;
  GtkWidget *theme;
  GtkWidget *grid;
  GtkWidget *snap;
  GtkWidget *cutoff;
  GtkWidget *timezone;
  GtkWidget *autosave;
  GtkWidget *backups;
  GtkWidget *backup_keep;
  GtkWidget *backup_interval;
  GtkWidget *daily_title_format;
  GtkWidget *daily_enabled;
} Preferences;

static void preferences_free(Preferences *prefs) {
  g_free(prefs);
}

static void on_preferences_save(GtkButton *button, Preferences *prefs) {
  FWindow *self = prefs->window;
  GtkStringObject *theme = GTK_STRING_OBJECT(
      gtk_drop_down_get_selected_item(GTK_DROP_DOWN(prefs->theme)));
  f_settings_set_string(self->settings, "appearance.theme",
                        theme == NULL ? "system" : gtk_string_object_get_string(theme));
  f_settings_set_bool(self->settings, "canvas.show_grid",
                      gtk_switch_get_active(GTK_SWITCH(prefs->grid)));
  f_settings_set_bool(self->settings, "canvas.snap",
                      gtk_switch_get_active(GTK_SWITCH(prefs->snap)));
  f_settings_set_int(self->settings, "daily.cutoff_hour",
                     (int64_t)gtk_spin_button_get_value_as_int(
                         GTK_SPIN_BUTTON(prefs->cutoff)));
  f_settings_set_string(
      self->settings, "daily.timezone",
      gtk_editable_get_text(GTK_EDITABLE(prefs->timezone)));
  f_settings_set_int(self->settings, "editor.autosave_ms",
                     (int64_t)gtk_spin_button_get_value_as_int(
                         GTK_SPIN_BUTTON(prefs->autosave)));
  f_settings_set_bool(
      self->settings, "backups.enabled",
      gtk_switch_get_active(GTK_SWITCH(prefs->backups)));
  f_settings_set_int(self->settings, "backups.keep",
                     (int64_t)gtk_spin_button_get_value_as_int(
                         GTK_SPIN_BUTTON(prefs->backup_keep)));
  f_settings_set_int(self->settings, "backups.interval_minutes",
                     (int64_t)gtk_spin_button_get_value_as_int(
                         GTK_SPIN_BUTTON(prefs->backup_interval)));
  {
    const char *format =
        gtk_editable_get_text(GTK_EDITABLE(prefs->daily_title_format));
    char *probe = f_time_title_for_date("2026-01-15", format);
    if (probe == NULL) {
      show_error(self,
                 "Formato de título diario inválido. Códigos: "
                 "%Y %y %m %d %e %B %b %A %a %F %j %%");
      return;
    }
    g_free(probe);
    f_settings_set_string(self->settings, "daily.title_format", format);
  }
  f_settings_set_bool(
      self->settings, "daily.enabled",
      gtk_switch_get_active(GTK_SWITCH(prefs->daily_enabled)));
  f_settings_save(self->settings, NULL);
  apply_theme(self);
  f_canvas_set_grid(self->canvas,
                    gtk_switch_get_active(GTK_SWITCH(prefs->grid)));
  f_canvas_set_snap(self->canvas,
                    gtk_switch_get_active(GTK_SWITCH(prefs->snap)));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(self->grid_button),
                              gtk_switch_get_active(GTK_SWITCH(prefs->grid)));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(self->snap_button),
                              gtk_switch_get_active(GTK_SWITCH(prefs->snap)));
  gtk_window_destroy(GTK_WINDOW(prefs->dialog));
  schedule_state_save(self);
}

static GtkWidget *prefs_row(GtkWidget *grid, int row, const char *label,
                           GtkWidget *control) {
  GtkWidget *caption = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(caption), 0);
  gtk_widget_set_hexpand(control, TRUE);
  gtk_grid_attach(GTK_GRID(grid), caption, 0, row, 1, 1);
  gtk_grid_attach(GTK_GRID(grid), control, 1, row, 1, 1);
  return control;
}

static void on_preferences(GSimpleAction *action, GVariant *parameter,
                           gpointer data) {
  FWindow *self = data;
  Preferences *prefs = g_new0(Preferences, 1);
  prefs->window = self;
  prefs->dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(prefs->dialog), "Preferencias");
  gtk_window_set_modal(GTK_WINDOW(prefs->dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(prefs->dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(prefs->dialog), 460, -1);
  g_object_set_data_full(G_OBJECT(prefs->dialog), "preferences", prefs,
                         (GDestroyNotify)preferences_free);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start(box, 18);
  gtk_widget_set_margin_end(box, 18);
  gtk_widget_set_margin_top(box, 18);
  gtk_widget_set_margin_bottom(box, 18);
  gtk_window_set_child(GTK_WINDOW(prefs->dialog), box);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
  gtk_box_append(GTK_BOX(box), grid);

  const char *themes[] = {"system", "light", "dark", NULL};
  prefs->theme = gtk_drop_down_new_from_strings(themes);
  const char *current_theme =
      f_settings_string(self->settings, "appearance.theme", "system");
  for (guint i = 0; i < 3; i++) {
    if (strcmp(themes[i], current_theme) == 0) {
      gtk_drop_down_set_selected(GTK_DROP_DOWN(prefs->theme), i);
      break;
    }
  }
  prefs_row(grid, 0, "Tema", prefs->theme);

  prefs->grid = gtk_switch_new();
  gtk_switch_set_active(
      GTK_SWITCH(prefs->grid),
      f_settings_bool(self->settings, "canvas.show_grid", false));
  prefs_row(grid, 1, "Cuadrícula", prefs->grid);

  prefs->snap = gtk_switch_new();
  gtk_switch_set_active(
      GTK_SWITCH(prefs->snap),
      f_settings_bool(self->settings, "canvas.snap", true));
  prefs_row(grid, 2, "Guías inteligentes", prefs->snap);

  prefs->cutoff = gtk_spin_button_new_with_range(0, 23, 1);
  gtk_spin_button_set_value(
      GTK_SPIN_BUTTON(prefs->cutoff),
      (double)f_settings_int(self->settings, "daily.cutoff_hour", 4));
  prefs_row(grid, 3, "Hora de corte del día", prefs->cutoff);

  prefs->timezone = gtk_entry_new();
  gtk_editable_set_text(
      GTK_EDITABLE(prefs->timezone),
      f_settings_string(self->settings, "daily.timezone", "system"));
  prefs_row(grid, 4, "Zona horaria (IANA)", prefs->timezone);

  prefs->autosave = gtk_spin_button_new_with_range(200, 10000, 100);
  gtk_spin_button_set_value(
      GTK_SPIN_BUTTON(prefs->autosave),
      (double)f_settings_int(self->settings, "editor.autosave_ms", 800));
  prefs_row(grid, 5, "Autoguardado (ms)", prefs->autosave);

  prefs->backups = gtk_switch_new();
  gtk_switch_set_active(
      GTK_SWITCH(prefs->backups),
      f_settings_bool(self->settings, "backups.enabled", true));
  prefs_row(grid, 6, "Copias de seguridad automáticas", prefs->backups);

  prefs->backup_keep = gtk_spin_button_new_with_range(1, 30, 1);
  gtk_spin_button_set_value(
      GTK_SPIN_BUTTON(prefs->backup_keep),
      (double)f_settings_int(self->settings, "backups.keep", 7));
  prefs_row(grid, 7, "Copias a conservar", prefs->backup_keep);

  prefs->backup_interval = gtk_spin_button_new_with_range(5, 1440, 5);
  gtk_spin_button_set_value(
      GTK_SPIN_BUTTON(prefs->backup_interval),
      (double)f_settings_int(self->settings, "backups.interval_minutes", 60));
  prefs_row(grid, 8, "Intervalo entre copias (min)", prefs->backup_interval);

  prefs->daily_title_format = gtk_entry_new();
  gtk_editable_set_text(
      GTK_EDITABLE(prefs->daily_title_format),
      f_settings_string(self->settings, "daily.title_format", "%d/%m/%Y"));
  gtk_widget_set_tooltip_text(
      prefs->daily_title_format,
      "Códigos: %Y año, %m mes, %d día, %B mes en texto, %A día de la semana, %F fecha ISO");
  prefs_row(grid, 9, "Formato de título diario", prefs->daily_title_format);

  prefs->daily_enabled = gtk_switch_new();
  gtk_switch_set_active(
      GTK_SWITCH(prefs->daily_enabled),
      f_settings_bool(self->settings, "daily.enabled", true));
  prefs_row(grid, 10, "Libros diarios activados", prefs->daily_enabled);

  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *cancel = gtk_button_new_with_label("Cancelar");
  g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                           prefs->dialog);
  GtkWidget *save = gtk_button_new_with_label("Guardar");
  gtk_widget_add_css_class(save, "suggested-action");
  g_signal_connect(save, "clicked", G_CALLBACK(on_preferences_save), prefs);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), save);
  gtk_box_append(GTK_BOX(box), buttons);

  attach_escape_close(prefs->dialog);
  gtk_window_present(GTK_WINDOW(prefs->dialog));
}

static void on_quit(GSimpleAction *action, GVariant *parameter, gpointer data) {
  FWindow *self = data;
  gtk_window_close(GTK_WINDOW(self));
}

static void on_about(GSimpleAction *action, GVariant *parameter, gpointer data) {
  FWindow *self = data;
  GtkAlertDialog *alert = gtk_alert_dialog_new("Folio %s", "1.0.2");
  gtk_alert_dialog_set_detail(
      alert,
      "Notas libres sobre un lienzo infinito.\n"
      "Migración de Rust a C11 + GTK4 + Cairo/Pango.\n"
      "Licencia GPL-3.0-or-later.");
  gtk_alert_dialog_show(alert, GTK_WINDOW(self));
  g_object_unref(alert);
}

static void on_system_dark_changed(GObject *object, GParamSpec *pspec,
                                   gpointer user_data) {
  (void)object;
  (void)pspec;
  apply_theme((FWindow *)user_data);
}

static void apply_theme(FWindow *self) {
  const char *theme =
      f_settings_string(self->settings, "appearance.theme", "system");
  AdwStyleManager *manager = adw_style_manager_get_default();
  /* Live system light/dark switches repaint canvas and plugins alike. */
  static bool dark_hook_installed = false;
  if (!dark_hook_installed) {
    dark_hook_installed = true;
    g_signal_connect(manager, "notify::dark",
                     G_CALLBACK(on_system_dark_changed), self);
  }
  if (strcmp(theme, "dark") == 0) {
    adw_style_manager_set_color_scheme(manager, ADW_COLOR_SCHEME_FORCE_DARK);
  } else if (strcmp(theme, "light") == 0) {
    adw_style_manager_set_color_scheme(manager, ADW_COLOR_SCHEME_FORCE_LIGHT);
  } else {
    adw_style_manager_set_color_scheme(manager, ADW_COLOR_SCHEME_DEFAULT);
  }
  bool dark = adw_style_manager_get_dark(manager);
  if (self->canvas != NULL) {
    f_canvas_set_theme(self->canvas, f_theme_for(dark));
  }
  f_plugins_set_theme_dark(dark);
}

/* ---------------------------------------------------------- UI assembly */

static void on_welcome_open(GtkButton *button, FWindow *self) {
  pick_folder(self, PICK_OPEN_VAULT);
}

static void on_welcome_create(GtkButton *button, FWindow *self) {
  pick_folder(self, PICK_CREATE_VAULT);
}

static GtkWidget *build_welcome(FWindow *self) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
  GtkWidget *title = gtk_label_new("Folio");
  gtk_widget_add_css_class(title, "title-1");
  gtk_box_append(GTK_BOX(box), title);
  GtkWidget *subtitle =
      gtk_label_new("Notas libres sobre un lienzo infinito");
  gtk_widget_add_css_class(subtitle, "caption");
  gtk_box_append(GTK_BOX(box), subtitle);
  GtkWidget *hint = gtk_label_new(
      "Una bóveda guarda tus libros y notas en archivos JSON locales.\n"
      "Puedes abrir una existente o crear una nueva.");
  gtk_label_set_justify(GTK_LABEL(hint), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class(hint, "caption");
  gtk_box_append(GTK_BOX(box), hint);
  GtkWidget *open = gtk_button_new_with_label("Abrir bóveda");
  gtk_widget_add_css_class(open, "suggested-action");
  gtk_widget_set_size_request(open, 240, -1);
  g_signal_connect(open, "clicked", G_CALLBACK(on_welcome_open), self);
  gtk_box_append(GTK_BOX(box), open);
  GtkWidget *create = gtk_button_new_with_label("Crear bóveda");
  gtk_widget_set_size_request(create, 240, -1);
  g_signal_connect(create, "clicked", G_CALLBACK(on_welcome_create), self);
  gtk_box_append(GTK_BOX(box), create);
  return box;
}

static void set_accessible_label(GtkWidget *widget, const char *label) {
  gtk_accessible_update_property(GTK_ACCESSIBLE(widget),
                                 GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

static GtkWidget *build_toolbar_button(const char *icon, const char *tooltip,
                                       GCallback callback, FWindow *self) {
  GtkWidget *button = gtk_button_new_from_icon_name(icon);
  gtk_widget_set_tooltip_text(button, tooltip);
  set_accessible_label(button, tooltip);
  gtk_widget_add_css_class(button, "flat");
  g_signal_connect(button, "clicked", callback, self);
  return button;
}

static GtkWidget *build_workspace(FWindow *self) {
  GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_set_position(GTK_PANED(paned), 210);

  /* Sidebar de libros. */
  GtkWidget *sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(sidebar, 6);
  gtk_widget_set_margin_end(sidebar, 6);
  gtk_widget_set_margin_top(sidebar, 6);
  gtk_widget_set_margin_bottom(sidebar, 6);
  GtkWidget *sidebar_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *sidebar_title = gtk_label_new("Libros");
  gtk_label_set_xalign(GTK_LABEL(sidebar_title), 0);
  gtk_widget_add_css_class(sidebar_title, "heading");
  gtk_box_append(GTK_BOX(sidebar_header), sidebar_title);
  GtkWidget *new_book = gtk_button_new_from_icon_name("list-add-symbolic");
  gtk_widget_add_css_class(new_book, "flat");
  gtk_widget_set_hexpand(new_book, FALSE);
  g_signal_connect(new_book, "clicked", G_CALLBACK(on_new_book_button), self);
  gtk_box_append(GTK_BOX(sidebar_header), new_book);
  gtk_box_append(GTK_BOX(sidebar), sidebar_header);
  GtkWidget *books_scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(books_scroll, TRUE);
  self->book_list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->book_list),
                                  GTK_SELECTION_SINGLE);
  gtk_widget_add_css_class(self->book_list, "navigation-sidebar");
  g_signal_connect(self->book_list, "row-activated",
                   G_CALLBACK(on_book_activated), self);
  g_signal_connect(self->book_list, "row-selected",
                   G_CALLBACK(on_book_row_selected), self);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(books_scroll),
                                self->book_list);
  gtk_box_append(GTK_BOX(sidebar), books_scroll);
  GtkWidget *today = gtk_button_new_with_label("Libro de hoy");
  g_signal_connect(today, "clicked", G_CALLBACK(on_today_button), self);
  gtk_box_append(GTK_BOX(sidebar), today);
  gtk_paned_set_start_child(GTK_PANED(paned), sidebar);

  /* Notas + editor. */
  GtkWidget *right_paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_set_position(GTK_PANED(right_paned), 280);

  GtkWidget *notes_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(notes_pane, 6);
  gtk_widget_set_margin_end(notes_pane, 6);
  gtk_widget_set_margin_top(notes_pane, 6);
  gtk_widget_set_margin_bottom(notes_pane, 6);
  self->search_entry = gtk_search_entry_new();
  gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(self->search_entry),
                                        "Buscar en la bóveda");
  g_signal_connect(self->search_entry, "search-changed",
                   G_CALLBACK(on_search_changed), self);
  gtk_box_append(GTK_BOX(notes_pane), self->search_entry);
  self->notes_header = gtk_label_new("Notas");
  gtk_label_set_xalign(GTK_LABEL(self->notes_header), 0);
  gtk_widget_add_css_class(self->notes_header, "heading");
  gtk_box_append(GTK_BOX(notes_pane), self->notes_header);
  GtkWidget *notes_scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(notes_scroll, TRUE);
  self->note_list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(self->note_list),
                                  GTK_SELECTION_SINGLE);
  gtk_widget_add_css_class(self->note_list, "navigation-sidebar");
  g_signal_connect(self->note_list, "row-activated",
                   G_CALLBACK(on_note_activated), self);
  g_signal_connect(self->note_list, "row-selected",
                   G_CALLBACK(on_note_row_selected), self);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(notes_scroll),
                                self->note_list);
  gtk_box_append(GTK_BOX(notes_pane), notes_scroll);
  GtkWidget *new_note = gtk_button_new_with_label("Nueva nota");
  gtk_widget_add_css_class(new_note, "suggested-action");
  g_signal_connect(new_note, "clicked", G_CALLBACK(on_new_note), self);
  gtk_box_append(GTK_BOX(notes_pane), new_note);
  gtk_paned_set_start_child(GTK_PANED(right_paned), notes_pane);

  GtkWidget *editor_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *note_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_start(note_header, 10);
  gtk_widget_set_margin_end(note_header, 10);
  gtk_widget_set_margin_top(note_header, 8);
  gtk_widget_set_margin_bottom(note_header, 4);
  self->title_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(self->title_entry), "Sin título");
  g_object_set(self->title_entry, "width-chars", 4, NULL);
  gtk_widget_set_hexpand(self->title_entry, TRUE);
  g_signal_connect(self->title_entry, "changed",
                   G_CALLBACK(on_title_changed), self);
  gtk_box_append(GTK_BOX(note_header), self->title_entry);
  self->composition_controls = build_composition_controls(self);
  gtk_box_append(GTK_BOX(note_header), self->composition_controls);
  self->delete_button = gtk_button_new_from_icon_name("user-trash-symbolic");
  gtk_widget_set_tooltip_text(self->delete_button, "Eliminar nota");
  gtk_widget_add_css_class(self->delete_button, "flat");
  g_signal_connect(self->delete_button, "clicked", G_CALLBACK(on_delete_note),
                   self);
  gtk_box_append(GTK_BOX(note_header), self->delete_button);
  gtk_box_append(GTK_BOX(editor_pane), note_header);

  GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  self->toolbar = toolbar;
  gtk_widget_set_margin_start(toolbar, 8);
  gtk_widget_set_margin_end(toolbar, 8);
  gtk_widget_set_margin_bottom(toolbar, 4);
  GtkWidget *add_text = build_toolbar_button("insert-text-symbolic",
                                             "Añadir texto", G_CALLBACK(on_add_text), self);
  GtkWidget *add_free_text = build_toolbar_button(
      "insert-text-symbolic", "Texto libre en puntero (Ctrl+Alt+T)",
      G_CALLBACK(on_add_free_text), self);
  GtkWidget *add_image = build_toolbar_button(
      "image-x-generic-symbolic", "Añadir imagen", G_CALLBACK(on_add_image), self);
  GtkWidget *add_region = build_toolbar_button(
      "tab-new-symbolic",
      "Crear región: Ctrl+Alt+N al lado; Ctrl+Alt+Shift+N bajo el puntero",
      G_CALLBACK(on_add_region), self);
  GtkWidget *duplicate_region = build_toolbar_button(
      "edit-copy-symbolic",
      "Duplicar región con contenido independiente (Ctrl+Alt+D)",
      G_CALLBACK(on_duplicate_region), self);
  GtkWidget *delete_region = build_toolbar_button(
      "user-trash-symbolic", "Eliminar región y miembros (se puede deshacer)",
      G_CALLBACK(on_delete_region), self);
  GtkWidget *fit_region = build_toolbar_button(
      "zoom-fit-best-symbolic", "Encuadrar región activa",
      G_CALLBACK(on_fit_active_region), self);
  GtkWidget *fit_main_region = build_toolbar_button(
      "go-home-symbolic", "Regresar al documento principal",
      G_CALLBACK(on_fit_main_region), self);
  GtkWidget *fit_all = build_toolbar_button(
      "zoom-fit-best-symbolic", "Encuadrar todo el canvas (Ctrl+Alt+F)",
      G_CALLBACK(on_fit_all), self);
  GtkWidget *fit_selection = build_toolbar_button(
      "zoom-fit-best-symbolic",
      "Encuadrar selección (Ctrl+Alt+Mayús+F)",
      G_CALLBACK(on_fit_selection), self);
  GtkWidget *previous_region = build_toolbar_button(
      "go-previous-symbolic", "Región anterior (Ctrl+PageUp)",
      G_CALLBACK(on_previous_region), self);
  GtkWidget *next_region = build_toolbar_button(
      "go-next-symbolic", "Región siguiente (Ctrl+PageDown)",
      G_CALLBACK(on_next_region), self);
  GtkWidget *align_region_x = build_toolbar_button(
      "object-flip-horizontal-symbolic",
      "Alinear bordes izquierdos (Ctrl+Alt+L)",
      G_CALLBACK(on_align_region_x), self);
  GtkWidget *align_region_y = build_toolbar_button(
      "object-flip-vertical-symbolic",
      "Alinear bordes superiores (Ctrl+Alt+Mayús+L)",
      G_CALLBACK(on_align_region_y), self);
  GtkWidget *region_menu = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(region_menu),
                                "view-grid-symbolic");
  gtk_widget_set_tooltip_text(region_menu, "Acciones de regiones");
  set_accessible_label(region_menu, "Acciones de regiones");
  gtk_widget_add_css_class(region_menu, "flat");
  GtkWidget *region_popover = gtk_popover_new();
  GtkWidget *region_actions = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_margin_top(region_actions, 8);
  gtk_widget_set_margin_bottom(region_actions, 8);
  gtk_widget_set_margin_start(region_actions, 8);
  gtk_widget_set_margin_end(region_actions, 8);
  gtk_box_append(GTK_BOX(region_actions), duplicate_region);
  gtk_box_append(GTK_BOX(region_actions), delete_region);
  gtk_box_append(GTK_BOX(region_actions), fit_region);
  gtk_box_append(GTK_BOX(region_actions), previous_region);
  gtk_box_append(GTK_BOX(region_actions), next_region);
  gtk_box_append(GTK_BOX(region_actions), align_region_x);
  gtk_box_append(GTK_BOX(region_actions), align_region_y);
  gtk_box_append(GTK_BOX(region_actions), fit_selection);
  gtk_box_append(GTK_BOX(region_actions), fit_all);
  gtk_box_append(GTK_BOX(region_actions), fit_main_region);
  gtk_popover_set_child(GTK_POPOVER(region_popover), region_actions);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(region_menu), region_popover);
  GtkWidget *region_narrow = build_toolbar_button(
      "list-remove-symbolic", "Reducir ancho de la región",
      G_CALLBACK(on_document_width_narrow), self);
  GtkWidget *region_wide = build_toolbar_button(
      "list-add-symbolic", "Aumentar ancho de la región",
      G_CALLBACK(on_document_width_wide), self);
  GtkWidget *fit = gtk_button_new_with_label("Ajustar");
  gtk_widget_add_css_class(fit, "flat");
  gtk_widget_set_tooltip_text(fit, "Ajustar a la vista");
  set_accessible_label(fit, "Ajustar a la vista");
  g_signal_connect(fit, "clicked", G_CALLBACK(on_fit), self);
  GtkWidget *add_table = build_toolbar_button(
      "view-grid-symbolic", "Añadir tabla", G_CALLBACK(on_add_table), self);
  GtkWidget *add_drawing = build_toolbar_button(
      "document-edit-symbolic", "Añadir dibujo", G_CALLBACK(on_add_drawing), self);
  GtkWidget *add_web = build_toolbar_button(
      "web-browser-symbolic", "Añadir web", G_CALLBACK(on_add_web), self);
  GtkWidget *container_button = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(container_button),
                                "view-grid-symbolic");
  gtk_widget_set_tooltip_text(container_button,
                              "Crear contenedor o cambiar su layout");
  set_accessible_label(container_button,
                       "Crear contenedor o cambiar su layout");
  gtk_widget_add_css_class(container_button, "flat");
  GMenu *container_menu = g_menu_new();
  static const struct {
    const char *label;
    const char *target;
  } container_layouts[] = {{"Vertical", "vertical"},
                           {"Horizontal", "horizontal"},
                           {"Libre", "free"},
                           {"Scroll vertical", "scroll"}};
  for (guint i = 0; i < G_N_ELEMENTS(container_layouts); i++) {
    GMenuItem *item = g_menu_item_new(container_layouts[i].label, NULL);
    g_menu_item_set_action_and_target(item, "win.create-container", "s",
                                      container_layouts[i].target);
    g_menu_append_item(container_menu, item);
    g_object_unref(item);
  }
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(container_button),
                                 G_MENU_MODEL(container_menu));
  g_object_unref(container_menu);
  self->plugin_button = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(self->plugin_button),
                                "application-x-executable-symbolic");
  gtk_widget_set_tooltip_text(self->plugin_button, "Insertar bloque de plugin");
  set_accessible_label(self->plugin_button, "Insertar bloque de plugin");
  gtk_widget_add_css_class(self->plugin_button, "flat");
  self->creation_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_box_append(GTK_BOX(self->creation_controls), add_text);
  gtk_box_append(GTK_BOX(self->creation_controls), add_free_text);
  gtk_box_append(GTK_BOX(self->creation_controls), add_image);
  gtk_box_append(GTK_BOX(self->creation_controls), add_table);
  gtk_box_append(GTK_BOX(self->creation_controls), add_drawing);
  gtk_box_append(GTK_BOX(self->creation_controls), add_web);
  gtk_box_append(GTK_BOX(self->creation_controls), container_button);
  gtk_box_append(GTK_BOX(self->creation_controls), self->plugin_button);
  gtk_box_append(GTK_BOX(toolbar), region_narrow);
  gtk_box_append(GTK_BOX(toolbar), region_wide);
  gtk_box_append(GTK_BOX(toolbar), add_region);
  gtk_box_append(GTK_BOX(toolbar), region_menu);
  gtk_box_append(GTK_BOX(toolbar), fit);
  gtk_box_append(GTK_BOX(toolbar), self->creation_controls);
  GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_box_append(GTK_BOX(toolbar), sep);
  self->grid_button = gtk_toggle_button_new();
  gtk_button_set_child(GTK_BUTTON(self->grid_button),
                       gtk_image_new_from_icon_name("view-grid-symbolic"));
  gtk_widget_set_tooltip_text(self->grid_button, "Cuadrícula (Ctrl+Mayús+G)");
  set_accessible_label(self->grid_button, "Cuadrícula");
  gtk_widget_add_css_class(self->grid_button, "flat");
  g_signal_connect(self->grid_button, "toggled", G_CALLBACK(on_grid_toggled),
                   self);
  gtk_box_append(GTK_BOX(toolbar), self->grid_button);
  self->snap_button = gtk_toggle_button_new();
  gtk_button_set_child(GTK_BUTTON(self->snap_button),
                       gtk_image_new_from_icon_name("snap-bounding-box-symbolic"));
  gtk_widget_set_tooltip_text(self->snap_button, "Guías inteligentes");
  set_accessible_label(self->snap_button, "Guías inteligentes");
  gtk_widget_add_css_class(self->snap_button, "flat");
  g_signal_connect(self->snap_button, "toggled", G_CALLBACK(on_snap_toggled),
                   self);
  gtk_box_append(GTK_BOX(toolbar), self->snap_button);
  GtkWidget *zoom_out = build_toolbar_button(
      "zoom-out-symbolic", "Alejar", G_CALLBACK(on_zoom_out), self);
  gtk_box_append(GTK_BOX(toolbar), zoom_out);
  self->zoom_label = gtk_label_new("100 %");
  gtk_widget_set_size_request(self->zoom_label, 52, -1);
  gtk_box_append(GTK_BOX(toolbar), self->zoom_label);
  GtkWidget *zoom_in = build_toolbar_button(
      "zoom-in-symbolic", "Acercar", G_CALLBACK(on_zoom_in), self);
  gtk_box_append(GTK_BOX(toolbar), zoom_in);
  GtkWidget *recompose = build_toolbar_button(
      "view-sort-ascending-symbolic", "Recomponer", G_CALLBACK(on_recompose),
      self);
  gtk_box_append(GTK_BOX(toolbar), recompose);
  self->align_button = gtk_button_new_from_icon_name("format-justify-left-symbolic");
  gtk_widget_set_tooltip_text(self->align_button, "Alinear selección");
  set_accessible_label(self->align_button, "Alinear selección");
  gtk_widget_add_css_class(self->align_button, "flat");
  gtk_widget_set_sensitive(self->align_button, FALSE);
  g_signal_connect(self->align_button, "clicked", G_CALLBACK(on_align), self);
  gtk_box_append(GTK_BOX(toolbar), self->align_button);
  self->group_button =
      gtk_button_new_from_icon_name("object-group-symbolic");
  gtk_widget_set_tooltip_text(self->group_button,
                              "Agrupar selección (Ctrl+Alt+G)");
  set_accessible_label(self->group_button, "Agrupar selección");
  gtk_widget_add_css_class(self->group_button, "flat");
  gtk_widget_set_sensitive(self->group_button, FALSE);
  g_signal_connect(self->group_button, "clicked",
                   G_CALLBACK(on_group_selection), self);
  gtk_box_append(GTK_BOX(toolbar), self->group_button);
  self->ungroup_button =
      gtk_button_new_from_icon_name("object-ungroup-symbolic");
  gtk_widget_set_tooltip_text(self->ungroup_button,
                              "Desagrupar (Ctrl+Alt+Shift+G)");
  set_accessible_label(self->ungroup_button, "Desagrupar");
  gtk_widget_add_css_class(self->ungroup_button, "flat");
  gtk_widget_set_sensitive(self->ungroup_button, FALSE);
  gtk_widget_set_visible(self->ungroup_button, FALSE);
  g_signal_connect(self->ungroup_button, "clicked",
                   G_CALLBACK(on_ungroup_selection), self);
  gtk_box_append(GTK_BOX(toolbar), self->ungroup_button);
  self->align_popover = gtk_popover_new();
  GtkWidget *align_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_margin_start(align_box, 6);
  gtk_widget_set_margin_end(align_box, 6);
  gtk_widget_set_margin_top(align_box, 6);
  gtk_widget_set_margin_bottom(align_box, 6);
  static const char *const align_labels[] = {
      "Izquierda", "Centro horizontal", "Derecha",
      "Arriba", "Centro vertical", "Abajo"};
  for (int i = 0; i < 6; i++) {
    GtkWidget *item = gtk_button_new_with_label(align_labels[i]);
    g_object_set_data(G_OBJECT(item), "align-mode", GINT_TO_POINTER(i));
    g_signal_connect(item, "clicked", G_CALLBACK(on_align_item), self);
    gtk_box_append(GTK_BOX(align_box), item);
  }
  gtk_popover_set_child(GTK_POPOVER(self->align_popover), align_box);
  gtk_widget_set_parent(self->align_popover, self->align_button);
  /* At narrow widths the toolbar would clip its right-hand controls
   * (verified at 800x600): let it scroll horizontally instead. */
  GtkWidget *toolbar_scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(toolbar_scroll),
                                 GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_widget_set_hexpand(toolbar_scroll, TRUE);
  gtk_scrolled_window_set_min_content_width(
      GTK_SCROLLED_WINDOW(toolbar_scroll), 0);
  gtk_scrolled_window_set_min_content_height(
      GTK_SCROLLED_WINDOW(toolbar_scroll), 0);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(toolbar_scroll), toolbar);
  gtk_box_append(GTK_BOX(editor_pane), toolbar_scroll);

  self->canvas = f_canvas_new();
  self->canvas_widget = GTK_WIDGET(self->canvas);
  gtk_widget_set_hexpand(self->canvas_widget, TRUE);
  gtk_widget_set_vexpand(self->canvas_widget, TRUE);
  f_canvas_set_asset_resolver(self->canvas, resolve_asset, self);
  g_signal_connect(self->canvas, "changed", G_CALLBACK(on_note_changed), self);
  g_signal_connect(self->canvas, "content-preview-changed",
                   G_CALLBACK(on_canvas_content_preview_changed), self);
  g_signal_connect(self->canvas, "selection-changed",
                   G_CALLBACK(on_selection_changed), self);
  g_signal_connect(self->canvas, "viewport-changed",
                   G_CALLBACK(on_viewport_changed), self);
  g_signal_connect(self->canvas, "edit-drawing", G_CALLBACK(on_edit_drawing),
                   self);
  g_signal_connect(self->canvas, "edit-table", G_CALLBACK(on_edit_table),
                   self);
  g_signal_connect(self->canvas, "paste", G_CALLBACK(on_canvas_paste), self);
  g_signal_connect(self->canvas, "open-web", G_CALLBACK(on_open_web), self);
  g_signal_connect(self->canvas, "open-asset", G_CALLBACK(on_open_asset), self);
  self->editor_stack = gtk_stack_new();
  gtk_widget_set_vexpand(self->editor_stack, TRUE);
  gtk_widget_set_hexpand(self->editor_stack, TRUE);
  gtk_stack_add_named(GTK_STACK(self->editor_stack), self->canvas_widget,
                      "canvas");
  GtkWidget *empty_editor = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_halign(empty_editor, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(empty_editor, GTK_ALIGN_CENTER);
  GtkWidget *empty_title = gtk_label_new("No hay ninguna nota abierta");
  gtk_widget_add_css_class(empty_title, "title-3");
  gtk_label_set_ellipsize(GTK_LABEL(empty_title), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(empty_title), 40);
  self->editor_empty_hint =
      gtk_label_new("Selecciona una nota del panel central o crea una nueva.");
  gtk_widget_add_css_class(self->editor_empty_hint, "caption");
  gtk_label_set_ellipsize(GTK_LABEL(self->editor_empty_hint),
                         PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(self->editor_empty_hint), 40);
  gtk_box_append(GTK_BOX(empty_editor), empty_title);
  gtk_box_append(GTK_BOX(empty_editor), self->editor_empty_hint);
  gtk_stack_add_named(GTK_STACK(self->editor_stack), empty_editor, "empty");
  gtk_stack_set_visible_child_name(GTK_STACK(self->editor_stack), "empty");
  gtk_box_append(GTK_BOX(editor_pane), self->editor_stack);
  GtkDropTarget *texture_target =
      gtk_drop_target_new(GDK_TYPE_TEXTURE, GDK_ACTION_COPY);
  g_signal_connect(texture_target, "drop", G_CALLBACK(on_texture_dropped),
                   self);
  gtk_widget_add_controller(GTK_WIDGET(self->canvas),
                           GTK_EVENT_CONTROLLER(texture_target));
  GtkDropTarget *drop_target = gtk_drop_target_new(G_TYPE_FILE, GDK_ACTION_COPY);
  g_signal_connect(drop_target, "drop", G_CALLBACK(on_file_dropped), self);
  gtk_widget_add_controller(self->canvas_widget, GTK_EVENT_CONTROLLER(drop_target));

  GtkWidget *status_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_start(status_bar, 10);
  gtk_widget_set_margin_end(status_bar, 10);
  gtk_widget_set_margin_top(status_bar, 3);
  gtk_widget_set_margin_bottom(status_bar, 3);
  self->status_label = gtk_label_new("Sin nota");
  gtk_label_set_xalign(GTK_LABEL(self->status_label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(self->status_label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(self->status_label), 60);
  gtk_widget_set_hexpand(self->status_label, TRUE);
  gtk_widget_add_css_class(self->status_label, "caption");
  self->save_label = gtk_label_new("");
  gtk_label_set_ellipsize(GTK_LABEL(self->save_label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(self->save_label), 30);
  gtk_widget_add_css_class(self->save_label, "caption");
  gtk_box_append(GTK_BOX(status_bar), self->status_label);
  gtk_box_append(GTK_BOX(status_bar), self->save_label);
  gtk_box_append(GTK_BOX(editor_pane), status_bar);

  gtk_paned_set_end_child(GTK_PANED(right_paned), editor_pane);
  gtk_paned_set_end_child(GTK_PANED(paned), right_paned);
  return paned;
}

/* ---------------------------------------------------------- public API */

static bool open_vault_with_credentials(FWindow *window, const char *path,
                                       const char *password,
                                       const char *recovery,
                                       GError **error) {
  flush_save(window);
  save_view(window);
  FRepository *repository =
      recovery != NULL && recovery[0] != '\0'
          ? f_repository_open_with_recovery(path, recovery, error)
          : f_repository_open_with_password(path, password, error);
  if (repository == NULL) {
    return false;
  }
  if (window->repository != NULL) {
    stop_watcher(window);
    f_repository_free(window->repository);
  }
  window->repository = repository;
  if (window->plugins != NULL) {
    f_plugins_free(window->plugins);
  }
  window->plugins = f_plugins_load(
      f_repository_vault(repository),
      f_settings_bool(window->settings, "plugins.enabled", true), NULL);
  f_canvas_set_plugin_handlers(window->canvas, plugin_render_cb, plugin_event_cb,
                              window);
  f_canvas_set_plugin_event_async(window->canvas, plugin_event_async_cb);
  f_canvas_set_plugin_hit(window->canvas, plugin_hit_cb);
  f_plugins_set_changed_callback(window->plugins, plugin_changed_cb, window);
  rebuild_plugin_menu(window);
  f_note_free(window->note);
  window->note = NULL;
  g_clear_pointer(&window->note_disk_hash, g_free);
  g_free(window->book_id);
  window->book_id = NULL;
  g_free(window->note_id);
  window->note_id = NULL;
  f_canvas_set_note(window->canvas, NULL);
  refresh_books(window);
  gtk_stack_set_visible_child_name(GTK_STACK(window->stack), "workspace");

  f_state_set_last_vault(window->state, path);
  f_state_save(window->state);

  /* Restore last location, or select the first book. */
  const char *book_id = NULL;
  const char *note_id = NULL;
  f_state_last_location(window->state, &book_id, &note_id);
  GPtrArray *books = f_repository_books(repository);
  if (books->len > 0) {
    const char *target = book_id;
    bool exists = false;
    if (target != NULL) {
      for (guint i = 0; i < books->len; i++) {
        FBook *book = g_ptr_array_index(books, i);
        if (strcmp(book->id, target) == 0) {
          exists = true;
          break;
        }
      }
    }
    if (!exists) {
      target = ((FBook *)g_ptr_array_index(books, 0))->id;
    }
    select_book(window, target);
  }
  if (f_index_is_empty(f_repository_index(repository))) {
    GError *local = NULL;
    f_repository_rebuild_index(repository, &local);
    g_clear_error(&local);
  }
  start_watcher(window);
  f_diag_startup_report("vault-opened");
  return true;
}

typedef struct {
  FWindow *window;
  char *path;
  GtkWidget *dialog;
  GtkWidget *entry;
  GtkWidget *recovery_entry;
} PasswordPrompt;

static void password_prompt_free(PasswordPrompt *prompt) {
  g_free(prompt->path);
  g_free(prompt);
}

static bool open_vault_with_credentials(FWindow *window, const char *path,
                                       const char *password,
                                       const char *recovery,
                                       GError **error);

static void password_prompt_accept(GtkWidget *widget, PasswordPrompt *prompt) {
  FWindow *self = prompt->window;
  char *password =
      g_strdup(gtk_editable_get_text(GTK_EDITABLE(prompt->entry)));
  char *recovery = g_strdup(
      gtk_editable_get_text(GTK_EDITABLE(prompt->recovery_entry)));
  char *path = g_strdup(prompt->path);
  gtk_window_destroy(GTK_WINDOW(prompt->dialog));
  GError *error = NULL;
  if (!open_vault_with_credentials(self, path, password, recovery, &error)) {
    if (error != NULL) {
      show_error(self, error->message);
      g_clear_error(&error);
    }
  }
  g_free(password);
  g_free(recovery);
  g_free(path);
}

static void show_password_prompt(FWindow *self, const char *path) {
  PasswordPrompt *prompt = g_new0(PasswordPrompt, 1);
  prompt->window = self;
  prompt->path = g_strdup(path);
  prompt->dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(prompt->dialog), "Bóveda bloqueada");
  gtk_window_set_modal(GTK_WINDOW(prompt->dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(prompt->dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(prompt->dialog), 420, -1);
  g_object_set_data_full(G_OBJECT(prompt->dialog), "password-prompt", prompt,
                         (GDestroyNotify)password_prompt_free);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start(box, 18);
  gtk_widget_set_margin_end(box, 18);
  gtk_widget_set_margin_top(box, 18);
  gtk_widget_set_margin_bottom(box, 18);
  gtk_window_set_child(GTK_WINDOW(prompt->dialog), box);
  GtkWidget *caption =
      gtk_label_new("Esta bóveda está cifrada. Introduce la contraseña:");
  gtk_label_set_xalign(GTK_LABEL(caption), 0);
  gtk_label_set_wrap(GTK_LABEL(caption), TRUE);
  gtk_box_append(GTK_BOX(box), caption);
  prompt->entry = gtk_password_entry_new();
  gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(prompt->entry), TRUE);
  gtk_box_append(GTK_BOX(box), prompt->entry);
  GtkWidget *recovery_caption = gtk_label_new(
      "O usa la frase de recuperación de 24 palabras:");
  gtk_label_set_xalign(GTK_LABEL(recovery_caption), 0);
  gtk_label_set_wrap(GTK_LABEL(recovery_caption), TRUE);
  gtk_widget_add_css_class(recovery_caption, "dim-label");
  gtk_box_append(GTK_BOX(box), recovery_caption);
  prompt->recovery_entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(prompt->recovery_entry),
                                 "abandon abandon … art");
  gtk_box_append(GTK_BOX(box), prompt->recovery_entry);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *cancel = gtk_button_new_with_label("Cancelar");
  g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy),
                           prompt->dialog);
  GtkWidget *accept = gtk_button_new_with_label("Desbloquear");
  gtk_widget_add_css_class(accept, "suggested-action");
  g_signal_connect(accept, "clicked", G_CALLBACK(password_prompt_accept), prompt);
  g_signal_connect(prompt->entry, "activate",
                   G_CALLBACK(password_prompt_accept), prompt);
  g_signal_connect(prompt->recovery_entry, "activate",
                   G_CALLBACK(password_prompt_accept), prompt);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(buttons), accept);
  gtk_box_append(GTK_BOX(box), buttons);
  attach_escape_close(prompt->dialog);
  gtk_window_present(GTK_WINDOW(prompt->dialog));
  gtk_widget_grab_focus(prompt->entry);
}

bool f_window_open_vault(FWindow *window, const char *path, GError **error) {
  FVault *probe = f_vault_open(path, error);
  if (probe == NULL) {
    return false;
  }
  bool encrypted = f_vault_is_encrypted(probe);
  f_vault_free(probe);
  if (encrypted) {
    show_password_prompt(window, path);
    return true;
  }
  return open_vault_with_credentials(window, path, NULL, NULL, error);
}

void f_window_show_welcome(FWindow *window) {
  gtk_stack_set_visible_child_name(GTK_STACK(window->stack), "welcome");
}

static void install_window_css(void) {
  static gsize once = 0;
  if (g_once_init_enter(&once)) {
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(
        provider,
        ".folio-active { background-color: alpha(@accent_bg_color, 0.28);"
        " border-radius: 6px; box-shadow: inset 3px 0 @accent_bg_color; }"
        " entry > text > placeholder {"
        " color: alpha(@window_fg_color, 0.8); }");
    GdkDisplay *display = gdk_display_get_default();
    if (display != NULL) {
      gtk_style_context_add_provider_for_display(
          display, GTK_STYLE_PROVIDER(provider),
          GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_object_unref(provider);
    g_once_init_leave(&once, 1);
  }
}

FWindow *f_window_new(FolioApp *app) {
  FWindow *self = g_object_new(F_TYPE_WINDOW, "application",
                               G_APPLICATION(app), NULL);
  self->app = app;
  build_window(self);
  install_window_css();
  return self;
}

static gboolean on_close_request(GtkWindow *window, FWindow *self) {
  (void)window;
  /* An in-progress inline edit lives only in the editor buffer until
   * commit: collect it first or closing loses the typed text. */
  if (self->canvas != NULL) {
    f_canvas_commit_edit(self->canvas);
  }
  if (self->save_timeout != 0) {
    g_source_remove(self->save_timeout);
    self->save_timeout = 0;
  }
  if (self->state_timeout != 0) {
    g_source_remove(self->state_timeout);
    self->state_timeout = 0;
  }
  flush_save(self);
  save_window_state(self);
  return FALSE;
}

static void f_window_dispose(GObject *object) {
  FWindow *self = F_WINDOW(object);
  if (self->save_timeout != 0) {
    g_source_remove(self->save_timeout);
    self->save_timeout = 0;
  }
  if (self->state_timeout != 0) {
    g_source_remove(self->state_timeout);
    self->state_timeout = 0;
  }
  if (self->align_popover != NULL &&
      gtk_widget_get_parent(self->align_popover) != NULL) {
    gtk_widget_unparent(self->align_popover);
    self->align_popover = NULL;
  }
  if (self->plugin_button != NULL) {
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->plugin_button), NULL);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(self->plugin_button), NULL);
  }
  if (self->main_menu_button != NULL) {
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->main_menu_button),
                                   NULL);
  }
  g_clear_pointer(&self->note, f_note_free);
  if (self->plugins != NULL) {
    f_plugins_set_changed_callback(self->plugins, NULL, NULL);
  }
  g_clear_pointer(&self->plugins, f_plugins_free);
  stop_watcher(self);
  g_clear_pointer(&self->note_disk_hash, g_free);
  g_clear_pointer(&self->repository, f_repository_free);
  g_clear_pointer(&self->book_id, g_free);
  g_clear_pointer(&self->note_id, g_free);
  G_OBJECT_CLASS(f_window_parent_class)->dispose(object);
}

typedef struct {
  FWindow *window;
  char *dir;
  GtkWidget *dialog;
} TrashRestore;

static void show_trash_dialog(FWindow *self);

static void trash_restore_free(TrashRestore *data) {
  g_free(data->dir);
  g_free(data);
}

static void trash_restore_closure_notify(gpointer data, GClosure *closure) {
  (void)closure;
  trash_restore_free(data);
}

static void on_trash_restore(GtkButton *button, TrashRestore *data) {
  FWindow *self = data->window;
  GError *error = NULL;
  if (!f_repository_trash_restore(self->repository, data->dir, &error)) {
    show_error(self, error == NULL ? "no se pudo restaurar" : error->message);
    g_clear_error(&error);
    return;
  }
  gtk_window_destroy(GTK_WINDOW(data->dialog));
  refresh_books(self);
  if (self->book_id != NULL) {
    refresh_notes(self);
  }
  show_trash_dialog(self);
}

static void on_trash_purge(GtkButton *button, GtkWidget *dialog) {
  FWindow *self = g_object_get_data(G_OBJECT(dialog), "window");
  GError *error = NULL;
  guint removed = f_repository_trash_purge(self->repository, 30, &error);
  if (error != NULL) {
    show_error(self, error->message);
    g_clear_error(&error);
    return;
  }
  (void)removed;
  gtk_window_destroy(GTK_WINDOW(dialog));
  show_trash_dialog(self);
}

static void show_trash_dialog(FWindow *self) {
  if (self->repository == NULL) {
    return;
  }
  GtkWidget *dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(dialog), "Papelera");
  gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(dialog), 560, 460);
  g_object_set_data(G_OBJECT(dialog), "window", self);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(box, 14);
  gtk_widget_set_margin_end(box, 14);
  gtk_widget_set_margin_top(box, 14);
  gtk_widget_set_margin_bottom(box, 14);
  gtk_window_set_child(GTK_WINDOW(dialog), box);

  GPtrArray *entries = f_repository_trash_list(self->repository, NULL);
  if (entries->len == 0) {
    GtkWidget *empty = gtk_label_new("La papelera está vacía.");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_box_append(GTK_BOX(box), empty);
  } else {
    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scrolled, TRUE);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
    gtk_box_append(GTK_BOX(box), scrolled);
    for (guint i = 0; i < entries->len; i++) {
      FTrashEntry *entry = g_ptr_array_index(entries, i);
      GtkWidget *row = gtk_list_box_row_new();
      GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_set_margin_start(hbox, 6);
      gtk_widget_set_margin_end(hbox, 6);
      gtk_widget_set_margin_top(hbox, 4);
      gtk_widget_set_margin_bottom(hbox, 4);
      GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
      gtk_widget_set_hexpand(texts, TRUE);
      GtkWidget *title = gtk_label_new(entry->title);
      gtk_label_set_xalign(GTK_LABEL(title), 0);
      gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
      gtk_widget_add_css_class(title, "heading");
      GtkWidget *subtitle = gtk_label_new(NULL);
      char *sub = g_strdup_printf(
          "%s · %s", strcmp(entry->kind, "book") == 0 ? "Libro" : "Nota",
          entry->deleted_at);
      gtk_label_set_text(GTK_LABEL(subtitle), sub);
      g_free(sub);
      gtk_label_set_xalign(GTK_LABEL(subtitle), 0);
      gtk_label_set_ellipsize(GTK_LABEL(subtitle), PANGO_ELLIPSIZE_END);
      gtk_widget_add_css_class(subtitle, "dim-label");
      gtk_box_append(GTK_BOX(texts), title);
      gtk_box_append(GTK_BOX(texts), subtitle);
      gtk_box_append(GTK_BOX(hbox), texts);
      GtkWidget *restore = gtk_button_new_with_label("Restaurar");
      gtk_widget_add_css_class(restore, "flat");
      TrashRestore *data = g_new0(TrashRestore, 1);
      data->window = self;
      data->dir = g_strdup(entry->dir);
      data->dialog = dialog;
      g_signal_connect_data(restore, "clicked", G_CALLBACK(on_trash_restore),
                            data, trash_restore_closure_notify, 0);
      gtk_box_append(GTK_BOX(hbox), restore);
      gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), hbox);
      gtk_list_box_append(GTK_LIST_BOX(list), row);
    }
  }
  g_ptr_array_unref(entries);

  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *purge = gtk_button_new_with_label("Vaciar anteriores a 30 días");
  g_signal_connect(purge, "clicked", G_CALLBACK(on_trash_purge), dialog);
  GtkWidget *close = gtk_button_new_with_label("Cerrar");
  gtk_widget_add_css_class(close, "suggested-action");
  g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                          dialog);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(bottom), purge);
  gtk_box_append(GTK_BOX(bottom), spacer);
  gtk_box_append(GTK_BOX(bottom), close);
  gtk_box_append(GTK_BOX(box), bottom);

  attach_escape_close(dialog);
  gtk_window_present(GTK_WINDOW(dialog));
}

/* --------------------------------------------------------------- backups */

typedef struct {
  char *root;
  guint keep;
} BackupJob;

typedef struct {
  FWindow *window;
  char *backup_dir;
  GtkWidget *dialog;
} BackupAction;

static void backup_job_free(BackupJob *job) {
  g_free(job->root);
  g_free(job);
}

static void backup_action_free(BackupAction *action) {
  g_free(action->backup_dir);
  g_free(action);
}

static void backup_action_closure_notify(gpointer data, GClosure *closure) {
  (void)closure;
  backup_action_free(data);
}

static void backup_thread(GTask *task, gpointer source, gpointer task_data,
                          GCancellable *cancellable) {
  (void)source;
  (void)cancellable;
  BackupJob *job = task_data;
  GError *error = NULL;
  char *dir = NULL;
  FVault *vault = f_vault_open(job->root, &error);
  if (vault != NULL) {
    dir = f_backup_create(vault, job->keep, &error);
    f_vault_free(vault);
  }
  if (dir != NULL) {
    g_task_return_pointer(task, dir, g_free);
  } else {
    g_task_return_error(task,
                        error != NULL
                            ? error
                            : g_error_new_literal(G_FILE_ERROR,
                                                  G_FILE_ERROR_FAILED,
                                                  "no se pudo crear la copia"));
  }
}

/* Snapshot in a worker thread: a large vault never freezes the UI. */
static void run_backup_async(FWindow *self, guint keep,
                             GAsyncReadyCallback callback, gpointer data) {
  if (self->repository == NULL) {
    return;
  }
  BackupJob *job = g_new0(BackupJob, 1);
  job->root = g_strdup(f_repository_vault(self->repository)->root);
  job->keep = keep;
  GTask *task = g_task_new(self, NULL, callback, data);
  g_task_set_task_data(task, job, (GDestroyNotify)backup_job_free);
  g_task_run_in_thread(task, backup_thread);
  g_object_unref(task);
}

static void on_auto_backup(GObject *source, GAsyncResult *result,
                           gpointer data) {
  (void)source;
  FWindow *self = data;
  self->backup_running = false;
  GError *error = NULL;
  char *dir = g_task_propagate_pointer(G_TASK(result), &error);
  if (dir != NULL) {
    set_status(self, "Copia de seguridad automática creada");
    g_free(dir);
  } else if (error != NULL) {
    set_status(self, error->message);
    g_clear_error(&error);
  }
}

static gboolean backup_tick(gpointer data) {
  FWindow *self = data;
  if (self->repository == NULL || self->backup_running) {
    return G_SOURCE_CONTINUE;
  }
  if (!f_settings_bool(self->settings, "backups.enabled", true)) {
    return G_SOURCE_CONTINUE;
  }
  gint64 interval =
      f_settings_int(self->settings, "backups.interval_minutes", 60) * 60;
  char *latest = f_backup_latest(f_repository_vault(self->repository), NULL);
  bool due = true;
  if (latest != NULL) {
    GStatBuf status;
    if (g_stat(latest, &status) == 0 &&
        g_get_real_time() / G_USEC_PER_SEC - (gint64)status.st_mtime <
            interval) {
      due = false;
    }
    g_free(latest);
  }
  if (due) {
    self->backup_running = true;
    run_backup_async(
        self,
        (guint)MAX(f_settings_int(self->settings, "backups.keep", 7), 0),
        on_auto_backup, self);
  }
  return G_SOURCE_CONTINUE;
}

static void show_backups_dialog(FWindow *self);

static void on_manual_backup(GObject *source, GAsyncResult *result,
                             gpointer data) {
  (void)source;
  BackupAction *action = data;
  FWindow *self = action->window;
  GError *error = NULL;
  char *dir = g_task_propagate_pointer(G_TASK(result), &error);
  if (dir != NULL) {
    set_status(self, "Copia de seguridad creada");
    g_free(dir);
  } else if (error != NULL) {
    show_error(self, error->message);
    g_clear_error(&error);
  }
  if (action->dialog != NULL && gtk_widget_get_realized(action->dialog)) {
    gtk_window_destroy(GTK_WINDOW(action->dialog));
    show_backups_dialog(self);
  }
  backup_action_free(action);
}

static void on_backup_create(GtkButton *button, GtkWidget *dialog) {
  (void)button;
  FWindow *self = g_object_get_data(G_OBJECT(dialog), "window");
  if (self->repository == NULL) {
    return;
  }
  BackupAction *action = g_new0(BackupAction, 1);
  action->window = self;
  action->dialog = dialog;
  run_backup_async(
      self, (guint)MAX(f_settings_int(self->settings, "backups.keep", 7), 0),
      on_manual_backup, action);
}

static void on_backup_verify(GtkButton *button, BackupAction *action) {
  (void)button;
  GError *error = NULL;
  if (f_backup_verify(f_repository_vault(action->window->repository),
                      action->backup_dir, &error)) {
    set_status(action->window, "Copia verificada: todos los hashes coinciden");
  } else {
    show_error(action->window,
               error != NULL ? error->message : "la verificación falló");
    g_clear_error(&error);
  }
}

static void on_restore_folder(GObject *source, GAsyncResult *result,
                              gpointer data) {
  BackupAction *action = data;
  FWindow *self = action->window;
  GError *error = NULL;
  GFile *file =
      gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result,
                                           &error);
  if (file != NULL) {
    char *target = g_file_get_path(file);
    GError *local = NULL;
    guint restored = self->repository != NULL
                         ? f_backup_restore(
                               f_repository_vault(self->repository),
                               action->backup_dir, target, &local)
                         : 0;
    if (restored > 0) {
      char *message = g_strdup_printf(
          "Copia restaurada en %s (%u archivos). Ábrela como bóveda.", target,
          restored);
      set_status(self, message);
      g_free(message);
    } else if (local != NULL) {
      show_error(self, local->message);
      g_clear_error(&local);
    }
    g_free(target);
    g_object_unref(file);
  } else if (error != NULL && !g_error_matches(error, GTK_DIALOG_ERROR,
                                               GTK_DIALOG_ERROR_DISMISSED)) {
    show_error(self, error->message);
  }
  g_clear_error(&error);
  backup_action_free(action);
}

static void on_backup_restore(GtkButton *button, BackupAction *action) {
  (void)button;
  GtkFileDialog *dialog = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dialog, "Restaurar la copia en una carpeta nueva");
  BackupAction *request = g_new0(BackupAction, 1);
  request->window = action->window;
  request->backup_dir = g_strdup(action->backup_dir);
  gtk_file_dialog_select_folder(dialog, GTK_WINDOW(action->window), NULL,
                                on_restore_folder, request);
  g_object_unref(dialog);
}

static void show_backups_dialog(FWindow *self) {
  if (self->repository == NULL) {
    return;
  }
  GtkWidget *dialog = gtk_application_window_new(GTK_APPLICATION(self->app));
  gtk_window_set_title(GTK_WINDOW(dialog), "Copias de seguridad");
  gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(self));
  gtk_window_set_default_size(GTK_WINDOW(dialog), 620, 480);
  g_object_set_data(G_OBJECT(dialog), "window", self);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(box, 14);
  gtk_widget_set_margin_end(box, 14);
  gtk_widget_set_margin_top(box, 14);
  gtk_widget_set_margin_bottom(box, 14);
  gtk_window_set_child(GTK_WINDOW(dialog), box);

  GPtrArray *entries = f_backup_list(f_repository_vault(self->repository),
                                    NULL);
  if (entries->len == 0) {
    GtkWidget *empty = gtk_label_new("Aún no hay copias de seguridad.");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_box_append(GTK_BOX(box), empty);
  } else {
    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scrolled, TRUE);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
    gtk_box_append(GTK_BOX(box), scrolled);
    for (guint i = entries->len; i > 0; i--) {
      FBackupEntry *entry = g_ptr_array_index(entries, i - 1);
      GtkWidget *row = gtk_list_box_row_new();
      GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_set_margin_start(hbox, 6);
      gtk_widget_set_margin_end(hbox, 6);
      gtk_widget_set_margin_top(hbox, 4);
      gtk_widget_set_margin_bottom(hbox, 4);
      GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
      gtk_widget_set_hexpand(texts, TRUE);
      GtkWidget *title = gtk_label_new(entry->created_at);
      gtk_label_set_xalign(GTK_LABEL(title), 0);
      gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
      gtk_widget_add_css_class(title, "heading");
      char *subtitle_text = g_strdup_printf("%u archivos", entry->file_count);
      GtkWidget *subtitle = gtk_label_new(subtitle_text);
      g_free(subtitle_text);
      gtk_label_set_xalign(GTK_LABEL(subtitle), 0);
      gtk_widget_add_css_class(subtitle, "dim-label");
      gtk_box_append(GTK_BOX(texts), title);
      gtk_box_append(GTK_BOX(texts), subtitle);
      gtk_box_append(GTK_BOX(hbox), texts);
      GtkWidget *verify = gtk_button_new_with_label("Verificar");
      gtk_widget_add_css_class(verify, "flat");
      BackupAction *verify_action = g_new0(BackupAction, 1);
      verify_action->window = self;
      verify_action->backup_dir = g_strdup(entry->dir);
      g_signal_connect_data(verify, "clicked", G_CALLBACK(on_backup_verify),
                            verify_action,
                            backup_action_closure_notify, 0);
      gtk_box_append(GTK_BOX(hbox), verify);
      GtkWidget *restore = gtk_button_new_with_label("Restaurar…");
      gtk_widget_add_css_class(restore, "flat");
      BackupAction *restore_action = g_new0(BackupAction, 1);
      restore_action->window = self;
      restore_action->backup_dir = g_strdup(entry->dir);
      g_signal_connect_data(restore, "clicked", G_CALLBACK(on_backup_restore),
                            restore_action,
                            backup_action_closure_notify, 0);
      gtk_box_append(GTK_BOX(hbox), restore);
      gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), hbox);
      gtk_list_box_append(GTK_LIST_BOX(list), row);
    }
  }
  g_ptr_array_unref(entries);

  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *create = gtk_button_new_with_label("Crear copia ahora");
  g_signal_connect(create, "clicked", G_CALLBACK(on_backup_create), dialog);
  GtkWidget *close = gtk_button_new_with_label("Cerrar");
  gtk_widget_add_css_class(close, "suggested-action");
  g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy),
                          dialog);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(bottom), create);
  gtk_box_append(GTK_BOX(bottom), spacer);
  gtk_box_append(GTK_BOX(bottom), close);
  gtk_box_append(GTK_BOX(box), bottom);

  attach_escape_close(dialog);
  gtk_window_present(GTK_WINDOW(dialog));
}

static void on_backups_action(GSimpleAction *action, GVariant *parameter,
                              gpointer data) {
  (void)action;
  (void)parameter;
  show_backups_dialog(data);
}

static void on_trash_action(GSimpleAction *action, GVariant *parameter,
                            gpointer data) {
  show_trash_dialog(data);
}

static const GActionEntry WINDOW_ACTIONS[] = {
    {"open-vault", on_open_vault, NULL, NULL, NULL},
    {"create-vault", on_create_vault, NULL, NULL, NULL},
    {"new-book", on_new_book, NULL, NULL, NULL},
    {"today", on_today, NULL, NULL, NULL},
    {"new-note", on_new_note_action, NULL, NULL, NULL},
    {"delete-note", on_delete_note_action, NULL, NULL, NULL},
    {"preferences", on_preferences, NULL, NULL, NULL},
    {"export-md", on_export_md, NULL, NULL, NULL},
    {"export-html", on_export_html, NULL, NULL, NULL},
    {"export-pdf", on_export_pdf, NULL, NULL, NULL},
    {"rebuild-index", on_rebuild_index, NULL, NULL, NULL},
    {"insert-plugin", on_insert_plugin, "s", NULL, NULL},
    {"create-container", on_create_container_action, "s", NULL, NULL},
    {"import-markdown", on_import_markdown, NULL, NULL, NULL},
    {"trash", on_trash_action, NULL, NULL, NULL},
    {"backups", on_backups_action, NULL, NULL, NULL},
    {"about", on_about, NULL, NULL, NULL},
    {"quit", on_quit, NULL, NULL, NULL},
};

static GMenuModel *build_menu(void) {
  GMenu *menu = g_menu_new();
  GMenu *file = g_menu_new();
  g_menu_append(file, "Abrir bóveda…", "win.open-vault");
  g_menu_append(file, "Crear bóveda…", "win.create-vault");
  g_menu_append(file, "Nuevo libro…", "win.new-book");
  g_menu_append(file, "Libro de hoy", "win.today");
  g_menu_append(file, "Nueva nota", "win.new-note");
  g_menu_append(file, "Importar Markdown…", "win.import-markdown");
  g_menu_append(file, "Papelera…", "win.trash");
  g_menu_append(file, "Copias de seguridad…", "win.backups");
  GMenu *export = g_menu_new();
  g_menu_append(export, "Markdown…", "win.export-md");
  g_menu_append(export, "HTML…", "win.export-html");
  g_menu_append(export, "PDF…", "win.export-pdf");
  g_menu_append_submenu(file, "Exportar", G_MENU_MODEL(export));
  g_menu_append_submenu(menu, "Archivo", G_MENU_MODEL(file));
  GMenu *tools = g_menu_new();
  g_menu_append(tools, "Reconstruir índice", "win.rebuild-index");
  g_menu_append(tools, "Preferencias", "win.preferences");
  g_menu_append_submenu(menu, "Herramientas", G_MENU_MODEL(tools));
  GMenu *help = g_menu_new();
  g_menu_append(help, "Acerca de Folio", "win.about");
  g_menu_append_submenu(menu, "Ayuda", G_MENU_MODEL(help));
  return G_MENU_MODEL(menu);
}

static void f_window_class_init(FWindowClass *klass) {
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = f_window_dispose;
}

static void f_window_init(FWindow *self) {
  self->settings = NULL;
  gtk_window_set_title(GTK_WINDOW(self), "Folio");
  gtk_window_set_default_size(GTK_WINDOW(self), 1280, 820);
}

/* The constructor needs the app after the object exists, so the widgets are
 * built in a separate function invoked by f_window_new. */
static void install_css(void) {
  static bool installed = false;
  if (installed) {
    return;
  }
  installed = true;
  GtkCssProvider *provider = gtk_css_provider_new();
  gtk_css_provider_load_from_string(
      provider,
      "row.folio-active { background: rgba(53,132,228,0.24); border-radius: 6px; }"
      "row.folio-active label { font-weight: bold; }"
      " .folio-toolbar { padding: 2px 4px; }");
  gtk_style_context_add_provider_for_display(
      gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(provider);
}

static void build_window(FWindow *self) {
  install_css();
  self->settings = folio_app_settings(self->app);
  self->state = folio_app_state(self->app);

  g_action_map_add_action_entries(G_ACTION_MAP(self), WINDOW_ACTIONS,
                                  G_N_ELEMENTS(WINDOW_ACTIONS), self);

  GtkWidget *header = gtk_header_bar_new();
  self->main_menu_button = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(self->main_menu_button),
                                "open-menu-symbolic");
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(self->main_menu_button),
                                 build_menu());
  gtk_header_bar_pack_start(GTK_HEADER_BAR(header), self->main_menu_button);
  GtkWidget *header_title = gtk_label_new("Folio");
  gtk_widget_add_css_class(header_title, "title");
  gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), header_title);
  gtk_window_set_titlebar(GTK_WINDOW(self), header);

  self->stack = gtk_stack_new();
  self->welcome = build_welcome(self);
  self->workspace = build_workspace(self);
  gtk_stack_add_named(GTK_STACK(self->stack), self->welcome, "welcome");
  gtk_stack_add_named(GTK_STACK(self->stack), self->workspace, "workspace");
  gtk_window_set_child(GTK_WINDOW(self), self->stack);

  g_signal_connect(self, "close-request", G_CALLBACK(on_close_request), self);

  struct { const char *action; const char *accel; } accels[] = {
      {"win.new-note", "<Control>n"},
      {"win.preferences", "<Control>comma"},
      {"win.open-vault", "<Control>o"},
      {"win.export-md", "<Control>e"},
      {"win.rebuild-index", "<Control>F5"},
      {"win.quit", "<Control>q"},
  };
  for (size_t i = 0; i < G_N_ELEMENTS(accels); i++) {
    const char *accelerators[] = {accels[i].accel, NULL};
    gtk_application_set_accels_for_action(GTK_APPLICATION(self->app),
                                          accels[i].action, accelerators);
  }

  int width = 1280;
  int height = 820;
  bool maximized = false;
  f_state_window(self->state, &width, &height, &maximized);
  gtk_window_set_default_size(GTK_WINDOW(self), width, height);
  if (maximized) {
    gtk_window_maximize(GTK_WINDOW(self));
  }

  apply_theme(self);
  f_canvas_set_grid(self->canvas,
                    f_settings_bool(self->settings, "canvas.show_grid", false));
  f_canvas_set_snap(self->canvas,
                    f_settings_bool(self->settings, "canvas.snap", true));
  gtk_toggle_button_set_active(
      GTK_TOGGLE_BUTTON(self->grid_button),
      f_settings_bool(self->settings, "canvas.show_grid", false));
  gtk_toggle_button_set_active(
      GTK_TOGGLE_BUTTON(self->snap_button),
      f_settings_bool(self->settings, "canvas.snap", true));
  update_title_entry(self);
  update_status(self);
  f_diag_startup_report("window-built");
}
