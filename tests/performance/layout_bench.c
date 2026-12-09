#include <glib.h>
#include <stdio.h>

#include "core/model.h"
#include "layout/layout.h"

static double measure(const FBlock *block, double width, gpointer user_data) {
  switch (block->kind) {
    case F_BLOCK_TEXT:
      return 20.0 * (double)block->content.text.paragraphs->len + width / 100.0;
    case F_BLOCK_TABLE:
      return 24.0 * (double)block->content.table.rows;
    case F_BLOCK_DRAWING:
      return 300.0;
    default:
      return 180.0;
  }
}

static FNote *note_with_blocks(guint count) {
  FNote *note = f_note_new("");
  for (guint i = 0; i < count; i++) {
    char *text = g_strdup_printf("bloque %u con algo de texto", i);
    FBlock *block = f_block_text(text);
    g_free(text);
    if (i % 10 == 0) {
      f_placement_clear(&block->placement);
      block->placement =
          f_placement_free(800.0 + (double)i, (double)i * 10.0, 220.0, 90.0);
    }
    g_ptr_array_add(note->blocks, block);
  }
  return note;
}

static void run(const guint count) {
  FNote *note = note_with_blocks(count);
  const int iterations = 50;
  gint64 start = g_get_monotonic_time();
  for (int i = 0; i < iterations; i++) {
    FLayout *layout = f_layout_note(note, measure, NULL);
    FViewport viewport = f_viewport_new(f_size(1200, 800));
    GPtrArray *visible = f_layout_visible(layout, &viewport, 1.0);
    g_ptr_array_unref(visible);
    f_layout_free(layout);
  }
  gint64 end = g_get_monotonic_time();
  printf("bloques=%-5u iteraciones=%-3d media=%.3f ms\n", count, iterations,
         (double)(end - start) / 1000.0 / iterations);
  f_note_free(note);
}

int main(void) {
  run(100);
  run(500);
  run(1000);
  run(5000);
  return 0;
}
