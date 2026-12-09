#pragma once

#include <gtk/gtk.h>

#include "canvas.h"
#include "core/model.h"

/* Modal editor for a table block: one entry per cell plus row/column
 * operations. Changes apply live to the block (the caller pushed undo). */
void f_table_editor_open(GtkWindow *parent, FCanvas *canvas, FBlock *block);
