#pragma once

#include <gtk/gtk.h>

#include "core/model.h"

/* Inline rich-text editor shown over a text block on the canvas.
 * It maps the block's paragraphs/spans to a GtkTextBuffer with tags and back. */

typedef struct FEditor FEditor;

typedef void (*FEditorDoneFunc)(FEditor *editor, gpointer user_data,
                                bool commit, bool via_key);
typedef void (*FEditorChangedFunc)(FEditor *editor, gpointer user_data);
typedef void (*FEditorCursorChangedFunc)(FEditor *editor, gpointer user_data);
typedef void (*FEditorPasteFunc)(FEditor *editor, GdkClipboard *clipboard,
                                 gpointer user_data);

FEditor *f_editor_new(FEditorDoneFunc done, gpointer user_data);
/* `f_editor_widget` is the scrolling text surface; the toolbar is separate so
 * the canvas can pass pointer events through only the composed text area. */
GtkWidget *f_editor_widget(FEditor *editor);
GtkWidget *f_editor_toolbar_widget(FEditor *editor);
void f_editor_set_visible(FEditor *editor, bool visible);
int f_editor_toolbar_height(FEditor *editor);
void f_editor_set_extent(FEditor *editor, int width, double content_height);

/* When enabled, Escape commits instead of cancelling. */
void f_editor_set_escape_commits(FEditor *editor, bool commits);
void f_editor_set_changed_callback(FEditor *editor, FEditorChangedFunc changed,
                                   gpointer user_data);
void f_editor_set_cursor_changed_callback(FEditor *editor,
                                          FEditorCursorChangedFunc changed,
                                          gpointer user_data);
void f_editor_set_paste_callback(FEditor *editor, FEditorPasteFunc paste,
                                 gpointer user_data);
bool f_editor_copy_selection(FEditor *editor);
bool f_editor_move_cursor_to_boundary(FEditor *editor, bool end,
                                      bool extend_selection);
void f_editor_set_composed_preview(FEditor *editor, bool enabled);
void f_editor_grab_focus(FEditor *editor);
void f_editor_begin_composed_selection(FEditor *editor, guint32 paragraph,
                                       guint64 byte_offset);
void f_editor_update_composed_selection(FEditor *editor, guint32 paragraph,
                                        guint64 byte_offset);
void f_editor_end_composed_selection(FEditor *editor);

/* Starts editing `block` at the given zoom level. */
void f_editor_begin(FEditor *editor, FBlock *block, double zoom);
void f_editor_place_cursor(FEditor *editor, guint32 paragraph,
                           guint64 byte_offset);
/* Starts editing `block` and, once laid out, places the cursor at the
 * point (x, y) given in `relative_widget` coordinates when possible. */
void f_editor_begin_at(FEditor *editor, FBlock *block, double zoom,
                       GtkWidget *relative_widget, double x, double y);
void f_editor_cancel(FEditor *editor);
FBlock *f_editor_block(FEditor *editor);
bool f_editor_get_cursor_location(FEditor *editor, guint32 *paragraph,
                                  guint64 *byte_offset);
bool f_editor_get_selection_location(FEditor *editor,
                                     guint32 *start_paragraph,
                                     guint64 *start_byte,
                                     guint32 *end_paragraph,
                                     guint64 *end_byte);
size_t f_editor_word_count(FEditor *editor);
GtkTextMark *f_editor_create_anchor_mark(FEditor *editor, guint32 paragraph,
                                         guint64 byte_offset,
                                         bool stick_after_insertions);
bool f_editor_get_anchor_mark_location(FEditor *editor, GtkTextMark *mark,
                                       guint32 *paragraph,
                                       guint64 *byte_offset);
void f_editor_delete_anchor_mark(FEditor *editor, GtkTextMark *mark);

/* Builds the new text content from the buffer, or NULL when the text did not
 * change (preserving links/colors that the inline editor cannot represent).
 * The caller owns the result. */
FTextContent *f_editor_collect(FEditor *editor);

void f_editor_free(FEditor *editor);
