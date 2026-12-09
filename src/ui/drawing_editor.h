#pragma once

#include <gtk/gtk.h>

#include "core/model.h"
#include "ui/canvas.h"

/* Modal drawing editor for a drawing block. Changes are written back into the
 * block and the canvas is notified. */
void f_drawing_editor_open(GtkWindow *parent, FCanvas *canvas, FBlock *block);
