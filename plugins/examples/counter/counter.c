#include <stdio.h>
#include <string.h>

#include <json-c/json.h>

#include "folio/plugin.h"

#define PLUGIN_MIN(a, b) ((a) < (b) ? (a) : (b))

static int64_t read_count(const char *state_json) {
  int64_t count = 0;
  json_object *state = json_tokener_parse(state_json == NULL ? "{}" : state_json);
  if (state != NULL) {
    json_object *value = NULL;
    if (json_object_object_get_ex(state, "count", &value) && value != NULL) {
      count = json_object_get_int64(value);
    }
    json_object_put(state);
  }
  return count;
}

static bool counter_render(const FolioPluginBlock *block, cairo_t *cr,
                           double width, double height, char **error) {
  (void)error;
  int64_t count = read_count(block->state_json);
  /* ABI 2 theme when available; fixed light palette otherwise (ABI 1). */
  const float bg_fallback[3] = {0.98f, 0.98f, 0.97f};
  const float fg_fallback[3] = {0.13f, 0.13f, 0.13f};
  const float sub_fallback[3] = {0.45f, 0.45f, 0.45f};
  const float accent_fallback[3] = {0.21f, 0.52f, 0.89f};
  const FolioPluginTheme *theme =
      block->abi_version >= 2 ? block->theme : NULL;
  const float *bg = theme != NULL ? theme->paper : bg_fallback;
  const float *fg = theme != NULL ? theme->text : fg_fallback;
  const float *sub =
      theme != NULL ? theme->text_secondary : sub_fallback;
  const float *accent = theme != NULL ? theme->accent : accent_fallback;
  cairo_set_source_rgb(cr, bg[0], bg[1], bg[2]);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, fg[0], fg[1], fg[2]);
  cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, PLUGIN_MIN(height * 0.45, 44.0));
  char text[64];
  snprintf(text, sizeof text, "%lld", (long long)count);
  cairo_move_to(cr, 16, height * 0.55);
  cairo_show_text(cr, text);
  cairo_set_font_size(cr, 12);
  cairo_set_source_rgb(cr, sub[0], sub[1], sub[2]);
  cairo_move_to(cr, 16, height - 16);
  cairo_show_text(cr, "Contador · doble clic para sumar");
  cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
  cairo_set_line_width(cr, 2);
  cairo_rectangle(cr, width - 44, height / 2 - 14, 28, 28);
  cairo_stroke(cr);
  cairo_move_to(cr, width - 30, height / 2 - 8);
  cairo_line_to(cr, width - 30, height / 2 + 8);
  cairo_move_to(cr, width - 38, height / 2);
  cairo_line_to(cr, width - 22, height / 2);
  cairo_stroke(cr);
  return true;
}

static char *counter_event(const FolioPluginBlock *block, const char *event_json,
                           char **error) {
  (void)error;
  json_object *event = json_tokener_parse(event_json == NULL ? "{}" : event_json);
  const char *type = "";
  if (event != NULL) {
    json_object *value = NULL;
    if (json_object_object_get_ex(event, "type", &value) && value != NULL) {
      type = json_object_get_string(value);
    }
  }
  char *result = NULL;
  if (strcmp(type, "activate") == 0) {
    int64_t count = read_count(block->state_json) + 1;
    json_object *state = json_object_new_object();
    json_object_object_add(state, "count", json_object_new_int64(count));
    result = strdup(json_object_to_json_string_ext(state, JSON_C_TO_STRING_PLAIN));
    json_object_put(state);
  }
  if (event != NULL) {
    json_object_put(event);
  }
  return result;
}

static FolioPluginDescriptor descriptor = {
    FOLIO_PLUGIN_ABI_VERSION, "org.folio.counter", "Contador", "1.0.0",
    "Contador interactivo de ejemplo", "Folio"};

static FolioPluginBlockType counter_block = {
    FOLIO_PLUGIN_ABI_VERSION, "counter", "Contador", 120.0, counter_render,
    counter_event};

FolioPluginDescriptor *folio_plugin_descriptor(void) {
  return &descriptor;
}

size_t folio_plugin_block_count(void) {
  return 1;
}

FolioPluginBlockType *folio_plugin_block_at(size_t index) {
  return index == 0 ? &counter_block : NULL;
}
