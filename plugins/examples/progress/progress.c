#include <stdio.h>
#include <string.h>

#include <json-c/json.h>

#include "folio/plugin.h"

static void read_state(const char *state_json, double *value, char **label) {
  *value = 0.0;
  *label = strdup("Avance");
  json_object *state = json_tokener_parse(state_json == NULL ? "{}" : state_json);
  if (state == NULL) {
    return;
  }
  json_object *item = NULL;
  if (json_object_object_get_ex(state, "value", &item) && item != NULL) {
    *value = json_object_get_double(item);
  }
  if (json_object_object_get_ex(state, "label", &item) && item != NULL) {
    free(*label);
    *label = strdup(json_object_get_string(item));
  }
  json_object_put(state);
}

static bool progress_render(const FolioPluginBlock *block, cairo_t *cr,
                            double width, double height, char **error) {
  (void)error;
  double value = 0;
  char *label = NULL;
  read_state(block->state_json, &value, &label);
  if (value < 0.0) {
    value = 0.0;
  }
  if (value > 1.0) {
    value = 1.0;
  }
  cairo_set_source_rgb(cr, 0.98, 0.98, 0.97);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, 0.13, 0.13, 0.13);
  cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 13);
  cairo_move_to(cr, 14, 24);
  cairo_show_text(cr, label);
  char percent[16];
  snprintf(percent, sizeof percent, "%d %%", (int)(value * 100));
  cairo_set_font_size(cr, 11);
  cairo_set_source_rgb(cr, 0.45, 0.45, 0.45);
  cairo_move_to(cr, width - 52, 24);
  cairo_show_text(cr, percent);
  double bar_y = height / 2;
  double bar_w = width - 28;
  cairo_set_source_rgb(cr, 0.88, 0.88, 0.86);
  cairo_rectangle(cr, 14, bar_y, bar_w, 14);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 0.21, 0.52, 0.89);
  cairo_rectangle(cr, 14, bar_y, bar_w * value, 14);
  cairo_fill(cr);
  cairo_set_font_size(cr, 10);
  cairo_set_source_rgb(cr, 0.45, 0.45, 0.45);
  cairo_move_to(cr, 14, height - 12);
  cairo_show_text(cr, "Progreso · doble clic para avanzar");
  free(label);
  return true;
}

static char *progress_event(const FolioPluginBlock *block, const char *event_json,
                            char **error) {
  (void)error;
  json_object *event = json_tokener_parse(event_json == NULL ? "{}" : event_json);
  const char *type = "";
  if (event != NULL) {
    json_object *item = NULL;
    if (json_object_object_get_ex(event, "type", &item) && item != NULL) {
      type = json_object_get_string(item);
    }
  }
  char *result = NULL;
  if (strcmp(type, "activate") == 0) {
    double value = 0;
    char *label = NULL;
    read_state(block->state_json, &value, &label);
    value += 0.1;
    if (value > 1.0) {
      value = 0.0;
    }
    json_object *state = json_object_new_object();
    json_object_object_add(state, "value", json_object_new_double(value));
    json_object_object_add(state, "label", json_object_new_string(label));
    result = strdup(json_object_to_json_string_ext(state, JSON_C_TO_STRING_PLAIN));
    json_object_put(state);
    free(label);
  }
  if (event != NULL) {
    json_object_put(event);
  }
  return result;
}

static FolioPluginDescriptor descriptor = {
    FOLIO_PLUGIN_ABI_VERSION, "org.folio.progress", "Progreso", "1.0.0",
    "Barra de progreso de ejemplo", "Folio"};

static FolioPluginBlockType progress_block = {
    FOLIO_PLUGIN_ABI_VERSION, "progress", "Progreso", 100.0, progress_render,
    progress_event};

FolioPluginDescriptor *folio_plugin_descriptor(void) {
  return &descriptor;
}

size_t folio_plugin_block_count(void) {
  return 1;
}

FolioPluginBlockType *folio_plugin_block_at(size_t index) {
  return index == 0 ? &progress_block : NULL;
}
