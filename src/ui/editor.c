#include "editor.h"

#include <math.h>
#include <string.h>

#include "core/str.h"
#include "render/text.h"

typedef struct FEditorPendingCursor FEditorPendingCursor;

struct FEditor {
  GtkWidget *scroll;
  GtkWidget *bar;
  GtkWidget *bar_content;
  GtkWidget *toggles[8];
  GtkWidget *style_drop;
  GtkWidget *link_button;
  GtkWidget *color_button;
  GtkWidget *link_popover;
  GtkWidget *color_popover;
  GtkWidget *link_entry;
  bool refreshing_bar;
  bool focus_check_pending;
  GtkWidget *view;
  GtkTextBuffer *buffer;
  GtkEventController *key_controller;
  GtkEventController *focus_controller;
  GtkCssProvider *css;
  FBlock *block;
  FEditorDoneFunc done;
  gpointer user_data;
  FEditorChangedFunc changed;
  gpointer changed_data;
  FEditorCursorChangedFunc cursor_changed;
  gpointer cursor_changed_data;
  FEditorPasteFunc paste;
  gpointer paste_data;
  bool committing;
  bool active;
  bool escape_commits;
  bool composed_preview;
  bool composed_selecting;
  GtkTextMark *composed_anchor;
  double zoom;
  char *zoom_class;
  int extent_width;
  int extent_content_height;
  guint resize_source;
  guint pending_cursor_source;
  FEditorPendingCursor *pending_cursor;
};

struct FEditorPendingCursor {
  FEditor *editor;
  FBlock *block;
  GtkWidget *relative_widget;
  double x;
  double y;
};

/* Mark vocabulary shared by tags, the format bar and span collection.
 * Order is the mask bit order; append-only (signature compatibility). */
static const char *const EDITOR_MARK_NAMES[] = {
    "bold",    "italic",       "underline", "strikethrough",
    "code",    "highlight",    "superscript", "subscript", NULL};

/* Paragraph-style tags the editor can set and read back on collect. "code"
 * is intentionally absent: the inline "code" mark tag shares the name, so a
 * code paragraph cannot be told apart from fully inline-coded text. */
static const char *const EDITOR_STYLE_TAGS[] = {
    "body", "h1", "h2", "h3", "quote", "code_block", "list_item",
    "ordered_list_item", "checklist_item", NULL};

static void ensure_tags(FEditor *editor) {
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table(editor->buffer);
  if (gtk_text_tag_table_lookup(table, "bold") != NULL) {
    return;
  }
  gtk_text_buffer_create_tag(editor->buffer, "bold", "weight", PANGO_WEIGHT_BOLD,
                             NULL);
  gtk_text_buffer_create_tag(editor->buffer, "italic", "style",
                             PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "underline", "underline",
                             PANGO_UNDERLINE_SINGLE, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "strikethrough", "strikethrough",
                             TRUE, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "code", "family", "monospace",
                             "paragraph-background", "#f0f0f0", NULL);
  gtk_text_buffer_create_tag(editor->buffer, "highlight", "background",
                             "#ffe080", NULL);
  gtk_text_buffer_create_tag(editor->buffer, "superscript", "rise", 12000,
                             "scale", 0.7, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "subscript", "rise", -12000,
                             "scale", 0.7, NULL);
  /* Empty tags for style names load_buffer applies by name, so a paragraph
   * style never warns "unknown tag" even when it adds no typography. */
  gtk_text_buffer_create_tag(editor->buffer, "body", NULL);
  gtk_text_buffer_create_tag(editor->buffer, "list_item", "indent", -16,
                             "left-margin", 32, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "ordered_list_item", "indent",
                             -16, "left-margin", 32, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "checklist_item", "indent", -16,
                             "left-margin", 32, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "h1", "scale", PANGO_SCALE_XX_LARGE,
                             "weight", PANGO_WEIGHT_BOLD, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "h2", "scale", PANGO_SCALE_X_LARGE,
                             "weight", PANGO_WEIGHT_BOLD, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "h3", "scale", PANGO_SCALE_LARGE,
                             "weight", PANGO_WEIGHT_BOLD, NULL);
  gtk_text_buffer_create_tag(editor->buffer, "quote", "style",
                             PANGO_STYLE_ITALIC, "foreground", "#555555", NULL);
  gtk_text_buffer_create_tag(editor->buffer, "code_block", "family",
                             "monospace", NULL);
  gtk_text_buffer_create_tag(editor->buffer, "folio-composed-hidden",
                             "invisible", TRUE, NULL);
}

static void apply_tag(GtkTextBuffer *buffer, const char *tag, int start,
                      int end) {
  if (end <= start) {
    return;
  }
  GtkTextIter first;
  GtkTextIter last;
  gtk_text_buffer_get_iter_at_offset(buffer, &first, start);
  gtk_text_buffer_get_iter_at_offset(buffer, &last, end);
  gtk_text_buffer_apply_tag_by_name(buffer, tag, &first, &last);
}

/* Link/color tags are dynamic (one per distinct URL/hex): names carry the
 * value (`folio-link:<url>`, `folio-color:#rrggbb`) so collect() can read
 * them back into spans without a side table. Created on demand and reused. */
static GtkTextTag *ensure_prefixed_tag(FEditor *editor, const char *name,
                                       const char *foreground, bool underline) {
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table(editor->buffer);
  GtkTextTag *tag = gtk_text_tag_table_lookup(table, name);
  if (tag != NULL) {
    return tag;
  }
  if (underline) {
    return gtk_text_buffer_create_tag(editor->buffer, name, "foreground",
                                      foreground, "underline",
                                      PANGO_UNDERLINE_SINGLE, NULL);
  }
  return gtk_text_buffer_create_tag(editor->buffer, name, "foreground",
                                    foreground, NULL);
}

static char *link_tag_name(FEditor *editor, const char *url) {
  char *name = g_strconcat("folio-link:", url, NULL);
  ensure_prefixed_tag(editor, name, "#1a4cd0", TRUE);
  return name; /* caller frees */
}

static bool valid_hex_color(const char *text) {
  if (text == NULL || strlen(text) != 7 || text[0] != '#') {
    return false;
  }
  for (int i = 1; i < 7; i++) {
    if (!g_ascii_isxdigit(text[i])) {
      return false;
    }
  }
  return true;
}

static char *color_tag_name(FEditor *editor, const char *hex) {
  char *name = g_strconcat("folio-color:", hex, NULL);
  ensure_prefixed_tag(editor, name, hex, FALSE);
  return name; /* caller frees */
}

/* Link/color carried by tags at `iter` (newly allocated or NULL). */
static void span_attrs_at(GtkTextIter *iter, char **link_out,
                          char **color_out) {
  *link_out = NULL;
  *color_out = NULL;
  GSList *tags = gtk_text_iter_get_tags(iter);
  for (GSList *item = tags; item != NULL; item = item->next) {
    char *name = NULL;
    g_object_get(item->data, "name", &name, NULL);
    if (name != NULL && *link_out == NULL &&
        strncmp(name, "folio-link:", 11) == 0) {
      *link_out = g_strdup(name + 11);
    } else if (name != NULL && *color_out == NULL &&
               strncmp(name, "folio-color:", 12) == 0) {
      *color_out = g_strdup(name + 12);
    }
    g_free(name);
  }
  g_slist_free(tags);
}

static void collect_prefix_tag_names(GtkTextTag *tag, gpointer data) {
  GPtrArray *names = data;
  char *name = NULL;
  g_object_get(tag, "name", &name, NULL);
  if (name != NULL &&
      (strncmp(name, "folio-link:", 11) == 0 ||
       strncmp(name, "folio-color:", 12) == 0)) {
    g_ptr_array_add(names, name);
  } else {
    g_free(name);
  }
}

static void remove_prefix_tags(GtkTextBuffer *buffer, GtkTextIter *start,
                               GtkTextIter *end, const char *prefix) {
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  gtk_text_tag_table_foreach(gtk_text_buffer_get_tag_table(buffer),
                             collect_prefix_tag_names, names);
  gsize plen = strlen(prefix);
  for (guint i = 0; i < names->len; i++) {
    const char *name = g_ptr_array_index(names, i);
    if (strncmp(name, prefix, plen) == 0) {
      GtkTextTag *tag = gtk_text_tag_table_lookup(
          gtk_text_buffer_get_tag_table(buffer), name);
      if (tag != NULL) {
        gtk_text_buffer_remove_tag(buffer, tag, start, end);
      }
    }
  }
  g_ptr_array_unref(names);
}

/* Selection, or the word at the cursor when there is no selection. */
static bool editor_target_range(FEditor *editor, GtkTextIter *start,
                                GtkTextIter *end) {
  GtkTextBuffer *buffer = editor->buffer;
  if (gtk_text_buffer_get_selection_bounds(buffer, start, end)) {
    return true;
  }
  gtk_text_buffer_get_iter_at_mark(buffer, start,
                                   gtk_text_buffer_get_insert(buffer));
  *end = *start;
  gtk_text_iter_forward_word_end(end);
  gtk_text_iter_backward_word_start(start);
  return !gtk_text_iter_equal(start, end);
}

static void apply_link(FEditor *editor, const char *url) {
  GtkTextIter start;
  GtkTextIter end;
  if (!editor_target_range(editor, &start, &end)) {
    return;
  }
  remove_prefix_tags(editor->buffer, &start, &end, "folio-link:");
  if (url != NULL && *url != '\0') {
    char *name = link_tag_name(editor, url);
    gtk_text_buffer_apply_tag_by_name(editor->buffer, name, &start, &end);
    g_free(name);
  }
}

static void apply_color(FEditor *editor, const char *hex) {
  GtkTextIter start;
  GtkTextIter end;
  if (!editor_target_range(editor, &start, &end)) {
    return;
  }
  remove_prefix_tags(editor->buffer, &start, &end, "folio-color:");
  if (hex != NULL && valid_hex_color(hex)) {
    char *name = color_tag_name(editor, hex);
    gtk_text_buffer_apply_tag_by_name(editor->buffer, name, &start, &end);
    g_free(name);
  }
}

static void load_buffer(FEditor *editor) {
  FBlock *block = editor->block;
  GtkTextBuffer *buffer = editor->buffer;
  gtk_text_buffer_set_text(buffer, "", 0);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return;
  }
  FTextContent *content = &block->content.text;
  int offset = 0;
  /* Link/color tags are applied after the paragraph style tag (lower tag
   * priority wins for foreground), so collect their ranges first. */
  typedef struct {
    int start;
    int end;
    char *name;
  } PendingAttr;
  GArray *pending = g_array_new(FALSE, FALSE, sizeof(PendingAttr));
  for (guint p = 0; p < content->paragraphs->len; p++) {
    FParagraph *paragraph = g_ptr_array_index(content->paragraphs, p);
    int paragraph_start = offset;
    guint pending_begin = pending->len;
    for (guint s = 0; s < paragraph->spans->len; s++) {
      FSpan *span = g_ptr_array_index(paragraph->spans, s);
      int span_start = offset;
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter(buffer, &iter);
      gtk_text_buffer_insert(buffer, &iter, span->text, -1);
      /* gtk offsets are in characters, not bytes: multibyte text would
       * otherwise shift every later tag range (marks, link, color). */
      offset += (int)g_utf8_strlen(span->text, -1);
      for (guint m = 0; m < span->marks->len; m++) {
        apply_tag(buffer, g_ptr_array_index(span->marks, m), span_start, offset);
      }
      if (span->link != NULL && *span->link != '\0') {
        PendingAttr attr = {span_start, offset,
                            link_tag_name(editor, span->link)};
        g_array_append_val(pending, attr);
      }
      if (valid_hex_color(span->color)) {
        PendingAttr attr = {span_start, offset,
                            color_tag_name(editor, span->color)};
        g_array_append_val(pending, attr);
      }
    }
    if (paragraph->style != NULL) {
      apply_tag(buffer, paragraph->style, paragraph_start, offset);
    }
    for (guint i = pending_begin; i < pending->len; i++) {
      PendingAttr *attr = &g_array_index(pending, PendingAttr, i);
      apply_tag(buffer, attr->name, attr->start, attr->end);
      g_free(attr->name);
    }
    g_array_set_size(pending, pending_begin);
    if (p + 1 < content->paragraphs->len) {
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter(buffer, &iter);
      gtk_text_buffer_insert(buffer, &iter, "\n", -1);
      offset += 1;
    }
  }
  g_array_free(pending, TRUE);
}

/* One process-wide provider holds every zoom level used so far. This keeps
 * the editor crisp at any canvas zoom without deprecated per-widget CSS. */
static GtkCssProvider *zoom_provider = NULL;
static GString *zoom_css = NULL;
static GHashTable *zoom_classes = NULL;

static void ensure_zoom_provider(void) {
  if (zoom_provider != NULL) {
    return;
  }
  zoom_provider = gtk_css_provider_new();
  zoom_css = g_string_new(
      "textview.folio-editor { background: #ffffff; color: #1f1f1f; }\n"
      "textview.folio-editor text { background: #ffffff; }\n"
      "scrolledwindow.folio-composed-preview { background: transparent; "
      "border-color: transparent; }\n"
      "textview.folio-editor.folio-composed-preview { background: transparent; }\n"
      "textview.folio-editor.folio-composed-preview text { "
      "background: transparent; }\n"
      "textview.folio-editor.folio-composed-preview text selection { "
      "background: transparent; color: transparent; }\n");
  zoom_classes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  gtk_style_context_add_provider_for_display(
      gdk_display_get_default(), GTK_STYLE_PROVIDER(zoom_provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_css_provider_load_from_string(zoom_provider, zoom_css->str);
}

static void set_zoom(FEditor *editor, double zoom) {
  ensure_zoom_provider();
  if (zoom <= 0) {
    zoom = 1.0;
  }
  editor->zoom = zoom;
  int percent = (int)CLAMP(zoom * 100.0, 25.0, 400.0);
  char *klass = g_strdup_printf("zoom-%d", percent);
  if (!g_hash_table_contains(zoom_classes, klass)) {
    g_string_append_printf(zoom_css,
                           "textview.%s { font-size: %.2fpx; }\n", klass,
                           f_paragraph_font_size(NULL) * (96.0 / 72.0) *
                               (double)percent / 100.0);
    gtk_css_provider_load_from_string(zoom_provider, zoom_css->str);
    g_hash_table_add(zoom_classes, g_strdup(klass));
  }
  if (editor->zoom_class != NULL) {
    gtk_widget_remove_css_class(editor->view, editor->zoom_class);
  }
  g_free(editor->zoom_class);
  editor->zoom_class = klass;
  gtk_widget_add_css_class(editor->view, "folio-editor");
  gtk_widget_add_css_class(editor->view, klass);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(editor->view),
                                (int)llround(8.0 * zoom));
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(editor->view),
                                 (int)llround(8.0 * zoom));
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(editor->view),
                               (int)llround(6.0 * zoom));
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(editor->view),
                                  (int)llround(6.0 * zoom));
}

/* Ctrl+B/I/U/S toggles the mark over the selection (or the word at the
 * cursor); commit rebuilds spans from tags in f_editor_collect(). */
static void toggle_mark(FEditor *editor, const char *tag_name) {
  GtkTextBuffer *buffer = editor->buffer;
  GtkTextIter start;
  GtkTextIter end;
  if (!editor_target_range(editor, &start, &end)) {
    return; /* no word under the cursor */
  }
  GtkTextTag *tag = gtk_text_tag_table_lookup(
      gtk_text_buffer_get_tag_table(buffer), tag_name);
  if (tag == NULL) {
    return;
  }
  bool all_tagged = true;
  GtkTextIter cursor = start;
  while (!gtk_text_iter_equal(&cursor, &end)) {
    if (!gtk_text_iter_has_tag(&cursor, tag)) {
      all_tagged = false;
      break;
    }
    gtk_text_iter_forward_char(&cursor);
  }
  if (all_tagged) {
    gtk_text_buffer_remove_tag(buffer, tag, &start, &end);
  } else {
    gtk_text_buffer_apply_tag(buffer, tag, &start, &end);
  }
}

static gboolean on_key_pressed(GtkEventControllerKey *controller, guint keyval,
                               guint keycode, GdkModifierType state,
                               gpointer user_data) {
  (void)controller;
  (void)keycode;
  FEditor *editor = user_data;
  if ((state & GDK_CONTROL_MASK) != 0) {
    if (keyval == GDK_KEY_c || keyval == GDK_KEY_C) {
      if (f_editor_copy_selection(editor)) {
        return TRUE;
      }
    }
    if (keyval == GDK_KEY_v || keyval == GDK_KEY_V) {
      GdkClipboard *clipboard = gtk_widget_get_clipboard(editor->view);
      GdkContentFormats *formats = gdk_clipboard_get_formats(clipboard);
      bool has_image = gdk_content_formats_contain_gtype(formats,
                                                         GDK_TYPE_TEXTURE);
      bool has_files = gdk_content_formats_contain_gtype(formats,
                                                         GDK_TYPE_FILE_LIST);
      if ((has_image || has_files) && editor->paste != NULL) {
        editor->paste(editor, clipboard, editor->paste_data);
        return TRUE;
      }
    }
    const char *tag = NULL;
    switch (keyval) {
      case GDK_KEY_b:
      case GDK_KEY_B: tag = "bold"; break;
      case GDK_KEY_i:
      case GDK_KEY_I: tag = "italic"; break;
      case GDK_KEY_u:
      case GDK_KEY_U: tag = "underline"; break;
      case GDK_KEY_s:
      case GDK_KEY_S: tag = "strikethrough"; break;
      case GDK_KEY_e:
      case GDK_KEY_E: tag = "code"; break;
      case GDK_KEY_h:
      case GDK_KEY_H: tag = "highlight"; break;
      default: break;
    }
    if (tag != NULL) {
      toggle_mark(editor, tag);
      return TRUE;
    }
  }
  if (keyval == GDK_KEY_Escape) {
    if (editor->escape_commits) {
      editor->committing = true;
      editor->active = false;
      f_editor_set_visible(editor, false);
      /* Keep editor->block until done() returns: the canvas collects the
       * buffer during done(), and collect() needs the block. */
      if (editor->done != NULL) {
        editor->done(editor, editor->user_data, true, true);
      }
      editor->block = NULL;
    } else {
      f_editor_cancel(editor);
    }
    return TRUE;
  }
  if ((state & GDK_CONTROL_MASK) != 0 && (keyval == GDK_KEY_Return ||
                                         keyval == GDK_KEY_KP_Enter)) {
    if (editor->done != NULL) {
      editor->done(editor, editor->user_data, true, true);
    }
    return TRUE;
  }
  return FALSE;
}

static gboolean focus_leave_idle(gpointer user_data) {
  FEditor *editor = user_data;
  editor->focus_check_pending = false;
  if (!editor->active || editor->committing) {
    return G_SOURCE_REMOVE;
  }
  /* Ignore focus moving into the style dropdown's popup (or anywhere inside
   * our own container): that is the format bar being used, not the user
   * leaving the editor. Deferred to idle so the new focus is settled. */
  GtkRoot *root = GTK_ROOT(gtk_widget_get_root(editor->view));
  GtkWidget *focus = root != NULL ? gtk_root_get_focus(root) : NULL;
  for (GtkWidget *w = focus; w != NULL; w = gtk_widget_get_parent(w)) {
    if (w == editor->scroll || w == editor->bar ||
        w == editor->style_drop || w == editor->link_entry) {
      return G_SOURCE_REMOVE;
    }
    if (GTK_IS_POPOVER(w) &&
        gtk_widget_get_parent(w) == editor->style_drop) {
      return G_SOURCE_REMOVE;
    }
  }
  if (editor->done != NULL) {
    editor->done(editor, editor->user_data, true, false);
  }
  return G_SOURCE_REMOVE;
}

static void on_focus_leave(GtkEventControllerFocus *controller,
                           gpointer user_data) {
  (void)controller;
  FEditor *editor = user_data;
  if (!editor->active || editor->committing || editor->focus_check_pending) {
    return;
  }
  editor->focus_check_pending = true;
  g_idle_add(focus_leave_idle, editor);
}

static guint mark_mask_at(GtkTextIter *iter);
static void refresh_bar(FEditor *editor);

static gboolean resize_to_content_idle(gpointer user_data) {
  FEditor *editor = user_data;
  editor->resize_source = 0;
  if (!editor->active || !gtk_widget_get_visible(editor->scroll)) {
    return G_SOURCE_REMOVE;
  }
  GtkTextIter end;
  GdkRectangle location;
  gtk_text_buffer_get_end_iter(editor->buffer, &end);
  gtk_text_view_get_iter_location(GTK_TEXT_VIEW(editor->view), &end,
                                  &location);
  int content_height = MAX(
      editor->extent_content_height,
      location.y + location.height +
          location.height +
          gtk_text_view_get_top_margin(GTK_TEXT_VIEW(editor->view)) +
          gtk_text_view_get_bottom_margin(GTK_TEXT_VIEW(editor->view)));
  gtk_widget_set_size_request(editor->scroll, editor->extent_width,
                              content_height);
  gtk_widget_set_size_request(editor->bar, editor->extent_width,
                              f_editor_toolbar_height(editor));
  return G_SOURCE_REMOVE;
}

static void notify_buffer_content_changed(FEditor *editor) {
  if (!editor->active || editor->committing) {
    return;
  }
  if (editor->resize_source == 0) {
    editor->resize_source = g_idle_add(resize_to_content_idle, editor);
  }
  if (editor->changed != NULL) {
    editor->changed(editor, editor->changed_data);
  }
}

static void on_buffer_changed(GtkTextBuffer *buffer, gpointer user_data) {
  (void)buffer;
  notify_buffer_content_changed(user_data);
}

static void on_buffer_tag_changed(GtkTextBuffer *buffer, GtkTextTag *tag,
                                  GtkTextIter *start, GtkTextIter *end,
                                  gpointer user_data) {
  (void)buffer;
  (void)tag;
  (void)start;
  (void)end;
  notify_buffer_content_changed(user_data);
}

static void on_buffer_mark_changed(GtkTextBuffer *buffer, GtkTextIter *location,
                                   GtkTextMark *mark, gpointer user_data) {
  (void)buffer;
  (void)location;
  (void)mark;
  FEditor *editor = user_data;
  if (editor->active && editor->cursor_changed != NULL) {
    editor->cursor_changed(editor, editor->cursor_changed_data);
  }
}

static void on_buffer_inserted_after(GtkTextBuffer *buffer,
                                     GtkTextIter *location, const char *text,
                                     gint length, gpointer user_data) {
  FEditor *editor = user_data;
  if (!editor->active || !editor->composed_preview || length == 0) {
    return;
  }
  GtkTextIter end = *location;
  GtkTextIter start = end;
  gint chars = (gint)g_utf8_strlen(text, length);
  if (chars <= 0 || !gtk_text_iter_backward_chars(&start, chars)) {
    return;
  }
  GtkTextTag *hidden = gtk_text_tag_table_lookup(
      gtk_text_buffer_get_tag_table(buffer), "folio-composed-hidden");
  if (hidden != NULL) {
    bool was_committing = editor->committing;
    editor->committing = true;
    gtk_text_buffer_apply_tag(buffer, hidden, &start, &end);
    editor->committing = was_committing;
  }
}

/* ---------------------------------------------------------- format bar */

/* Style tag at an iter (first char of its paragraph), or NULL. */
static const char *style_tag_at(GtkTextIter *iter) {
  GtkTextIter line = *iter;
  gtk_text_iter_set_line_offset(&line, 0);
  GtkTextIter end = line;
  if (!gtk_text_iter_ends_line(&end)) {
    gtk_text_iter_forward_to_line_end(&end);
  }
  if (gtk_text_iter_equal(&line, &end)) {
    return NULL;
  }
  GSList *tags = gtk_text_iter_get_tags(&line);
  const char *found = NULL;
  for (GSList *item = tags; item != NULL && found == NULL; item = item->next) {
    char *name = NULL;
    g_object_get(item->data, "name", &name, NULL);
    for (guint s = 0; EDITOR_STYLE_TAGS[s] != NULL && found == NULL; s++) {
      if (name != NULL && strcmp(name, EDITOR_STYLE_TAGS[s]) == 0) {
        found = EDITOR_STYLE_TAGS[s];
      }
    }
    g_free(name);
  }
  g_slist_free(tags);
  return found;
}

static int style_drop_index(const char *tag) {
  /* Dropdown order: Normal, H1, H2, H3, Quote, List, Ordered list. */
  if (tag == NULL || strcmp(tag, "body") == 0) {
    return 0;
  }
  if (strcmp(tag, "h1") == 0) return 1;
  if (strcmp(tag, "h2") == 0) return 2;
  if (strcmp(tag, "h3") == 0) return 3;
  if (strcmp(tag, "quote") == 0) return 4;
  if (strcmp(tag, "list_item") == 0 || strcmp(tag, "checklist_item") == 0) {
    return 5;
  }
  if (strcmp(tag, "ordered_list_item") == 0) return 6;
  return 0;
}

static const char *style_tag_for_drop(guint index) {
  static const char *const tags[] = {"body", "h1", "h2", "h3", "quote",
                                     "list_item", "ordered_list_item"};
  return index < 7 ? tags[index] : "body";
}

static void refresh_bar(FEditor *editor) {
  if (!editor->active || editor->bar == NULL) {
    return;
  }
  GtkTextIter iter;
  GtkTextIter sel_end;
  if (gtk_text_buffer_get_selection_bounds(editor->buffer, &iter, &sel_end)) {
    /* reflect the selection start */
  } else {
    gtk_text_buffer_get_iter_at_mark(
        editor->buffer, &iter, gtk_text_buffer_get_insert(editor->buffer));
  }
  guint mask = mark_mask_at(&iter);
  char *iter_link = NULL;
  char *iter_color = NULL;
  span_attrs_at(&iter, &iter_link, &iter_color);
  editor->refreshing_bar = true;
  for (guint m = 0; EDITOR_MARK_NAMES[m] != NULL; m++) {
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(editor->toggles[m]),
                                 (mask & (1u << m)) != 0);
  }
  guint drop = (guint)style_drop_index(style_tag_at(&iter));
  gtk_drop_down_set_selected(GTK_DROP_DOWN(editor->style_drop), drop);
  if (editor->link_button != NULL) {
    if (iter_link != NULL) {
      gtk_widget_add_css_class(editor->link_button, "suggested-action");
    } else {
      gtk_widget_remove_css_class(editor->link_button, "suggested-action");
    }
  }
  if (editor->color_button != NULL) {
    if (iter_color != NULL) {
      gtk_widget_add_css_class(editor->color_button, "suggested-action");
    } else {
      gtk_widget_remove_css_class(editor->color_button, "suggested-action");
    }
  }
  g_free(iter_link);
  g_free(iter_color);
  editor->refreshing_bar = false;
}

/* Signal handlers must declare every signal argument before user_data. */
static void on_bar_insert_text(GtkTextBuffer *buffer, GtkTextIter *location,
                               const char *text, guint inserted_len,
                               gpointer user_data) {
  (void)buffer;
  (void)location;
  (void)text;
  (void)inserted_len;
  refresh_bar(user_data);
}

static void on_bar_delete_range(GtkTextBuffer *buffer, GtkTextIter *start,
                                GtkTextIter *end, gpointer user_data) {
  (void)buffer;
  (void)start;
  (void)end;
  refresh_bar(user_data);
}

static void on_bar_mark_set(GtkTextBuffer *buffer, GtkTextIter *location,
                            GtkTextMark *mark, gpointer user_data) {
  (void)buffer;
  (void)location;
  (void)mark;
  refresh_bar(user_data);
}

static void on_toggle_pressed(GtkGestureClick *gesture, int n_press, double x,
                              double y, GtkWidget *button) {
  (void)gesture;
  (void)x;
  (void)y;
  if (n_press != 1) {
    return;
  }
  FEditor *editor = g_object_get_data(G_OBJECT(button), "folio-editor");
  guint index =
      (guint)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "folio-mark"));
  const char *tag = EDITOR_MARK_NAMES[index];
  if (editor != NULL && tag != NULL) {
    toggle_mark(editor, tag);
    refresh_bar(editor);
  }
  /* Handled in capture phase (see make_toggle): the button never activates
   * or grabs focus, so the text selection under the cursor is preserved. */
  gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void on_style_changed(GtkDropDown *dropdown, GParamSpec *pspec,
                             gpointer user_data) {
  (void)pspec;
  FEditor *editor = user_data;
  if (editor->refreshing_bar || !editor->active) {
    return;
  }
  const char *tag =
      style_tag_for_drop(gtk_drop_down_get_selected(dropdown));
  GtkTextBuffer *buffer = editor->buffer;
  GtkTextIter start;
  GtkTextIter end;
  if (!gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) {
    gtk_text_buffer_get_iter_at_mark(buffer, &start,
                                     gtk_text_buffer_get_insert(buffer));
    end = start;
  }
  gtk_text_iter_set_line_offset(&start, 0);
  if (!gtk_text_iter_ends_line(&end)) {
    gtk_text_iter_forward_to_line_end(&end);
  } else if (!gtk_text_iter_is_end(&end)) {
    /* selection ending at a line start belongs to the previous line */
    GtkTextIter probe = end;
    gtk_text_iter_backward_char(&probe);
    if (gtk_text_iter_get_char(&probe) != '\n') {
      gtk_text_iter_forward_to_line_end(&end);
    }
  }
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table(buffer);
  for (guint s = 0; EDITOR_STYLE_TAGS[s] != NULL; s++) {
    GtkTextTag *t = gtk_text_tag_table_lookup(table, EDITOR_STYLE_TAGS[s]);
    if (t != NULL) {
      gtk_text_buffer_remove_tag(buffer, t, &start, &end);
    }
  }
  gtk_text_buffer_apply_tag_by_name(buffer, tag, &start, &end);
  refresh_bar(editor);
  gtk_widget_grab_focus(editor->view);
}

static gboolean grab_link_entry_idle(gpointer data) {
  gtk_widget_grab_focus(((FEditor *)data)->link_entry);
  return G_SOURCE_REMOVE;
}

static void on_link_popover_show(GtkWidget *popover, gpointer user_data) {
  (void)popover;
  FEditor *editor = user_data;
  GtkTextIter iter;
  char *link = NULL;
  char *color = NULL;
  if (gtk_text_buffer_get_selection_bounds(editor->buffer, &iter, &(GtkTextIter){0})) {
    /* selection start */
  } else {
    gtk_text_buffer_get_iter_at_mark(editor->buffer, &iter,
                                     gtk_text_buffer_get_insert(editor->buffer));
  }
  span_attrs_at(&iter, &link, &color);
  gtk_editable_set_text(GTK_EDITABLE(editor->link_entry),
                        link != NULL ? link : "");
  g_free(link);
  g_free(color);
  /* Grab after the popover surface maps (show fires before that). */
  g_idle_add(grab_link_entry_idle, editor);
}

static void on_link_apply(GtkButton *button, gpointer user_data) {
  (void)button;
  FEditor *editor = user_data;
  const char *url = gtk_editable_get_text(GTK_EDITABLE(editor->link_entry));
  apply_link(editor, url);
  gtk_popover_popdown(GTK_POPOVER(editor->link_popover));
  gtk_widget_grab_focus(editor->view);
  refresh_bar(editor);
}

static void on_link_remove(GtkButton *button, gpointer user_data) {
  (void)button;
  FEditor *editor = user_data;
  apply_link(editor, NULL);
  gtk_popover_popdown(GTK_POPOVER(editor->link_popover));
  gtk_widget_grab_focus(editor->view);
  refresh_bar(editor);
}

/* Preset text colors offered by the format bar (model stores #rrggbb). */
static const char *const EDITOR_SWATCH_HEX[] = {
    "#e01b24", "#ff7800", "#26a269", "#1a4cd0", "#813d9c", "#111111", "#777777"};

static void on_color_swatch(GtkButton *button, gpointer user_data) {
  FEditor *editor = user_data;
  guint index =
      (guint)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "folio-hex"));
  const char *hex =
      index >= 1 && index <= G_N_ELEMENTS(EDITOR_SWATCH_HEX)
          ? EDITOR_SWATCH_HEX[index - 1]
          : NULL;
  apply_color(editor, hex);
  gtk_popover_popdown(GTK_POPOVER(editor->color_popover));
  gtk_widget_grab_focus(editor->view);
  refresh_bar(editor);
}

static GtkWidget *make_toggle(FEditor *editor, guint index,
                               const char *markup, const char *tooltip) {
  GtkWidget *toggle = gtk_toggle_button_new();
  gtk_widget_set_can_focus(toggle, FALSE);
  gtk_widget_set_tooltip_text(toggle, tooltip);
  GtkWidget *label = gtk_label_new(NULL);
  gtk_label_set_markup(GTK_LABEL(label), markup);
  gtk_button_set_child(GTK_BUTTON(toggle), label);
  g_object_set_data(G_OBJECT(toggle), "folio-mark", GINT_TO_POINTER(index));
  g_object_set_data(G_OBJECT(toggle), "folio-editor", editor);
  GtkGesture *gesture = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_PRIMARY);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture),
                                             GTK_PHASE_CAPTURE);
  g_signal_connect(gesture, "pressed", G_CALLBACK(on_toggle_pressed), toggle);
  gtk_widget_add_controller(toggle, GTK_EVENT_CONTROLLER(gesture));
  editor->toggles[index] = toggle;
  return toggle;
}

static GtkWidget *build_format_bar(FEditor *editor) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_widget_set_margin_start(bar, 4);
  gtk_widget_set_margin_end(bar, 4);
  gtk_widget_set_margin_top(bar, 4);
  gtk_widget_set_margin_bottom(bar, 2);
  gtk_widget_add_css_class(bar, "toolbar");
  gtk_widget_add_css_class(bar, "folio-format-bar");
  /* Opaque themed card: the canvas keeps drawing the block underneath the
   * editor overlay, so a transparent bar would show its text through. */
  static GtkCssProvider *bar_provider = NULL;
  if (bar_provider == NULL) {
    bar_provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(
        bar_provider,
        ".folio-format-bar { background-color: @card_bg_color;"
        " border-bottom: 1px solid @borders; }"
        ".folio-format-bar button { padding: 2px 6px; }"
        ".folio-swatch-0 { background-color: #e01b24; }"
        ".folio-swatch-1 { background-color: #ff7800; }"
        ".folio-swatch-2 { background-color: #26a269; }"
        ".folio-swatch-3 { background-color: #1a4cd0; }"
        ".folio-swatch-4 { background-color: #813d9c; }"
        ".folio-swatch-5 { background-color: #111111; }"
        ".folio-swatch-6 { background-color: #777777; }");
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(bar_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
  static const char *const markups[] = {
      "<b>B</b>", "<i>I</i>", "<u>U</u>", "<s>S</s>",
      "&lt;/&gt;", "H", "²", "₂"};
  static const char *const tips[] = {
      "Negrita (Ctrl+B)", "Cursiva (Ctrl+I)", "Subrayado (Ctrl+U)",
      "Tachado (Ctrl+S)", "Código (Ctrl+E)", "Resaltado (Ctrl+H)",
      "Superíndice", "Subíndice"};
  for (guint m = 0; EDITOR_MARK_NAMES[m] != NULL; m++) {
    gtk_box_append(GTK_BOX(bar), make_toggle(editor, m, markups[m], tips[m]));
  }
  /* Link button with popover (URL entry + apply/remove). */
  {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(box, 8);
    gtk_widget_set_margin_end(box, 8);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);
    editor->link_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(editor->link_entry),
                                   "https://…");
    gtk_box_append(GTK_BOX(box), editor->link_entry);
    GtkWidget *apply = gtk_button_new_with_label("Aplicar enlace");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect(apply, "clicked", G_CALLBACK(on_link_apply), editor);
    gtk_box_append(GTK_BOX(box), apply);
    GtkWidget *remove = gtk_button_new_with_label("Quitar enlace");
    g_signal_connect(remove, "clicked", G_CALLBACK(on_link_remove), editor);
    gtk_box_append(GTK_BOX(box), remove);
    editor->link_popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(editor->link_popover), box);
    g_signal_connect(editor->link_popover, "show",
                     G_CALLBACK(on_link_popover_show), editor);
    editor->link_button = gtk_menu_button_new();
    gtk_widget_set_can_focus(editor->link_button, FALSE);
    gtk_menu_button_set_label(GTK_MENU_BUTTON(editor->link_button), "Enlace");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(editor->link_button),
                                editor->link_popover);
    gtk_widget_set_tooltip_text(editor->link_button,
                                "Enlace en la selección (o la palabra actual)");
    gtk_box_append(GTK_BOX(bar), editor->link_button);
  }
  /* Color button with preset swatches (model stores #rrggbb per span). */
  {
    static const char *const swatch_names[] = {
        "Rojo", "Naranja", "Verde", "Azul", "Morado", "Negro", "Gris"};
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
    gtk_widget_set_margin_start(grid, 8);
    gtk_widget_set_margin_end(grid, 8);
    gtk_widget_set_margin_top(grid, 8);
    gtk_widget_set_margin_bottom(grid, 8);
    for (guint i = 0; i < G_N_ELEMENTS(EDITOR_SWATCH_HEX); i++) {
      GtkWidget *sw = gtk_button_new();
      char cls[32];
      snprintf(cls, sizeof cls, "folio-swatch-%u", i);
      gtk_widget_add_css_class(sw, cls);
      gtk_widget_set_size_request(sw, 28, 28);
      gtk_widget_set_tooltip_text(sw, swatch_names[i]);
      g_object_set_data(G_OBJECT(sw), "folio-hex", GINT_TO_POINTER(i + 1));
      g_signal_connect(sw, "clicked", G_CALLBACK(on_color_swatch), editor);
      gtk_grid_attach(GTK_GRID(grid), sw, (gint)(i % 4), (gint)(i / 4), 1, 1);
    }
    GtkWidget *none = gtk_button_new_with_label("Sin color");
    g_object_set_data(G_OBJECT(none), "folio-hex", GINT_TO_POINTER(0));
    g_signal_connect(none, "clicked", G_CALLBACK(on_color_swatch), editor);
    gtk_grid_attach(GTK_GRID(grid), none, 0, 2, 4, 1);
    editor->color_popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(editor->color_popover), grid);
    editor->color_button = gtk_menu_button_new();
    gtk_widget_set_can_focus(editor->color_button, FALSE);
    gtk_menu_button_set_label(GTK_MENU_BUTTON(editor->color_button), "Color");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(editor->color_button),
                                editor->color_popover);
    gtk_widget_set_tooltip_text(editor->color_button,
                                "Color del texto en la selección");
    gtk_box_append(GTK_BOX(bar), editor->color_button);
  }
  GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_box_append(GTK_BOX(bar), sep);
  GtkStringList *styles = gtk_string_list_new(NULL);
  const char *labels[] = {"Normal",       "Título 1", "Título 2", "Título 3",
                          "Cita",         "Lista",    "Lista numerada"};
  for (guint i = 0; i < 7; i++) {
    gtk_string_list_append(styles, labels[i]);
  }
  editor->style_drop = gtk_drop_down_new(G_LIST_MODEL(styles), NULL);
  /* Focusable on purpose: a GtkDropDown with can_focus=false does not open
   * its popup. Focus returning to the text view is handled in
   * on_style_changed; the popup itself is guarded in on_focus_leave. */
  gtk_widget_set_tooltip_text(editor->style_drop, "Estilo de párrafo");
  g_signal_connect(editor->style_drop, "notify::selected",
                   G_CALLBACK(on_style_changed), editor);
  gtk_box_append(GTK_BOX(bar), editor->style_drop);
  return bar;
}

FEditor *f_editor_new(FEditorDoneFunc done, gpointer user_data) {
  FEditor *editor = g_new0(FEditor, 1);
  editor->done = done;
  editor->user_data = user_data;

  editor->view = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(editor->view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(editor->view), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(editor->view), 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(editor->view), 6);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(editor->view), 6);
  editor->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->view));
  ensure_tags(editor);

  editor->scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(editor->scroll),
                                 GTK_POLICY_NEVER, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(editor->scroll), editor->view);
  gtk_widget_add_css_class(editor->scroll, "view");
  gtk_widget_set_vexpand(editor->scroll, TRUE);

  editor->bar_content = build_format_bar(editor);
  editor->bar = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(editor->bar),
                                 GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_propagate_natural_width(
      GTK_SCROLLED_WINDOW(editor->bar), FALSE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(editor->bar),
                                editor->bar_content);
  gtk_widget_set_halign(editor->bar_content, GTK_ALIGN_START);
  gtk_widget_set_valign(editor->bar_content, GTK_ALIGN_START);
  gtk_widget_set_hexpand(editor->bar_content, FALSE);
  gtk_widget_set_vexpand(editor->bar_content, FALSE);
  gtk_widget_set_hexpand(editor->bar, FALSE);
  gtk_widget_set_vexpand(editor->bar, FALSE);

  g_signal_connect(editor->buffer, "insert-text",
                   G_CALLBACK(on_bar_insert_text), editor);
  g_signal_connect(editor->buffer, "changed", G_CALLBACK(on_buffer_changed),
                   editor);
  g_signal_connect(editor->buffer, "delete-range",
                   G_CALLBACK(on_bar_delete_range), editor);
  g_signal_connect(editor->buffer, "mark-set", G_CALLBACK(on_bar_mark_set),
                   editor);
  g_signal_connect(editor->buffer, "mark-set",
                   G_CALLBACK(on_buffer_mark_changed), editor);
  g_signal_connect(editor->buffer, "apply-tag",
                   G_CALLBACK(on_buffer_tag_changed), editor);
  g_signal_connect(editor->buffer, "remove-tag",
                   G_CALLBACK(on_buffer_tag_changed), editor);
  g_signal_connect_after(editor->buffer, "insert-text",
                         G_CALLBACK(on_buffer_inserted_after), editor);

  editor->key_controller = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(editor->key_controller,
                                             GTK_PHASE_CAPTURE);
  g_signal_connect(editor->key_controller, "key-pressed",
                   G_CALLBACK(on_key_pressed), editor);
  gtk_widget_add_controller(editor->view, editor->key_controller);

  editor->focus_controller = gtk_event_controller_focus_new();
  g_signal_connect(editor->focus_controller, "leave",
                   G_CALLBACK(on_focus_leave), editor);
  gtk_widget_add_controller(editor->view, editor->focus_controller);

  f_editor_set_visible(editor, false);
  return editor;
}

GtkWidget *f_editor_widget(FEditor *editor) {
  return editor->scroll;
}

GtkWidget *f_editor_toolbar_widget(FEditor *editor) { return editor->bar; }

void f_editor_set_visible(FEditor *editor, bool visible) {
  if (editor == NULL) {
    return;
  }
  gtk_widget_set_visible(editor->scroll, visible);
  gtk_widget_set_visible(editor->bar, visible);
}

int f_editor_toolbar_height(FEditor *editor) {
  int minimum = 0;
  int natural = 0;
  int minimum_width = 0;
  int natural_width = 0;
  gtk_widget_measure(editor->bar_content, GTK_ORIENTATION_HORIZONTAL, -1,
                     &minimum_width, &natural_width, NULL, NULL);
  gtk_widget_measure(editor->bar_content, GTK_ORIENTATION_VERTICAL,
                     natural_width, &minimum, &natural, NULL, NULL);
  return natural + (natural_width > editor->extent_width ? 16 : 0);
}

void f_editor_set_extent(FEditor *editor, int width, double content_height) {
  editor->extent_width = MAX(width, 1);
  editor->extent_content_height = MAX((int)ceil(content_height), 0);
  gtk_widget_set_size_request(editor->scroll, editor->extent_width,
                              editor->extent_content_height);
  gtk_widget_set_size_request(editor->bar, editor->extent_width,
                              f_editor_toolbar_height(editor));
  if (editor->active && editor->resize_source == 0) {
    editor->resize_source = g_idle_add(resize_to_content_idle, editor);
  }
}

void f_editor_set_escape_commits(FEditor *editor, bool commits) {
  editor->escape_commits = commits;
}

void f_editor_set_changed_callback(FEditor *editor, FEditorChangedFunc changed,
                                   gpointer user_data) {
  editor->changed = changed;
  editor->changed_data = user_data;
}

void f_editor_set_cursor_changed_callback(FEditor *editor,
                                          FEditorCursorChangedFunc changed,
                                          gpointer user_data) {
  editor->cursor_changed = changed;
  editor->cursor_changed_data = user_data;
}

void f_editor_set_paste_callback(FEditor *editor, FEditorPasteFunc paste,
                                 gpointer user_data) {
  editor->paste = paste;
  editor->paste_data = user_data;
}

bool f_editor_copy_selection(FEditor *editor) {
  if (editor == NULL || !editor->active) {
    return false;
  }
  GtkTextIter start;
  GtkTextIter end;
  if (!gtk_text_buffer_get_selection_bounds(editor->buffer, &start, &end)) {
    return false;
  }
  GdkClipboard *clipboard = gtk_widget_get_clipboard(editor->view);
  gtk_text_buffer_copy_clipboard(editor->buffer, clipboard);
  char *text = gtk_text_buffer_get_text(editor->buffer, &start, &end, TRUE);
  GdkContentProvider *plain =
      gdk_content_provider_new_typed(G_TYPE_STRING, text);
  GdkContentProvider *native = gdk_clipboard_get_content(clipboard);
  if (native != NULL) {
    GdkContentProvider *providers[] = {plain, g_object_ref(native)};
    GdkContentProvider *combined =
        gdk_content_provider_new_union(providers, G_N_ELEMENTS(providers));
    if (!gdk_clipboard_set_content(clipboard, combined)) {
      gdk_clipboard_set_text(clipboard, text);
    }
    g_object_unref(combined);
  } else {
    if (!gdk_clipboard_set_content(clipboard, plain)) {
      gdk_clipboard_set_text(clipboard, text);
    }
    g_object_unref(plain);
  }
  g_free(text);
  return true;
}

bool f_editor_move_cursor_to_boundary(FEditor *editor, bool end,
                                      bool extend_selection) {
  if (editor == NULL || !editor->active) {
    return false;
  }
  GtkTextIter destination;
  GtkTextIter anchor;
  if (end) {
    gtk_text_buffer_get_end_iter(editor->buffer, &destination);
  } else {
    gtk_text_buffer_get_start_iter(editor->buffer, &destination);
  }
  if (extend_selection) {
    gtk_text_buffer_get_iter_at_mark(
        editor->buffer, &anchor,
        gtk_text_buffer_get_selection_bound(editor->buffer));
    gtk_text_buffer_select_range(editor->buffer, &destination, &anchor);
  } else {
    gtk_text_buffer_place_cursor(editor->buffer, &destination);
  }
  gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->view), &destination, 0.05,
                               FALSE, 0.0, 0.0);
  return true;
}

void f_editor_set_composed_preview(FEditor *editor, bool enabled) {
  if (editor == NULL || editor->composed_preview == enabled) {
    return;
  }
  editor->composed_preview = enabled;
  bool was_committing = editor->committing;
  editor->committing = true;
  GtkTextIter start;
  GtkTextIter end;
  gtk_text_buffer_get_bounds(editor->buffer, &start, &end);
  GtkTextTag *hidden = gtk_text_tag_table_lookup(
      gtk_text_buffer_get_tag_table(editor->buffer), "folio-composed-hidden");
  if (hidden != NULL && !gtk_text_iter_equal(&start, &end)) {
    if (enabled) {
      gtk_text_buffer_apply_tag(editor->buffer, hidden, &start, &end);
    } else {
      gtk_text_buffer_remove_tag(editor->buffer, hidden, &start, &end);
    }
  }
  editor->committing = was_committing;
  gtk_widget_add_css_class(editor->scroll, "folio-composed-preview");
  gtk_widget_add_css_class(editor->view, "folio-composed-preview");
  if (!enabled) {
    gtk_widget_remove_css_class(editor->scroll, "folio-composed-preview");
    gtk_widget_remove_css_class(editor->view, "folio-composed-preview");
  }
  gtk_widget_set_can_target(editor->bar, TRUE);
  gtk_widget_set_can_target(editor->scroll, !enabled);
  gtk_widget_set_can_target(editor->view, !enabled);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(editor->view), !enabled);
}

void f_editor_grab_focus(FEditor *editor) {
  if (editor != NULL && editor->active) {
    gtk_widget_grab_focus(editor->view);
  }
}

static gboolean pending_cursor_idle(gpointer user_data) {
  FEditorPendingCursor *pending = user_data;
  FEditor *editor = pending->editor;
  editor->pending_cursor_source = 0;
  if (editor->active && editor->block == pending->block &&
      pending->relative_widget != NULL) {
    graphene_point_t point;
    graphene_point_init(&point, pending->x, pending->y);
    graphene_point_t view_point;
    /* gtk_widget_compute_point replaces the deprecated (4.12)
     * gtk_widget_translate_coordinates in GTK4. */
    if (gtk_widget_compute_point(pending->relative_widget, editor->view, &point,
                                 &view_point)) {
      int buffer_x = 0;
      int buffer_y = 0;
      gtk_text_view_window_to_buffer_coords(
          GTK_TEXT_VIEW(editor->view), GTK_TEXT_WINDOW_WIDGET,
          (int)view_point.x, (int)view_point.y, &buffer_x, &buffer_y);
      GtkTextIter iter;
      if (gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(editor->view), &iter,
                                             buffer_x, buffer_y)) {
        gtk_text_buffer_place_cursor(editor->buffer, &iter);
      }
    }
  }
  if (editor->pending_cursor == pending) {
    editor->pending_cursor = NULL;
  }
  if (pending->relative_widget != NULL) {
    g_object_unref(pending->relative_widget);
  }
  g_free(pending);
  return G_SOURCE_REMOVE;
}

static void clear_pending_cursor(FEditor *editor) {
  if (editor->pending_cursor_source != 0) {
    g_source_remove(editor->pending_cursor_source);
    editor->pending_cursor_source = 0;
  }
  if (editor->pending_cursor != NULL) {
    if (editor->pending_cursor->relative_widget != NULL) {
      g_object_unref(editor->pending_cursor->relative_widget);
    }
    g_free(editor->pending_cursor);
    editor->pending_cursor = NULL;
  }
}

static void f_editor_begin_internal(FEditor *editor, FBlock *block, double zoom,
                                    GtkWidget *relative_widget, double x, double y,
                                    bool has_point) {
  editor->block = block;
  editor->active = true;
  editor->committing = false;
  set_zoom(editor, zoom);
  load_buffer(editor);
  f_editor_set_visible(editor, true);
  gtk_widget_grab_focus(editor->view);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(editor->buffer, &end);
  gtk_text_buffer_place_cursor(editor->buffer, &end);
  refresh_bar(editor);
  if (has_point && relative_widget != NULL) {
    clear_pending_cursor(editor);
    FEditorPendingCursor *pending = g_new0(FEditorPendingCursor, 1);
    pending->editor = editor;
    pending->block = block;
    pending->relative_widget = g_object_ref(relative_widget);
    pending->x = x;
    pending->y = y;
    editor->pending_cursor = pending;
    editor->pending_cursor_source = g_idle_add(pending_cursor_idle, pending);
  }
}

void f_editor_begin(FEditor *editor, FBlock *block, double zoom) {
  f_editor_begin_internal(editor, block, zoom, NULL, 0, 0, false);
}

void f_editor_begin_at(FEditor *editor, FBlock *block, double zoom,
                       GtkWidget *relative_widget, double x, double y) {
  f_editor_begin_internal(editor, block, zoom, relative_widget, x, y, true);
}

void f_editor_cancel(FEditor *editor) {
  editor->committing = true;
  editor->active = false;
  editor->block = NULL;
  f_editor_set_visible(editor, false);
  if (editor->done != NULL) {
    editor->done(editor, editor->user_data, false, true);
  }
}

FBlock *f_editor_block(FEditor *editor) {
  return editor->block;
}

static char *editor_line_text(FEditor *editor, const GtkTextIter *iter) {
  GtkTextIter start = *iter;
  gtk_text_iter_set_line_offset(&start, 0);
  GtkTextIter end = start;
  gtk_text_iter_forward_to_line_end(&end);
  return gtk_text_buffer_get_text(editor->buffer, &start, &end, TRUE);
}

static bool editor_iter_location(FEditor *editor, const GtkTextIter *iter,
                                 guint32 *paragraph, guint64 *byte_offset) {
  char *line = editor_line_text(editor, iter);
  glong chars = g_utf8_strlen(line, -1);
  glong offset = MIN((glong)gtk_text_iter_get_line_offset(iter), chars);
  const char *cursor = g_utf8_offset_to_pointer(line, offset);
  *paragraph = (guint32)MAX(gtk_text_iter_get_line(iter), 0);
  *byte_offset = (guint64)(cursor - line);
  g_free(line);
  return true;
}

static bool editor_iter_at_text_position(FEditor *editor, guint32 paragraph,
                                         guint64 byte_offset,
                                         GtkTextIter *iter) {
  gint line_count = gtk_text_buffer_get_line_count(editor->buffer);
  if (line_count <= 0) {
    return false;
  }
  gint line_number = (gint)MIN(paragraph, (guint32)(line_count - 1));
  if (!gtk_text_buffer_get_iter_at_line(editor->buffer, iter, line_number)) {
    return false;
  }
  char *line = editor_line_text(editor, iter);
  gsize length = strlen(line);
  gsize byte = (gsize)MIN(byte_offset, (guint64)length);
  while (byte > 0 && byte < length && (line[byte] & 0xc0) == 0x80) {
    byte--;
  }
  glong char_offset = g_utf8_pointer_to_offset(line, line + byte);
  gtk_text_iter_forward_chars(iter, (gint)char_offset);
  g_free(line);
  return true;
}

bool f_editor_get_cursor_location(FEditor *editor, guint32 *paragraph,
                                  guint64 *byte_offset) {
  if (editor == NULL || editor->block == NULL ||
      paragraph == NULL || byte_offset == NULL) {
    return false;
  }
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_mark(editor->buffer, &iter,
                                   gtk_text_buffer_get_insert(editor->buffer));
  return editor_iter_location(editor, &iter, paragraph, byte_offset);
}

void f_editor_place_cursor(FEditor *editor, guint32 paragraph,
                           guint64 byte_offset) {
  if (editor == NULL || editor->block == NULL) {
    return;
  }
  GtkTextIter iter;
  if (!editor_iter_at_text_position(editor, paragraph, byte_offset, &iter)) {
    return;
  }
  gtk_text_buffer_place_cursor(editor->buffer, &iter);
  gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->view), &iter, 0.05, FALSE,
                               0.0, 0.0);
}

bool f_editor_get_selection_location(FEditor *editor,
                                     guint32 *start_paragraph,
                                     guint64 *start_byte,
                                     guint32 *end_paragraph,
                                     guint64 *end_byte) {
  if (editor == NULL || editor->block == NULL || start_paragraph == NULL ||
      start_byte == NULL || end_paragraph == NULL || end_byte == NULL) {
    return false;
  }
  GtkTextIter start;
  GtkTextIter end;
  if (!gtk_text_buffer_get_selection_bounds(editor->buffer, &start, &end)) {
    return false;
  }
  editor_iter_location(editor, &start, start_paragraph, start_byte);
  editor_iter_location(editor, &end, end_paragraph, end_byte);
  return *start_paragraph != *end_paragraph || *start_byte != *end_byte;
}

size_t f_editor_word_count(FEditor *editor) {
  if (editor == NULL || editor->buffer == NULL) {
    return 0;
  }
  GtkTextIter start;
  GtkTextIter end;
  gtk_text_buffer_get_bounds(editor->buffer, &start, &end);
  char *text = gtk_text_buffer_get_text(editor->buffer, &start, &end, TRUE);
  size_t count = f_word_count(text);
  g_free(text);
  return count;
}

GtkTextMark *f_editor_create_anchor_mark(FEditor *editor, guint32 paragraph,
                                         guint64 byte_offset,
                                         bool stick_after_insertions) {
  if (editor == NULL || editor->block == NULL) {
    return NULL;
  }
  GtkTextIter iter;
  if (!editor_iter_at_text_position(editor, paragraph, byte_offset, &iter)) {
    return NULL;
  }
  return gtk_text_buffer_create_mark(editor->buffer, NULL, &iter,
                                     !stick_after_insertions);
}

bool f_editor_get_anchor_mark_location(FEditor *editor, GtkTextMark *mark,
                                       guint32 *paragraph,
                                       guint64 *byte_offset) {
  if (editor == NULL || mark == NULL || gtk_text_mark_get_deleted(mark) ||
      paragraph == NULL || byte_offset == NULL) {
    return false;
  }
  GtkTextIter iter;
  gtk_text_buffer_get_iter_at_mark(editor->buffer, &iter, mark);
  return editor_iter_location(editor, &iter, paragraph, byte_offset);
}

void f_editor_delete_anchor_mark(FEditor *editor, GtkTextMark *mark) {
  if (editor != NULL && mark != NULL && !gtk_text_mark_get_deleted(mark)) {
    gtk_text_buffer_delete_mark(editor->buffer, mark);
  }
}

void f_editor_begin_composed_selection(FEditor *editor, guint32 paragraph,
                                       guint64 byte_offset) {
  if (editor == NULL || !editor->active) {
    return;
  }
  f_editor_end_composed_selection(editor);
  GtkTextIter iter;
  if (!editor_iter_at_text_position(editor, paragraph, byte_offset, &iter)) {
    return;
  }
  gtk_text_buffer_place_cursor(editor->buffer, &iter);
  editor->composed_anchor = gtk_text_buffer_create_mark(
      editor->buffer, NULL, &iter, TRUE);
  editor->composed_selecting = true;
}

void f_editor_update_composed_selection(FEditor *editor, guint32 paragraph,
                                        guint64 byte_offset) {
  if (editor == NULL || !editor->composed_selecting ||
      editor->composed_anchor == NULL) {
    return;
  }
  GtkTextIter cursor;
  GtkTextIter anchor;
  if (!editor_iter_at_text_position(editor, paragraph, byte_offset, &cursor)) {
    return;
  }
  gtk_text_buffer_get_iter_at_mark(editor->buffer, &anchor,
                                   editor->composed_anchor);
  gtk_text_buffer_select_range(editor->buffer, &cursor, &anchor);
  refresh_bar(editor);
}

void f_editor_end_composed_selection(FEditor *editor) {
  if (editor == NULL) {
    return;
  }
  if (editor->composed_anchor != NULL) {
    gtk_text_buffer_delete_mark(editor->buffer, editor->composed_anchor);
    editor->composed_anchor = NULL;
  }
  editor->composed_selecting = false;
}

static guint mark_mask_at(GtkTextIter *iter) {
  GSList *tags = gtk_text_iter_get_tags(iter);
  guint mask = 0;
  for (guint m = 0; EDITOR_MARK_NAMES[m] != NULL; m++) {
    for (GSList *item = tags; item != NULL; item = item->next) {
      GtkTextTag *tag = item->data;
      char *name = NULL;
      g_object_get(tag, "name", &name, NULL);
      bool matches = name != NULL && strcmp(name, EDITOR_MARK_NAMES[m]) == 0;
      g_free(name);
      if (matches) {
        mask |= (1u << m);
        break;
      }
    }
  }
  g_slist_free(tags);
  return mask;
}

/* Appends one paragraph-style marker (0xFE style 0xFE) to a signature,
 * resolving the style the same way collect() falls back to the previous
 * paragraph when no style tag is present on the line. */
static void append_style_marker(GString *out, GtkTextIter *iter,
                                FTextContent *old, guint line_index) {
  const char *style = style_tag_at(iter);
  if (style == NULL) {
    FParagraph *previous = line_index < old->paragraphs->len
                               ? g_ptr_array_index(old->paragraphs, line_index)
                               : NULL;
    style = previous != NULL ? previous->style : "body";
    if (style == NULL) {
      style = "body";
    }
  }
  if (strcmp(style, "code_block") == 0) {
    style = "code";
  }
  g_string_append_c(out, (char)0xFE);
  g_string_append(out, style);
  g_string_append_c(out, (char)0xFE);
}

FTextContent *f_editor_collect(FEditor *editor) {
  if (editor->block == NULL || editor->block->kind != F_BLOCK_TEXT) {
    return NULL;
  }
  FTextContent *old = &editor->block->content.text;
  GString *original = g_string_new(NULL);
  for (guint p = 0; p < old->paragraphs->len; p++) {
    if (p > 0) {
      g_string_append_c(original, '\n');
    }
    char *text = f_paragraph_plain_text(g_ptr_array_index(old->paragraphs, p));
    g_string_append(original, text);
    g_free(text);
  }
  GtkTextIter start;
  GtkTextIter end;
  gtk_text_buffer_get_bounds(editor->buffer, &start, &end);
  char *current = gtk_text_buffer_get_text(editor->buffer, &start, &end, TRUE);
  bool unchanged = g_strcmp0(current, original->str) == 0;
  if (unchanged) {
    /* Tag-only edits (Ctrl+B…) keep the same text: compare the per-character
     * mark signature too, or the new marks would be silently dropped. */
    GString *before = g_string_new(NULL);
    for (guint p = 0; p < old->paragraphs->len; p++) {
      if (p > 0) {
        g_string_append_c(before, (char)0xFF);
      }
      FParagraph *paragraph = g_ptr_array_index(old->paragraphs, p);
      /* Style is part of "unchanged": a style-only edit (bar dropdown) must
       * rebuild, with the same semantics as a mark-only edit. Emitted at the
       * paragraph start to mirror the buffer-side signature. */
      g_string_append_c(before, (char)0xFE);
      /* Mirror the after-side normalization (code_block tag -> "code" style)
       * so either spelling in stored data signatures identically. */
      const char *before_style =
          paragraph->style != NULL ? paragraph->style : "body";
      if (strcmp(before_style, "code_block") == 0) {
        before_style = "code";
      }
      g_string_append(before, before_style);
      g_string_append_c(before, (char)0xFE);
      for (guint s = 0; s < paragraph->spans->len; s++) {
        FSpan *span = g_ptr_array_index(paragraph->spans, s);
        guint mask = 0;
        for (guint m = 0; m < span->marks->len; m++) {
          const char *mark = g_ptr_array_index(span->marks, m);
          for (guint k = 0; EDITOR_MARK_NAMES[k] != NULL; k++) {
            if (strcmp(mark, EDITOR_MARK_NAMES[k]) == 0) {
              mask |= (1u << k);
            }
          }
        }
        for (const char *c = span->text; c != NULL && *c != '\0';
             c = g_utf8_find_next_char(c, NULL)) {
          /* Per-character record: mask byte, link, NUL, color, NUL. The
           * delimiters make the encoding injective across records. */
          g_string_append_c(before, (char)mask);
          g_string_append(before, span->link != NULL ? span->link : "");
          g_string_append_c(before, '\0');
          g_string_append(before, span->color != NULL ? span->color : "");
          g_string_append_c(before, '\0');
        }
      }
    }
    GString *after = g_string_new(NULL);
    GtkTextIter iter = start;
    guint line_index = 0;
    bool at_line_start = true;
    while (!gtk_text_iter_equal(&iter, &end)) {
      if (at_line_start) {
        append_style_marker(after, &iter, old, line_index);
        at_line_start = false;
      }
      guint8 byte = (guint8)mark_mask_at(&iter);
      if (gtk_text_iter_get_char(&iter) == '\n') {
        g_string_append_c(after, (char)0xFF);
        at_line_start = true;
        line_index++;
      } else {
        char *iter_link = NULL;
        char *iter_color = NULL;
        span_attrs_at(&iter, &iter_link, &iter_color);
        g_string_append_c(after, (char)byte);
        g_string_append(after, iter_link != NULL ? iter_link : "");
        g_string_append_c(after, '\0');
        g_string_append(after, iter_color != NULL ? iter_color : "");
        g_string_append_c(after, '\0');
        g_free(iter_link);
        g_free(iter_color);
      }
      gtk_text_iter_forward_char(&iter);
    }
    /* Trailing empty paragraph (text ends with '\n', or a single empty
     * paragraph): the loop never emits its style marker, but "before" has
     * it — without this the signature always mismatches and collect()
     * rebuilds, silently dropping span link/color on a no-op edit. */
    if (at_line_start) {
      append_style_marker(after, &iter, old, line_index);
    }
    unchanged = before->len == after->len &&
                memcmp(before->str, after->str, before->len) == 0;
    g_string_free(before, TRUE);
    g_string_free(after, TRUE);
  }
  g_string_free(original, TRUE);
  if (unchanged) {
    g_free(current);
    return NULL;
  }
  FTextContent *content = g_new0(FTextContent, 1);
  content->paragraphs =
      g_ptr_array_new_with_free_func((GDestroyNotify)f_paragraph_free);
  content->extra = json_object_new_object();
  int line_count = gtk_text_buffer_get_line_count(editor->buffer);
  GtkTextIter cursor;
  gtk_text_buffer_get_start_iter(editor->buffer, &cursor);
  for (int i = 0; i < line_count; i++) {
    FParagraph *paragraph = f_paragraph_body("");
    g_ptr_array_set_size(paragraph->spans, 0);
    FParagraph *previous =
        i < (int)old->paragraphs->len ? g_ptr_array_index(old->paragraphs, i) : NULL;
    if (previous != NULL) {
      g_free(paragraph->style);
      paragraph->style = g_strdup(previous->style);
      g_free(paragraph->align);
      paragraph->align = g_strdup(previous->align);
      paragraph->indent = previous->indent;
      paragraph->checked = previous->checked;
      if (previous->lang != NULL) {
        paragraph->lang = g_strdup(previous->lang);
      }
      json_object_put(paragraph->extra);
      paragraph->extra = json_object_get(previous->extra);
    }
    /* A style tag set from the format bar (or present since load) wins over
     * the inherited style; "body" is explicit so Normal can undo a heading. */
    {
      const char *detected = style_tag_at(&cursor);
      if (detected != NULL) {
        g_free(paragraph->style);
        paragraph->style =
            g_strdup(strcmp(detected, "code_block") == 0 ? "code" : detected);
      }
    }
    GtkTextIter line_end = cursor;
    if (!gtk_text_iter_ends_line(&line_end)) {
      gtk_text_iter_forward_to_line_end(&line_end);
    }
    GtkTextIter run = cursor;
    while (!gtk_text_iter_equal(&run, &line_end)) {
      guint mask = mark_mask_at(&run);
      char *run_link = NULL;
      char *run_color = NULL;
      span_attrs_at(&run, &run_link, &run_color);
      GtkTextIter run_end = run;
      while (!gtk_text_iter_equal(&run_end, &line_end)) {
        if (mark_mask_at(&run_end) != mask) {
          break;
        }
        char *next_link = NULL;
        char *next_color = NULL;
        span_attrs_at(&run_end, &next_link, &next_color);
        bool same = g_strcmp0(next_link, run_link) == 0 &&
                    g_strcmp0(next_color, run_color) == 0;
        g_free(next_link);
        g_free(next_color);
        if (!same) {
          break;
        }
        gtk_text_iter_forward_char(&run_end);
      }
      char *text = gtk_text_buffer_get_text(editor->buffer, &run, &run_end, TRUE);
      const char *marks[9];
      guint mark_count = 0;
      for (guint m = 0; EDITOR_MARK_NAMES[m] != NULL; m++) {
        if ((mask & (1u << m)) != 0) {
          marks[mark_count++] = EDITOR_MARK_NAMES[m];
        }
      }
      marks[mark_count] = NULL;
      FSpan *span = f_span_marked(text, marks);
      span->link = run_link;   /* transferred */
      span->color = run_color; /* transferred */
      g_ptr_array_add(paragraph->spans, span);
      g_free(text);
      run = run_end;
    }
    g_ptr_array_add(content->paragraphs, paragraph);
    cursor = line_end;
    if (!gtk_text_iter_is_end(&cursor)) {
      gtk_text_iter_forward_char(&cursor);
    }
  }
  g_free(current);
  return content;
}

void f_editor_free(FEditor *editor) {
  if (editor == NULL) {
    return;
  }
  clear_pending_cursor(editor);
  g_idle_remove_by_data(editor);
  if (editor->link_button != NULL) {
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(editor->link_button), NULL);
  }
  if (editor->color_button != NULL) {
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(editor->color_button), NULL);
  }
  f_editor_end_composed_selection(editor);
  if (editor->buffer != NULL) {
    g_signal_handlers_disconnect_by_data(editor->buffer, editor);
  }
  if (editor->key_controller != NULL) {
    g_signal_handlers_disconnect_by_data(editor->key_controller, editor);
    gtk_widget_remove_controller(editor->view, editor->key_controller);
  }
  if (editor->focus_controller != NULL) {
    g_signal_handlers_disconnect_by_data(editor->focus_controller, editor);
    gtk_widget_remove_controller(editor->view, editor->focus_controller);
  }
  g_free(editor->zoom_class);
  g_free(editor);
}
