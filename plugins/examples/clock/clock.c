#include <stdio.h>
#include <time.h>

#include "folio/plugin.h"

#define PLUGIN_MIN(a, b) ((a) < (b) ? (a) : (b))

static bool clock_render(const FolioPluginBlock *block, cairo_t *cr,
                         double width, double height, char **error) {
  (void)block;
  (void)error;
  cairo_set_source_rgb(cr, 0.98, 0.98, 0.97);
  cairo_paint(cr);
  time_t now = time(NULL);
  struct tm local;
  localtime_r(&now, &local);
  char text[32];
  strftime(text, sizeof text, "%H:%M:%S", &local);
  cairo_set_source_rgb(cr, 0.13, 0.13, 0.13);
  cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, PLUGIN_MIN(height * 0.4, 40.0));
  cairo_move_to(cr, 16, height * 0.55);
  cairo_show_text(cr, text);
  cairo_set_font_size(cr, 11);
  cairo_set_source_rgb(cr, 0.45, 0.45, 0.45);
  cairo_move_to(cr, 16, height - 14);
  cairo_show_text(cr, "Reloj · hora local");
  (void)width;
  return true;
}

static FolioPluginDescriptor descriptor = {
    FOLIO_PLUGIN_ABI_VERSION, "org.folio.clock", "Reloj", "1.0.0",
    "Reloj de ejemplo sin eventos", "Folio"};

static FolioPluginBlockType clock_block = {
    FOLIO_PLUGIN_ABI_VERSION, "clock", "Reloj", 100.0, clock_render, NULL};

FolioPluginDescriptor *folio_plugin_descriptor(void) {
  return &descriptor;
}

size_t folio_plugin_block_count(void) {
  return 1;
}

FolioPluginBlockType *folio_plugin_block_at(size_t index) {
  return index == 0 ? &clock_block : NULL;
}
