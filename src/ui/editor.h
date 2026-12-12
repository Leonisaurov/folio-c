#pragma once

#include <gtk/gtk.h>

#include "core/model.h"

/* Inline rich-text editor shown over a text block on the canvas.
 * It maps the block's paragraphs/spans to a GtkTextBuffer with tags and back. */

typedef struct FEditor FEditor;

typedef void (*FEditorDoneFunc)(FEditor *editor, gpointer user_data,
                                bool commit, bool via_key);

FEditor *f_editor_new(FEditorDoneFunc done, gpointer user_data);
GtkWidget *f_editor_widget(FEditor *editor);
int f_editor_toolbar_height(FEditor *editor);
void f_editor_set_extent(FEditor *editor, int width, double content_height);

/* When enabled, Escape commits instead of cancelling. */
void f_editor_set_escape_commits(FEditor *editor, bool commits);

/* Starts editing `block` at the given zoom level. */
void f_editor_begin(FEditor *editor, FBlock *block, double zoom);
/* Starts editing `block` and, once laid out, places the cursor at the
 * point (x, y) given in `relative_widget` coordinates when possible. */
void f_editor_begin_at(FEditor *editor, FBlock *block, double zoom,
                       GtkWidget *relative_widget, double x, double y);
void f_editor_cancel(FEditor *editor);
FBlock *f_editor_block(FEditor *editor);

/* Builds the new text content from the buffer, or NULL when the text did not
 * change (preserving links/colors that the inline editor cannot represent).
 * The caller owns the result. */
FTextContent *f_editor_collect(FEditor *editor);

void f_editor_free(FEditor *editor);
