#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/model.h"
#include "layout/layout.h"
#include "render/theme.h"
#include "ui/canvas.h"

/* Frame-pipeline bench: real window + real canvas in Xvfb, driven
 * programmatically (pan/zoom steps with main-loop pumping so each step
 * produces a drawn frame). Frame durations land in $FOLIO_FRAME_LOG via
 * the canvas instrumentation; this program reports wall time per step.
 * Usage: frame_bench <blocks> <steps>   (run under Xvfb) */

static void pump_until_frame(GtkWidget *window, guint *pump_counter) {
  /* Iterate the main loop a bounded number of times; GTK coalesces draws
   * to frame-clock ticks, a few iterations are enough per step. */
  for (int i = 0; i < 12; i++) {
    while (g_main_context_pending(NULL)) {
      g_main_context_iteration(NULL, FALSE);
    }
    if (gtk_widget_get_mapped(window)) {
      /* Give the frame clock a tick to fire the draw func. */
      struct timespec ts = {0, 4 * 1000 * 1000};
      nanosleep(&ts, NULL);
      while (g_main_context_pending(NULL)) {
        g_main_context_iteration(NULL, FALSE);
      }
    }
    (*pump_counter)++;
  }
}

int main(int argc, char **argv) {
  if (argc < 3) {
    g_printerr("uso: frame_bench <bloques> <pasos>\n");
    return 2;
  }
  guint count = (guint)atoi(argv[1]);
  guint steps = (guint)atoi(argv[2]);
  gtk_init();

  FNote *note = f_note_new("Bench");
  for (guint i = 0; i < count; i++) {
    char *text = g_strdup_printf(
        "Bloque de rendimiento %u con texto suficiente para medir layout y "
        "pintado en el lienzo de Folio.",
        i);
    FBlock *block = f_block_text(text);
    g_free(text);
    if (i % 10 == 0) {
      f_placement_clear(&block->placement);
      block->placement =
          f_placement_free(800.0 + (double)(i % 97) * 10.0, (double)i * 30.0,
                           220.0, 90.0);
    }
    g_ptr_array_add(note->blocks, block);
  }

  GtkWidget *window = gtk_window_new();
  gtk_window_set_default_size(GTK_WINDOW(window), 1280, 820);
  FCanvas *canvas = f_canvas_new();
  f_canvas_set_theme(canvas, f_theme_for(false));
  f_canvas_set_note(canvas, note);
  gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(canvas));
  gtk_widget_set_vexpand(GTK_WIDGET(canvas), TRUE);
  gtk_widget_set_hexpand(GTK_WIDGET(canvas), TRUE);
  gtk_window_present(GTK_WINDOW(window));

  guint pumps = 0;
  pump_until_frame(window, &pumps); /* first frame + initial layout */

  gint64 start = g_get_monotonic_time();
  for (guint s = 0; s < steps; s++) {
    /* Pan across the note, then zoom steps, like a user scrolling fast. */
    double zoom = 1.0;
    double ox = (double)(s * 137 % 4000);
    double oy = (double)(s * 89 % 3000);
    if (s >= steps / 2) {
      zoom = 0.6 + 0.05 * (double)((s - steps / 2) % 12);
    }
    f_canvas_restore_view(canvas, zoom, ox, oy);
    f_canvas_queue_draw(canvas);
    pump_until_frame(window, &pumps);
  }
  gint64 elapsed = g_get_monotonic_time() - start;
  g_print("blocks=%u steps=%u elapsed_ms=%lld pumps=%u\n", count, steps,
          (long long)(elapsed / 1000), pumps);
  return 0;
}
