#include <glib.h>
#include <stdio.h>
#include <string.h>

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

static long resident_kb(void) {
  char *contents = NULL;
  if (!g_file_get_contents("/proc/self/status", &contents, NULL, NULL)) {
    return -1;
  }
  long kb = -1;
  char *line = strstr(contents, "VmRSS:");
  if (line != NULL) {
    sscanf(line, "VmRSS: %ld", &kb);
  }
  g_free(contents);
  return kb;
}

static void run(const guint count) {
  FNote *note = note_with_blocks(count);
  const int iterations = 50;
  gint64 start = g_get_monotonic_time();
  guint hits = 0;
  for (int i = 0; i < iterations; i++) {
    FLayout *layout = f_layout_note(note, measure, NULL);
    FViewport viewport = f_viewport_new(f_size(1200, 800));
    viewport.offset = f_point((double)(i % 10) * 40.0, (double)(i % 7) * 30.0);
    viewport.scale = 0.5 + (double)(i % 5) * 0.25;
    GPtrArray *visible = f_layout_visible(layout, &viewport, 1.0);
    for (guint v = 0; v < visible->len; v++) {
      FBlockBox *box = g_ptr_array_index(visible, v);
      FPoint world = f_point(box->rect.x + box->rect.w / 2,
                             box->rect.y + box->rect.h / 2);
      if (f_layout_hit_test(layout, world) != NULL) {
        hits++;
      }
    }
    g_ptr_array_unref(visible);
    f_layout_free(layout);
  }
  gint64 end = g_get_monotonic_time();
  printf("bloques=%-6u iteraciones=%-3d media=%8.3f ms  rss=%ld KB  hits=%u\n",
         count, iterations, (double)(end - start) / 1000.0 / iterations,
         resident_kb(), hits);
  f_note_free(note);
}

int main(void) {
  run(100);
  run(1000);
  run(5000);
  run(10000);
  return 0;
}
