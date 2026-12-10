#include "editor.h"

#include <string.h>

#include "core/str.h"

struct FEditor {
  GtkWidget *scroll;
  GtkWidget *view;
  GtkTextBuffer *buffer;
  GtkCssProvider *css;
  FBlock *block;
  FEditorDoneFunc done;
  gpointer user_data;
  bool committing;
  bool active;
  char *zoom_class;
};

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

static void load_buffer(FEditor *editor) {
  FBlock *block = editor->block;
  GtkTextBuffer *buffer = editor->buffer;
  gtk_text_buffer_set_text(buffer, "", 0);
  if (block == NULL || block->kind != F_BLOCK_TEXT) {
    return;
  }
  FTextContent *content = &block->content.text;
  int offset = 0;
  for (guint p = 0; p < content->paragraphs->len; p++) {
    FParagraph *paragraph = g_ptr_array_index(content->paragraphs, p);
    int paragraph_start = offset;
    for (guint s = 0; s < paragraph->spans->len; s++) {
      FSpan *span = g_ptr_array_index(paragraph->spans, s);
      int span_start = offset;
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter(buffer, &iter);
      gtk_text_buffer_insert(buffer, &iter, span->text, -1);
      offset += (int)strlen(span->text);
      for (guint m = 0; m < span->marks->len; m++) {
        apply_tag(buffer, g_ptr_array_index(span->marks, m), span_start, offset);
      }
    }
    if (paragraph->style != NULL) {
      apply_tag(buffer, paragraph->style, paragraph_start, offset);
    }
    if (p + 1 < content->paragraphs->len) {
      GtkTextIter iter;
      gtk_text_buffer_get_end_iter(buffer, &iter);
      gtk_text_buffer_insert(buffer, &iter, "\n", -1);
      offset += 1;
    }
  }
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
      "textview.folio-editor text { background: #ffffff; }\n");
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
  int percent = (int)CLAMP(zoom * 100.0, 25.0, 400.0);
  char *klass = g_strdup_printf("zoom-%d", percent);
  if (!g_hash_table_contains(zoom_classes, klass)) {
    g_string_append_printf(zoom_css,
                           "textview.%s { font-size: %.2fpx; }\n", klass,
                           15.0 * (double)percent / 100.0);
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
}

/* Ctrl+B/I/U/S toggles the mark over the selection (or the word at the
 * cursor); commit rebuilds spans from tags in f_editor_collect(). */
static void toggle_mark(FEditor *editor, const char *tag_name) {
  GtkTextBuffer *buffer = editor->buffer;
  GtkTextIter start;
  GtkTextIter end;
  if (!gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) {
    gtk_text_buffer_get_iter_at_mark(buffer, &start,
                                     gtk_text_buffer_get_insert(buffer));
    end = start;
    gtk_text_iter_forward_word_end(&end);
    gtk_text_iter_backward_word_start(&start);
    if (gtk_text_iter_equal(&start, &end)) {
      return; /* no word under the cursor */
    }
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
    const char *tag = NULL;
    switch (keyval) {
      case GDK_KEY_b: tag = "bold"; break;
      case GDK_KEY_i: tag = "italic"; break;
      case GDK_KEY_u: tag = "underline"; break;
      case GDK_KEY_s: tag = "strikethrough"; break;
      default: break;
    }
    if (tag != NULL) {
      toggle_mark(editor, tag);
      return TRUE;
    }
  }
  if (keyval == GDK_KEY_Escape) {
    f_editor_cancel(editor);
    return TRUE;
  }
  if ((state & GDK_CONTROL_MASK) != 0 && (keyval == GDK_KEY_Return ||
                                         keyval == GDK_KEY_KP_Enter)) {
    if (editor->done != NULL) {
      editor->done(editor, editor->user_data, true);
    }
    return TRUE;
  }
  return FALSE;
}

static void on_focus_leave(GtkEventControllerFocus *controller,
                           gpointer user_data) {
  FEditor *editor = user_data;
  if (!editor->active || editor->committing) {
    return;
  }
  if (editor->done != NULL) {
    editor->done(editor, editor->user_data, true);
  }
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
                                 GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(editor->scroll), editor->view);
  gtk_widget_add_css_class(editor->scroll, "view");
  gtk_widget_add_css_class(editor->scroll, "frame");

  GtkEventController *key = gtk_event_controller_key_new();
  g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_pressed), editor);
  gtk_widget_add_controller(editor->view, key);

  GtkEventController *focus = gtk_event_controller_focus_new();
  g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), editor);
  gtk_widget_add_controller(editor->view, focus);

  gtk_widget_set_visible(editor->scroll, FALSE);
  return editor;
}

GtkWidget *f_editor_widget(FEditor *editor) {
  return editor->scroll;
}

void f_editor_begin(FEditor *editor, FBlock *block, double zoom) {
  editor->block = block;
  editor->active = true;
  editor->committing = false;
  set_zoom(editor, zoom);
  load_buffer(editor);
  gtk_widget_set_visible(editor->scroll, TRUE);
  gtk_widget_grab_focus(editor->view);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(editor->buffer, &end);
  gtk_text_buffer_place_cursor(editor->buffer, &end);
}

void f_editor_cancel(FEditor *editor) {
  editor->committing = true;
  editor->active = false;
  editor->block = NULL;
  gtk_widget_set_visible(editor->scroll, FALSE);
  if (editor->done != NULL) {
    editor->done(editor, editor->user_data, false);
  }
}

FBlock *f_editor_block(FEditor *editor) {
  return editor->block;
}

static const char *const EDITOR_MARK_NAMES[] = {
    "bold", "italic", "underline", "strikethrough", "code", "highlight", NULL};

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
  char *current = gtk_text_buffer_get_text(editor->buffer, &start, &end, FALSE);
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
          g_string_append_c(before, (char)mask);
        }
      }
    }
    GString *after = g_string_new(NULL);
    GtkTextIter iter = start;
    while (!gtk_text_iter_equal(&iter, &end)) {
      guint8 byte = (guint8)mark_mask_at(&iter);
      if (gtk_text_iter_get_char(&iter) == '\n') {
        byte = 0xFF;
      }
      g_string_append_c(after, (char)byte);
      gtk_text_iter_forward_char(&iter);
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
    GtkTextIter line_end = cursor;
    if (!gtk_text_iter_ends_line(&line_end)) {
      gtk_text_iter_forward_to_line_end(&line_end);
    }
    GtkTextIter run = cursor;
    while (!gtk_text_iter_equal(&run, &line_end)) {
      guint mask = mark_mask_at(&run);
      GtkTextIter run_end = run;
      while (!gtk_text_iter_equal(&run_end, &line_end) &&
             mark_mask_at(&run_end) == mask) {
        gtk_text_iter_forward_char(&run_end);
      }
      char *text = gtk_text_buffer_get_text(editor->buffer, &run, &run_end, FALSE);
      const char *marks[8];
      guint mark_count = 0;
      for (guint m = 0; EDITOR_MARK_NAMES[m] != NULL; m++) {
        if ((mask & (1u << m)) != 0) {
          marks[mark_count++] = EDITOR_MARK_NAMES[m];
        }
      }
      marks[mark_count] = NULL;
      g_ptr_array_add(paragraph->spans, f_span_marked(text, marks));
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
  g_free(editor->zoom_class);
  g_free(editor);
}
