#include "drawing_editor.h"

#include <math.h>
#include <string.h>

typedef struct {
  GtkWidget *window;
  GtkWidget *area;
  GtkWidget *color_button;
  GtkWidget *width_spin;
  GtkWidget *eraser_toggle;
  FCanvas *canvas;
  FBlock *block;
  FStroke *current;
  guint strokes_at_open;
  double scale;
  double offset_x;
  double offset_y;
} DrawingEditor;

static void geometry(DrawingEditor *editor, int width, int height) {
  FDrawingContent *drawing = &editor->block->content.drawing;
  double dw = MAX(drawing->width, 1.0);
  double dh = MAX(drawing->height, 1.0);
  editor->scale = MIN((double)width / dw, (double)height / dh);
  editor->offset_x = ((double)width - dw * editor->scale) / 2.0;
  editor->offset_y = ((double)height - dh * editor->scale) / 2.0;
}

static void draw_stroke(cairo_t *cr, FStroke *stroke, double scale) {
  if (stroke->points->len == 0) {
    return;
  }
  double color[3] = {0.1, 0.1, 0.1};
  if (stroke->color != NULL && stroke->color[0] == '#') {
    for (int i = 0; i < 3; i++) {
      char pair[3] = {stroke->color[1 + i * 2], stroke->color[2 + i * 2], 0};
      color[i] = (double)strtol(pair, NULL, 16) / 255.0;
    }
  }
  cairo_set_source_rgb(cr, color[0], color[1], color[2]);
  cairo_set_line_width(cr, MAX(stroke->width * scale, 0.5));
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  FStrokePoint *first = g_ptr_array_index(stroke->points, 0);
  cairo_move_to(cr, first->x * scale, first->y * scale);
  for (guint i = 1; i < stroke->points->len; i++) {
    FStrokePoint *point = g_ptr_array_index(stroke->points, i);
    cairo_line_to(cr, point->x * scale, point->y * scale);
  }
  cairo_stroke(cr);
}

static void draw_area(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                      gpointer user_data) {
  DrawingEditor *editor = user_data;
  FDrawingContent *drawing = &editor->block->content.drawing;
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  geometry(editor, width, height);
  cairo_save(cr);
  cairo_translate(cr, editor->offset_x, editor->offset_y);
  cairo_rectangle(cr, 0, 0, drawing->width * editor->scale,
                  drawing->height * editor->scale);
  cairo_set_source_rgb(cr, 0.99, 0.99, 0.98);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
  cairo_set_line_width(cr, 1.0);
  cairo_rectangle(cr, 0, 0, drawing->width * editor->scale,
                  drawing->height * editor->scale);
  cairo_stroke(cr);
  for (guint i = 0; i < drawing->strokes->len; i++) {
    draw_stroke(cr, g_ptr_array_index(drawing->strokes, i), editor->scale);
  }
  if (editor->current != NULL) {
    draw_stroke(cr, editor->current, editor->scale);
  }
  cairo_restore(cr);
}

static void append_point(DrawingEditor *editor, double x, double y) {
  double world_x = (x - editor->offset_x) / editor->scale;
  double world_y = (y - editor->offset_y) / editor->scale;
  f_stroke_add_point(editor->current, world_x, world_y, 1.0, 0, 2);
}

static double segment_distance(double px, double py, double x1, double y1,
                               double x2, double y2) {
  double dx = x2 - x1;
  double dy = y2 - y1;
  double length_sq = dx * dx + dy * dy;
  double t = 0;
  if (length_sq > 0) {
    t = ((px - x1) * dx + (py - y1) * dy) / length_sq;
    t = CLAMP(t, 0.0, 1.0);
  }
  double cx = x1 + t * dx;
  double cy = y1 + t * dy;
  return hypot(px - cx, py - cy);
}

static bool stroke_hits(FStroke *stroke, double x, double y, double radius) {
  for (guint i = 0; i + 1 < stroke->points->len; i++) {
    FStrokePoint *a = g_ptr_array_index(stroke->points, i);
    FStrokePoint *b = g_ptr_array_index(stroke->points, i + 1);
    if (segment_distance(x, y, a->x, a->y, b->x, b->y) <=
        radius + stroke->width / 2.0) {
      return true;
    }
  }
  return false;
}

static void erase_at(DrawingEditor *editor, double x, double y, double radius) {
  FDrawingContent *drawing = &editor->block->content.drawing;
  for (gint i = (gint)drawing->strokes->len - 1; i >= 0; i--) {
    FStroke *stroke = g_ptr_array_index(drawing->strokes, (guint)i);
    if (stroke_hits(stroke, x, y, radius)) {
      g_ptr_array_remove_index(drawing->strokes, (guint)i);
    }
  }
}

static void drag_begin(GtkGestureDrag *gesture, double start_x, double start_y,
                       DrawingEditor *editor) {
  bool eraser = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(
      editor->eraser_toggle));
  if (eraser) {
    editor->current = NULL;
    return;
  }
  const GdkRGBA *rgba = gtk_color_dialog_button_get_rgba(
      GTK_COLOR_DIALOG_BUTTON(editor->color_button));
  char *hex = g_strdup_printf("#%02x%02x%02x", (unsigned)(rgba->red * 255),
                             (unsigned)(rgba->green * 255),
                             (unsigned)(rgba->blue * 255));
  editor->current = f_stroke_new(
      "pen", hex,
      gtk_spin_button_get_value(GTK_SPIN_BUTTON(editor->width_spin)));
  g_free(hex);
  append_point(editor, start_x, start_y);
}

static void drag_update(GtkGestureDrag *gesture, double offset_x,
                        double offset_y, DrawingEditor *editor) {
  double start_x = 0;
  double start_y = 0;
  gtk_gesture_drag_get_start_point(GTK_GESTURE_DRAG(gesture), &start_x,
                                 &start_y);
  double x = start_x + offset_x;
  double y = start_y + offset_y;
  bool eraser = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(
      editor->eraser_toggle));
  if (eraser) {
    double world_x = (x - editor->offset_x) / editor->scale;
    double world_y = (y - editor->offset_y) / editor->scale;
    erase_at(editor, world_x, world_y,
             gtk_spin_button_get_value(GTK_SPIN_BUTTON(editor->width_spin)) * 2);
  } else if (editor->current != NULL) {
    append_point(editor, x, y);
  }
  gtk_widget_queue_draw(editor->area);
}

static void drag_end(GtkGestureDrag *gesture, double offset_x, double offset_y,
                     DrawingEditor *editor) {
  if (editor->current != NULL) {
    FDrawingContent *drawing = &editor->block->content.drawing;
    if (editor->current->points->len > 0) {
      g_ptr_array_add(drawing->strokes, editor->current);
      editor->current = NULL;
    } else {
      f_stroke_free(editor->current);
      editor->current = NULL;
    }
  }
  gtk_widget_queue_draw(editor->area);
}

static void undo_clicked(GtkButton *button, DrawingEditor *editor) {
  FDrawingContent *drawing = &editor->block->content.drawing;
  if (drawing->strokes->len > editor->strokes_at_open) {
    g_ptr_array_remove_index(drawing->strokes, drawing->strokes->len - 1);
    gtk_widget_queue_draw(editor->area);
  }
}

static void clear_clicked(GtkButton *button, DrawingEditor *editor) {
  FDrawingContent *drawing = &editor->block->content.drawing;
  g_ptr_array_set_size(drawing->strokes, editor->strokes_at_open);
  gtk_widget_queue_draw(editor->area);
}

static void close_clicked(GtkButton *button, DrawingEditor *editor) {
  gtk_window_destroy(GTK_WINDOW(editor->window));
}

static void editor_free(DrawingEditor *editor) {
  if (editor->current != NULL) {
    f_stroke_free(editor->current);
  }
  g_free(editor);
}

void f_drawing_editor_open(GtkWindow *parent, FCanvas *canvas, FBlock *block) {
  if (block == NULL || block->kind != F_BLOCK_DRAWING) {
    return;
  }
  DrawingEditor *editor = g_new0(DrawingEditor, 1);
  editor->canvas = canvas;
  editor->block = block;
  editor->strokes_at_open = block->content.drawing.strokes->len;
  f_canvas_push_undo(canvas);

  editor->window = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(editor->window), "Dibujo");
  gtk_window_set_modal(GTK_WINDOW(editor->window), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(editor->window), parent);
  gtk_window_set_default_size(GTK_WINDOW(editor->window), 900, 620);
  g_object_set_data_full(G_OBJECT(editor->window), "drawing-editor", editor,
                         (GDestroyNotify)editor_free);

  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child(GTK_WINDOW(editor->window), box);

  GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_margin_start(toolbar, 8);
  gtk_widget_set_margin_end(toolbar, 8);
  gtk_widget_set_margin_top(toolbar, 6);
  gtk_widget_set_margin_bottom(toolbar, 6);

  GdkRGBA black = {0.1, 0.1, 0.1, 1.0};
  editor->color_button = gtk_color_dialog_button_new(
      gtk_color_dialog_new());
  gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(editor->color_button),
                                  &black);
  gtk_box_append(GTK_BOX(toolbar), editor->color_button);

  editor->width_spin = gtk_spin_button_new_with_range(1.0, 40.0, 0.5);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(editor->width_spin), 2.5);
  gtk_box_append(GTK_BOX(toolbar), editor->width_spin);

  editor->eraser_toggle = gtk_toggle_button_new_with_label("Borrador");
  gtk_box_append(GTK_BOX(toolbar), editor->eraser_toggle);

  GtkWidget *undo = gtk_button_new_with_label("Deshacer");
  g_signal_connect(undo, "clicked", G_CALLBACK(undo_clicked), editor);
  gtk_box_append(GTK_BOX(toolbar), undo);
  GtkWidget *clear = gtk_button_new_with_label("Limpiar");
  g_signal_connect(clear, "clicked", G_CALLBACK(clear_clicked), editor);
  gtk_box_append(GTK_BOX(toolbar), clear);

  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(toolbar), spacer);

  GtkWidget *close = gtk_button_new_with_label("Cerrar");
  g_signal_connect(close, "clicked", G_CALLBACK(close_clicked), editor);
  gtk_box_append(GTK_BOX(toolbar), close);
  gtk_box_append(GTK_BOX(box), toolbar);

  editor->area = gtk_drawing_area_new();
  gtk_widget_set_vexpand(editor->area, TRUE);
  gtk_widget_set_hexpand(editor->area, TRUE);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(editor->area), draw_area,
                                editor, NULL);
  gtk_box_append(GTK_BOX(box), editor->area);

  GtkGesture *drag = gtk_gesture_drag_new();
  g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), editor);
  g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), editor);
  g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), editor);
  gtk_widget_add_controller(editor->area, GTK_EVENT_CONTROLLER(drag));

  g_signal_connect_swapped(editor->window, "destroy",
                           G_CALLBACK(f_canvas_note_modified), canvas);
  gtk_window_present(GTK_WINDOW(editor->window));
}
