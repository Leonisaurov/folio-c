#include <glib.h>
#include <string.h>

#include "core/model.h"
#include "core/id.h"

static void test_note_defaults(void) {
  FNote *note = f_note_new("Hola");
  g_assert_cmpuint(note->schema, ==, 1);
  g_assert_true(f_id_is_valid(note->id));
  g_assert_cmpstr(note->title, ==, "Hola");
  g_assert_cmpstr(note->created_at, ==, note->updated_at);
  g_assert_cmpstr(note->layout.mode, ==, "flow");
  g_assert_cmpfloat(note->layout.flow_width, ==, 720.0);
  g_assert_false(note->layout.show_grid);
  f_note_free(note);
}

static void test_roundtrip_with_marks_and_placement(void) {
  FNote *note = f_note_new("Jardín");
  FBlock *block = f_block_text("Primero");
  FParagraph *paragraph = g_ptr_array_index(block->content.text.paragraphs, 0);
  const char *marks[] = {"bold", "italic", NULL};
  g_ptr_array_add(paragraph->spans, f_span_marked("observar", marks));
  f_placement_clear(&block->placement);
  block->placement = f_placement_free(780.0, 40.0, 360.0, 240.0);
  block->placement.z = 10;
  g_ptr_array_add(note->blocks, block);

  char *json = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(json, "\"observar\""));
  g_assert_nonnull(strstr(json, "\"kind\": \"free\""));

  GError *error = NULL;
  FNote *parsed = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(parsed);
  g_assert_cmpuint(parsed->blocks->len, ==, 1);
  FBlock *first = g_ptr_array_index(parsed->blocks, 0);
  g_assert_true(f_placement_is_free(&first->placement));
  g_assert_cmpfloat(first->placement.x, ==, 780.0);
  g_assert_cmpint(first->placement.z, ==, 10);
  FParagraph *parsed_paragraph =
      g_ptr_array_index(first->content.text.paragraphs, 0);
  g_assert_cmpuint(parsed_paragraph->spans->len, ==, 2);
  FSpan *second = g_ptr_array_index(parsed_paragraph->spans, 1);
  g_assert_cmpstr(second->text, ==, "observar");
  g_assert_cmpuint(second->marks->len, ==, 2);

  g_free(json);
  f_note_free(parsed);
  f_note_free(note);
}

static void test_unknown_fields_survive(void) {
  const char *json =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"title\":\"T\",\"created_at\":\"2026-10-29T09:10:00Z\","
      "\"updated_at\":\"2026-10-29T09:42:11Z\",\"futuro\":{\"a\":1},"
      "\"blocks\":[{\"id\":\"b1\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"paragraphs\":[]},\"extra_block\":true}]}";
  GError *error = NULL;
  FNote *note = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  char *out = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(out, "futuro"));
  g_assert_nonnull(strstr(out, "extra_block"));
  g_free(out);
  f_note_free(note);
}

static void test_unknown_block_is_preserved(void) {
  const char *json =
      "{\"id\":\"b1\",\"type\":\"callout\",\"placement\":{\"kind\":\"free\","
      "\"x\":1.0,\"y\":2.0,\"w\":3.0,\"h\":4.0},\"content\":{\"text\":\"futuro\","
      "\"color\":\"red\"}}";
  json_object *root = json_tokener_parse(json);
  g_assert_nonnull(root);
  /* Wrap in a note so the public parser is exercised. */
  json_object *note_json = json_object_new_object();
  json_object_object_add(note_json, "schema", json_object_new_int(1));
  json_object_object_add(note_json, "id",
                         json_object_new_string("01J9Z6Q3K8V5N2M1P0R7T4W6X9"));
  json_object_object_add(note_json, "title", json_object_new_string("T"));
  json_object_object_add(note_json, "created_at",
                         json_object_new_string("2026-10-29T09:10:00Z"));
  json_object_object_add(note_json, "updated_at",
                         json_object_new_string("2026-10-29T09:10:00Z"));
  json_object *blocks = json_object_new_array();
  json_object_array_add(blocks, root);
  json_object_object_add(note_json, "blocks", blocks);
  const char *bytes = json_object_to_json_string(note_json);
  GError *error = NULL;
  FNote *note = f_note_parse(bytes, -1, &error);
  g_assert_no_error(error);
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  g_assert_true(block->kind == F_BLOCK_RAW);
  g_assert_true(f_block_is_preserved_unknown(block));
  char *out = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(out, "\"color\": \"red\""));
  g_free(out);
  f_note_free(note);
  json_object_put(note_json);
}

static void test_display_title_from_first_line(void) {
  FNote *note = f_note_new("");
  g_ptr_array_add(note->blocks, f_block_text("\n  Primera línea\nSegunda"));
  char *title = f_note_display_title(note);
  g_assert_cmpstr(title, ==, "Primera línea");
  g_free(title);
  f_note_free(note);
}

static void test_recompose_orders_visually(void) {
  FNote *note = f_note_new("");
  FBlock *a = f_block_text("a");
  f_placement_clear(&a->placement);
  a->placement = f_placement_free(10.0, 200.0, 100.0, 20.0);
  FBlock *b = f_block_text("b");
  f_placement_clear(&b->placement);
  b->placement = f_placement_free(10.0, 10.0, 100.0, 20.0);
  FBlock *c = f_block_text("c");
  g_ptr_array_add(note->blocks, a);
  g_ptr_array_add(note->blocks, b);
  g_ptr_array_add(note->blocks, c);
  f_note_recompose(note);
  FBlock *first = g_ptr_array_index(note->blocks, 0);
  char *text = f_block_plain_text(first);
  g_assert_cmpstr(text, ==, "b");
  g_free(text);
  for (guint i = 0; i < note->blocks->len; i++) {
    FBlock *block = g_ptr_array_index(note->blocks, i);
    g_assert_false(f_placement_is_free(&block->placement));
  }
  f_note_free(note);
}

static void test_table_roundtrip(void) {
  FNote *note = f_note_new("Tabla");
  FBlock *block = f_block_new("table");
  f_table_free(&block->content.table);
  FTableContent *fresh = f_table_new(2, 2);
  block->content.table = *fresh;
  g_free(fresh);
  f_table_set_cell(&block->content.table, 0, 0, "Nombre");
  f_table_set_cell(&block->content.table, 1, 1, "Valor");
  g_ptr_array_add(note->blocks, block);
  char *json = f_note_to_pretty_json(note);
  GError *error = NULL;
  FNote *parsed = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  FBlock *parsed_block = g_ptr_array_index(parsed->blocks, 0);
  char *text = f_table_plain_text(&parsed_block->content.table);
  g_assert_nonnull(strstr(text, "Nombre"));
  g_assert_nonnull(strstr(text, "Valor"));
  g_free(text);
  g_free(json);
  f_note_free(parsed);
  f_note_free(note);
}

static void test_word_count_and_assets(void) {
  FNote *note = f_note_new("x");
  FBlock *text = f_block_text("uno dos   tres\ncuatro");
  g_ptr_array_add(note->blocks, text);
  FBlock *image = f_block_new("image");
  g_free(image->content.image.asset);
  image->content.image.asset = g_strdup("abc123");
  g_ptr_array_add(note->blocks, image);
  g_assert_cmpuint(f_note_word_count(note), ==, 4);
  GPtrArray *assets = f_note_referenced_assets(note);
  g_assert_cmpuint(assets->len, ==, 1);
  g_assert_cmpstr(g_ptr_array_index(assets, 0), ==, "abc123");
  g_ptr_array_unref(assets);
  f_note_free(note);
}

static void test_groups_roundtrip_and_prune(void) {
  FNote *note = f_note_new("grupos");
  FBlock *a = f_block_text("a");
  FBlock *b = f_block_text("b");
  FBlock *c = f_block_text("c");
  g_ptr_array_add(note->blocks, a);
  g_ptr_array_add(note->blocks, b);
  g_ptr_array_add(note->blocks, c);

  /* One block, duplicates and unknown ids cannot form a group. */
  GPtrArray *one = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(one, g_strdup(a->id));
  g_ptr_array_add(one, g_strdup(a->id));
  g_ptr_array_add(one, g_strdup("no-existe"));
  g_assert_null(f_note_create_group(note, one));
  g_ptr_array_unref(one);

  GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(ids, g_strdup(a->id));
  g_ptr_array_add(ids, g_strdup(c->id));
  char *gid = f_note_create_group(note, ids);
  g_ptr_array_unref(ids);
  g_assert_nonnull(gid);
  g_assert_cmpuint(note->groups->len, ==, 1);
  FGroup *group = f_note_group_for_block(note, a->id);
  g_assert_nonnull(group);
  g_assert_cmpstr(group->id, ==, gid);
  g_assert_null(f_note_group_for_block(note, b->id));

  /* JSON round-trip keeps the first-class "groups" field. */
  char *json = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(json, "\"groups\""));
  FNote *parsed = f_note_parse(json, -1, NULL);
  g_free(json);
  g_assert_nonnull(parsed);
  g_assert_cmpuint(parsed->groups->len, ==, 1);
  g_assert_nonnull(f_note_group_for_block(parsed, c->id));
  f_note_free(parsed);

  /* Deleting a member leaves a singleton: serialization prunes it, and
   * explicit pruning removes the group, never silently keeping orphans. */
  g_ptr_array_remove_index(note->blocks, 2); /* c */
  char *json2 = f_note_to_pretty_json(note);
  g_assert_null(strstr(json2, "\"groups\""));
  g_free(json2);
  f_note_prune_groups(note);
  g_assert_cmpuint(note->groups->len, ==, 0);

  /* Member leaves a previous group when a new group takes it. */
  FBlock *d = f_block_text("d");
  g_ptr_array_add(note->blocks, d);
  /* a is currently ungrouped (pruned above); group a+b, then b+d. */
  GPtrArray *ab = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(ab, g_strdup(a->id));
  g_ptr_array_add(ab, g_strdup(b->id));
  char *g1 = f_note_create_group(note, ab);
  g_ptr_array_unref(ab);
  g_assert_nonnull(g1);
  GPtrArray *bd = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(bd, g_strdup(b->id));
  g_ptr_array_add(bd, g_strdup(d->id));
  char *g2 = f_note_create_group(note, bd);
  g_ptr_array_unref(bd);
  g_assert_nonnull(g2);
  g_assert_cmpuint(note->groups->len, ==, 1); /* a singleton pruned away */
  g_assert_nonnull(f_note_group_for_block(note, d->id));
  g_assert_null(f_note_group_for_block(note, a->id));

  g_assert_true(f_note_remove_group(note, g2));
  g_assert_cmpuint(note->groups->len, ==, 0);
  g_assert_false(f_note_remove_group(note, g2));
  g_free(gid);
  g_free(g1);
  g_free(g2);
  f_note_free(note);
}

static void test_groups_hostile_json(void) {
  /* Duplicate memberships and duplicate group ids in stored JSON:
   * first group wins (matching the serializer), later duplicates drop. */
  GError *error = NULL;
  FNote *note = f_note_new("hostil");
  FBlock *b1 = f_block_text("1");
  FBlock *b2 = f_block_text("2");
  FBlock *b3 = f_block_text("3");
  FBlock *b4 = f_block_text("4");
  g_ptr_array_add(note->blocks, b1);
  g_ptr_array_add(note->blocks, b2);
  g_ptr_array_add(note->blocks, b3);
  g_ptr_array_add(note->blocks, b4);
  char *json = f_note_to_pretty_json(note);
  /* Hand-craft hostile groups into a copy before parsing it back. */
  g_free(json);
  {
    GString *hostile = g_string_new(NULL);
    g_string_append_printf(hostile,
                           "{\"schema\":1,\"id\":\"%s\",\"title\":\"h\","
                           "\"created_at\":\"2026-01-01T00:00:00+01:00\","
                           "\"updated_at\":\"2026-01-01T00:00:00+01:00\","
                           "\"layout\":{\"mode\":\"flow\",\"flow_width\":720,"
                           "\"background\":\"paper\",\"show_grid\":false},"
                           "\"blocks\":[",
                           note->id);
    FBlock *all[] = {b1, b2, b3, b4};
    for (guint i = 0; i < 4; i++) {
      if (i > 0) {
        g_string_append(hostile, ",");
      }
      char *block_txt = g_strdup_printf(
          "{\"id\":\"%s\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
          "\"content\":{\"paragraphs\":[{\"style\":\"body\",\"align\":\"left\","
          "\"indent\":0,\"checked\":null,\"lang\":null,\"spans\":[{\"text\":\"x\","
          "\"marks\":[]}]}]}}",
          all[i]->id);
      g_string_append(hostile, block_txt);
      g_free(block_txt);
    }
    g_string_append_printf(hostile,
                           "],\"groups\":["
                           "{\"id\":\"g1\",\"block_ids\":[\"%s\",\"%s\",\"%s\"]},"
                           "{\"id\":\"g2\",\"block_ids\":[\"%s\",\"%s\"]},"
                           "{\"id\":\"g1\",\"block_ids\":[\"%s\",\"%s\"]},"
                           "{\"id\":\"g3\",\"block_ids\":[\"%s\",\"fantasma\"]}]}",
                           b1->id, b2->id, b1->id, b1->id, b3->id, b3->id,
                           b4->id, b3->id);
    FNote *parsed = f_note_parse(hostile->str, -1, &error);
    g_assert_no_error(error);
    g_assert_nonnull(parsed);
    /* g1 keeps [b1,b2]; g2 loses b1 to g1 and drops to a singleton; the
     * second g1 (duplicate id) is rejected at parse; g3 references a
     * phantom block and drops. Exactly one group survives. */
    g_assert_cmpuint(parsed->groups->len, ==, 1);
    FGroup *group = g_ptr_array_index(parsed->groups, 0);
    g_assert_cmpstr(group->id, ==, "g1");
    g_assert_cmpuint(group->block_ids->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(group->block_ids, 0), ==, b1->id);
    g_assert_cmpstr(g_ptr_array_index(group->block_ids, 1), ==, b2->id);
    /* Serializing the pruned note agrees with the in-memory state. */
    char *out = f_note_to_pretty_json(parsed);
    FNote *again = f_note_parse(out, -1, NULL);
    g_assert_cmpuint(again->groups->len, ==, 1);
    g_free(out);
    f_note_free(again);
    f_note_free(parsed);
    g_string_free(hostile, TRUE);
  }

  /* Serializer also dedupes group ids (first wins) even when duplicates
   * exist only in memory; prune agrees with it. */
  {
    GPtrArray *ab = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(ab, g_strdup(b1->id));
    g_ptr_array_add(ab, g_strdup(b2->id));
    char *id1 = f_note_create_group(note, ab);
    g_ptr_array_unref(ab);
    GPtrArray *cd = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(cd, g_strdup(b3->id));
    g_ptr_array_add(cd, g_strdup(b4->id));
    char *id2 = f_note_create_group(note, cd);
    g_ptr_array_unref(cd);
    g_assert_nonnull(id1);
    g_assert_nonnull(id2);
    g_assert_cmpuint(note->groups->len, ==, 2);
    FGroup *second = g_ptr_array_index(note->groups, 1);
    g_free(second->id);
    second->id = g_strdup(id1); /* force duplicate id */
    f_note_prune_groups(note);
    g_assert_cmpuint(note->groups->len, ==, 1);
    char *out = f_note_to_pretty_json(note);
    FNote *again = f_note_parse(out, -1, NULL);
    g_assert_cmpuint(again->groups->len, ==, 1);
    g_assert_cmpstr(((FGroup *)g_ptr_array_index(again->groups, 0))->id, ==,
                    id1);
    g_free(out);
    f_note_free(again);

    /* Empty group id is invalid everywhere (parser rejects it): prune and
     * the serializer drop it without consuming its members. */
    GPtrArray *cd2 = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(cd2, g_strdup(b3->id));
    g_ptr_array_add(cd2, g_strdup(b4->id));
    char *id3 = f_note_create_group(note, cd2);
    g_ptr_array_unref(cd2);
    g_assert_nonnull(id3);
    FGroup *empty = g_ptr_array_index(note->groups, note->groups->len - 1);
    g_free(empty->id);
    empty->id = g_strdup("");
    f_note_prune_groups(note);
    g_assert_cmpuint(note->groups->len, ==, 1);
    char *out2 = f_note_to_pretty_json(note);
    FNote *again2 = f_note_parse(out2, -1, NULL);
    g_assert_cmpuint(again2->groups->len, ==, 1);
    g_free(out2);
    f_note_free(again2);
    /* Members were not consumed: b3/b4 can be grouped again. */
    GPtrArray *cd3 = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(cd3, g_strdup(b3->id));
    g_ptr_array_add(cd3, g_strdup(b4->id));
    char *id4 = f_note_create_group(note, cd3);
    g_ptr_array_unref(cd3);
    g_assert_nonnull(id4);
    g_assert_cmpuint(note->groups->len, ==, 2);
    g_free(id3);
    g_free(id4);
    g_free(id1);
    g_free(id2);
  }
  f_note_free(note);
}

static void test_regions_and_groups_survive(void) {
  const char *json =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"title\":\"T\",\"created_at\":\"2026-10-29T09:10:00Z\","
      "\"updated_at\":\"2026-10-29T09:42:11Z\","
      "\"blocks\":[{\"id\":\"rb1\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"paragraphs\":[]}},"
      "{\"id\":\"rb2\",\"type\":\"text\",\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"paragraphs\":[]}}],"
      "\"regions\":[{\"id\":\"region-1\",\"block_ids\":[\"rb1\",\"rb2\"],"
      "\"label\":\"zona-1\"}],"
      "\"groups\":[{\"id\":\"group-regions\",\"block_ids\":[\"rb1\",\"rb2\"]}]}";
  GError *error = NULL;
  FNote *note = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(note);
  char *out = f_note_to_pretty_json(note);
  g_assert_nonnull(strstr(out, "\"regions\""));
  g_assert_nonnull(strstr(out, "region-1"));
  g_assert_nonnull(strstr(out, "zona-1"));
  g_assert_nonnull(strstr(out, "\"rb1\""));
  g_assert_nonnull(strstr(out, "\"rb2\""));
  g_assert_nonnull(strstr(out, "\"groups\""));
  g_assert_nonnull(strstr(out, "group-regions"));
  /* Both survive a second round-trip intact as well. */
  FNote *again = f_note_parse(out, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(again);
  char *out2 = f_note_to_pretty_json(again);
  g_assert_nonnull(strstr(out2, "\"regions\""));
  g_assert_nonnull(strstr(out2, "region-1"));
  g_assert_nonnull(strstr(out2, "\"groups\""));
  g_assert_nonnull(strstr(out2, "group-regions"));
  g_free(out2);
  f_note_free(again);
  g_free(out);
  f_note_free(note);
}

static void test_composition_contract_and_region_validation(void) {
  FNote *note = f_note_new("Composition");
  FBlock *text = f_block_text("café");
  FBlock *image = f_block_new("image");
  g_ptr_array_add(note->blocks, text);
  g_ptr_array_add(note->blocks, image);

  image->has_composition = true;
  image->composition.mode = F_COMPOSITION_FLOAT_RIGHT;
  image->composition.position = F_COMPOSITION_RELATIVE;
  image->composition.layer = F_COMPOSITION_ABOVE;
  image->composition.has_anchor = true;
  image->composition.anchor.block_id = g_strdup(text->id);
  image->composition.anchor.paragraph = 0;
  image->composition.anchor.byte_offset = 3; /* UTF-8 start of é */
  image->composition.anchor.after = false;
  image->composition.anchor.extra = json_object_new_object();
  json_object_object_add(image->composition.anchor.extra, "affinity",
                         json_object_new_string("before"));
  image->composition.x = 0.0;
  image->composition.y = 0.0;
  image->composition.width = 240.0;
  image->composition.height = 140.0;
  image->composition.min_width = 80.0;
  image->composition.max_width = 500.0;
  image->composition.exclusion_margin = 12.0;
  image->composition.extra = json_object_new_object();
  json_object_object_add(image->composition.extra, "plugin_hint",
                         json_object_new_string("preserve"));

  FDocumentRegion *region = f_document_region_new(-320.0, -90.0, 640.0);
  region->height = 420.0;
  region->auto_height = false;
  region->margin_left = 8.0;
  region->padding_right = 32.0;
  g_ptr_array_add(region->block_ids, g_strdup(text->id));
  g_ptr_array_add(region->block_ids, g_strdup(image->id));
  json_object_object_add(region->extra, "label",
                         json_object_new_string("principal"));
  g_ptr_array_add(note->regions, region);

  GError *error = NULL;
  g_assert_true(f_note_validate(note, &error));
  g_assert_no_error(error);
  g_assert_true(f_note_region_for_block(note, image->id) == region);

  char *json = f_note_to_pretty_json(note);
  FNote *parsed = f_note_parse(json, -1, &error);
  g_assert_no_error(error);
  g_assert_nonnull(parsed);
  g_assert_true(f_note_validate(parsed, &error));
  g_assert_no_error(error);
  FBlock *parsed_image = g_ptr_array_index(parsed->blocks, 1);
  g_assert_true(parsed_image->has_composition);
  g_assert_cmpint(parsed_image->composition.mode, ==,
                  F_COMPOSITION_FLOAT_RIGHT);
  g_assert_cmpuint(parsed_image->composition.anchor.byte_offset, ==, 3);
  g_assert_cmpfloat(parsed_image->composition.exclusion_margin, ==, 12.0);
  g_assert_nonnull(strstr(json, "plugin_hint"));
  g_assert_nonnull(strstr(json, "affinity"));
  g_assert_nonnull(strstr(json, "principal"));
  g_assert_nonnull(f_note_region_for_block(parsed, parsed_image->id));

  parsed_image->composition.anchor.byte_offset = 4; /* inside é's UTF-8 bytes */
  g_assert_false(f_note_validate(parsed, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);

  g_free(json);
  f_note_free(parsed);
  f_note_free(note);
}

static void test_region_pruning_removes_deleted_blocks(void) {
  FNote *note = f_note_new("Región");
  FBlock *block = f_block_text("contenido");
  char *block_id = g_strdup(block->id);
  g_ptr_array_add(note->blocks, block);
  FDocumentRegion *region = f_document_region_new(0.0, 0.0, 768.0);
  g_ptr_array_add(region->block_ids, g_strdup(block_id));
  g_ptr_array_add(region->block_ids, g_strdup("missing-block"));
  g_ptr_array_add(note->regions, region);

  g_ptr_array_remove_index(note->blocks, 0);
  f_note_prune_regions(note);
  g_assert_cmpuint(region->block_ids->len, ==, 0);
  GError *error = NULL;
  g_assert_true(f_note_validate(note, &error));
  g_assert_no_error(error);

  g_free(block_id);
  f_note_free(note);
}

static void test_malformed_region_is_preserved_and_rejected(void) {
  const char *json =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"regions\":[null]}";
  FNote *note = f_note_parse(json, -1, NULL);
  g_assert_nonnull(note);
  g_assert_cmpuint(note->regions->len, ==, 1);
  GError *error = NULL;
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);

  char *out = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(out);
  json_object *regions = NULL;
  g_assert_true(json_object_object_get_ex(root, "regions", &regions));
  g_assert_cmpuint(json_object_array_length(regions), ==, 1);
  g_assert_null(json_object_array_get_idx(regions, 0));
  json_object_put(root);
  g_free(out);
  f_note_free(note);
}

static void test_oversized_region_array_is_preserved_without_expansion(void) {
  json_object *root = json_object_new_object();
  json_object_object_add(root, "schema", json_object_new_int(1));
  json_object_object_add(
      root, "id", json_object_new_string("01J9Z6Q3K8V5N2M1P0R7T4W6X9"));
  json_object *regions = json_object_new_array();
  for (guint i = 0; i <= F_MAX_REGIONS; i++) {
    json_object *region = json_object_new_object();
    char *id = g_strdup_printf("region-%u", i);
    json_object_object_add(region, "id", json_object_new_string(id));
    g_free(id);
    json_object_array_add(regions, region);
  }
  json_object_object_add(root, "regions", regions);

  const char *input = json_object_to_json_string(root);
  FNote *note = f_note_parse(input, -1, NULL);
  g_assert_nonnull(note);
  g_assert_true(note->has_regions_raw);
  g_assert_cmpuint(note->regions->len, ==, 0);
  GError *error = NULL;
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);

  char *output = f_note_to_pretty_json(note);
  json_object *roundtrip = json_tokener_parse(output);
  json_object *roundtrip_regions = NULL;
  g_assert_true(
      json_object_object_get_ex(roundtrip, "regions", &roundtrip_regions));
  g_assert_cmpuint(json_object_array_length(roundtrip_regions), ==,
                   F_MAX_REGIONS + 1);

  json_object_put(roundtrip);
  g_free(output);
  f_note_free(note);
  json_object_put(root);
}

static void test_composition_anchor_cycles_are_rejected(void) {
  FNote *note = f_note_new("Cycle");
  FBlock *first = f_block_text("a");
  FBlock *second = f_block_text("b");
  g_ptr_array_add(note->blocks, first);
  g_ptr_array_add(note->blocks, second);

  first->has_composition = true;
  first->composition.mode = F_COMPOSITION_FLOW;
  first->composition.has_anchor = true;
  first->composition.anchor.block_id = g_strdup(second->id);
  first->composition.anchor.extra = json_object_new_object();
  second->has_composition = true;
  second->composition.mode = F_COMPOSITION_FLOW;
  second->composition.has_anchor = true;
  second->composition.anchor.block_id = g_strdup(first->id);
  second->composition.anchor.extra = json_object_new_object();

  GError *error = NULL;
  g_assert_false(f_note_validate(note, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_assert_nonnull(strstr(error->message, "Ciclo"));
  g_clear_error(&error);
  f_note_free(note);
}

static void test_invalid_composition_constraints_are_rejected(void) {
  FComposition composition = {0};
  composition.mode = F_COMPOSITION_FLOAT_LEFT;
  composition.position = F_COMPOSITION_RELATIVE;
  composition.layer = F_COMPOSITION_NORMAL;
  composition.min_width = 200.0;
  composition.max_width = 120.0;
  GError *error = NULL;
  g_assert_false(f_composition_validate(&composition, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
}

static void test_unknown_composition_mode_is_preserved(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"image-1\",\"type\":\"image\","
      "\"placement\":{\"kind\":\"flow\"},\"content\":{\"asset\":\"img.png\"},"
      "\"composition\":{\"mode\":\"future-wrap\",\"width\":120}}]}";
  FNote *note = f_note_parse(input, -1, NULL);
  g_assert_nonnull(note);
  FBlock *block = g_ptr_array_index(note->blocks, 0);
  g_assert_false(block->has_composition);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *serialized_block = NULL;
  json_object *composition = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "composition", &composition));
  g_assert_cmpstr(f_json_string(composition, "mode", NULL), ==, "future-wrap");
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_schema_overflow_is_rejected_before_narrowing(void) {
  const char *input =
      "{\"schema\":4294967297,"
      "\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\"}";
  GError *error = NULL;
  FNote *note = f_note_parse(input, -1, &error);
  bool rejected = note == NULL;
  f_note_free(note);
  g_assert_true(rejected);
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
}

static void test_oversized_block_array_is_rejected_without_truncation(void) {
  json_object *root = json_object_new_object();
  json_object_object_add(root, "schema", json_object_new_int(1));
  json_object_object_add(
      root, "id", json_object_new_string("01J9Z6Q3K8V5N2M1P0R7T4W6X9"));
  json_object *blocks = json_object_new_array();
  for (guint i = 0; i <= F_MAX_BLOCKS; i++) {
    json_object *block = json_object_new_object();
    char *id = g_strdup_printf("b-%u", i);
    json_object_object_add(block, "id", json_object_new_string(id));
    json_object_object_add(block, "type", json_object_new_string("unknown"));
    g_free(id);
    json_object_array_add(blocks, block);
  }
  json_object_object_add(root, "blocks", blocks);
  const char *input = json_object_to_json_string(root);
  GError *error = NULL;
  FNote *note = f_note_parse(input, -1, &error);
  bool rejected = note == NULL;
  f_note_free(note);
  g_assert_true(rejected);
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_clear_error(&error);
  json_object_put(root);
}

static FBlock *first_parsed_block(const char *input, FNote **note_out) {
  FNote *note = f_note_parse(input, -1, NULL);
  g_assert_nonnull(note);
  g_assert_cmpuint(note->blocks->len, ==, 1);
  *note_out = note;
  return g_ptr_array_index(note->blocks, 0);
}

static void test_table_dimension_overflow_is_preserved_raw(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"table-1\",\"type\":\"table\","
      "\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"rows\":4294967297,\"cols\":1,\"cells\":[]}}]}";
  FNote *note = NULL;
  FBlock *block = first_parsed_block(input, &note);
  g_assert_true(block->kind == F_BLOCK_RAW);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *content = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  json_object *serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "content", &content));
  g_assert_cmpint(f_json_int64(content, "rows", -1), ==, 4294967297LL);
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_malformed_table_cell_is_preserved_raw(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"table-2\",\"type\":\"table\","
      "\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"rows\":1,\"cols\":1,\"cells\":[null]}}]}";
  FNote *note = NULL;
  FBlock *block = first_parsed_block(input, &note);
  g_assert_true(block->kind == F_BLOCK_RAW);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *content = NULL;
  json_object *cells = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  json_object *serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "content", &content));
  g_assert_true(json_object_object_get_ex(content, "cells", &cells));
  g_assert_null(json_object_array_get_idx(cells, 0));
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_plugin_schema_overflow_is_preserved_raw(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"plugin-1\",\"type\":\"plugin\","
      "\"placement\":{\"kind\":\"flow\"},\"content\":{"
      "\"plugin\":\"org.example.demo\",\"block\":\"demo\","
      "\"schema\":4294967297,\"state\":{\"value\":1}}}]}";
  FNote *note = NULL;
  FBlock *block = first_parsed_block(input, &note);
  g_assert_true(block->kind == F_BLOCK_RAW);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *content = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  json_object *serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "content", &content));
  g_assert_cmpint(f_json_int64(content, "schema", -1), ==, 4294967297LL);
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_malformed_text_content_is_preserved_raw(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"text-raw\",\"type\":\"text\","
      "\"placement\":{\"kind\":\"flow\"},"
      "\"content\":{\"paragraphs\":[null]}}]}";
  FNote *note = NULL;
  FBlock *block = first_parsed_block(input, &note);
  g_assert_true(block->kind == F_BLOCK_RAW);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *content = NULL;
  json_object *paragraphs = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  json_object *serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "content", &content));
  g_assert_true(
      json_object_object_get_ex(content, "paragraphs", &paragraphs));
  g_assert_null(json_object_array_get_idx(paragraphs, 0));
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_plugin_integer_height_roundtrips(void) {
  const char *input =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"blocks\":[{\"id\":\"plugin-2\",\"type\":\"plugin\","
      "\"placement\":{\"kind\":\"flow\"},\"content\":{"
      "\"plugin\":\"org.example.demo\",\"block\":\"demo\","
      "\"schema\":2,\"state\":{},\"height\":240}}]}";
  FNote *note = NULL;
  FBlock *block = first_parsed_block(input, &note);
  g_assert_true(block->kind == F_BLOCK_PLUGIN);
  g_assert_true(block->content.plugin.has_height);
  g_assert_cmpfloat(block->content.plugin.height, ==, 240.0);
  char *output = f_note_to_pretty_json(note);
  json_object *root = json_tokener_parse(output);
  json_object *blocks = NULL;
  json_object *content = NULL;
  g_assert_true(json_object_object_get_ex(root, "blocks", &blocks));
  json_object *serialized_block = json_object_array_get_idx(blocks, 0);
  g_assert_true(
      json_object_object_get_ex(serialized_block, "content", &content));
  g_assert_cmpfloat(f_json_double(content, "height", -1.0), ==, 240.0);
  json_object_put(root);
  g_free(output);
  f_note_free(note);
}

static void test_note_byte_limit_is_checked_before_json_parse(void) {
  const char *prefix =
      "{\"schema\":1,\"id\":\"01J9Z6Q3K8V5N2M1P0R7T4W6X9\","
      "\"extra\":\"";
  const char *suffix = "\"}";
  gsize input_length = F_MAX_NOTE_BYTES + 1u;
  gsize prefix_length = strlen(prefix);
  gsize suffix_length = strlen(suffix);
  g_assert_cmpuint(input_length, >, prefix_length + suffix_length);
  char *input = g_malloc(input_length + 1u);
  memcpy(input, prefix, prefix_length);
  memset(input + prefix_length, 'x', input_length - prefix_length - suffix_length);
  memcpy(input + input_length - suffix_length, suffix, suffix_length);
  input[input_length] = '\0';

  GError *error = NULL;
  FNote *note = f_note_parse(input, (gssize)input_length, &error);
  bool rejected = note == NULL;
  f_note_free(note);
  g_assert_true(rejected);
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
  g_assert_nonnull(strstr(error->message, "límite"));
  g_clear_error(&error);
  g_free(input);
}

static void test_image_without_caption_has_empty_safe_plain_text(void) {
  FNote *note = f_note_new("");
  FBlock *image = f_block_new("image");
  g_free(image->content.image.caption);
  image->content.image.caption = NULL;
  g_ptr_array_add(note->blocks, image);

  char *plain = f_note_plain_text(note);
  g_assert_cmpstr(plain, ==, "");
  g_assert_cmpuint(f_note_word_count(note), ==, 0);
  char *title = f_note_display_title(note);
  g_assert_cmpstr(title, ==, "Nota sin título");

  g_free(plain);
  g_free(title);
  f_note_free(note);
}

static void test_invalid_json_reports_error(void) {
  GError *error = NULL;
  FNote *note = f_note_parse("{ no es json", -1, &error);
  g_assert_null(note);
  g_assert_nonnull(error);
  g_clear_error(&error);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/model/defaults", test_note_defaults);
  g_test_add_func("/model/roundtrip", test_roundtrip_with_marks_and_placement);
  g_test_add_func("/model/unknown-fields", test_unknown_fields_survive);
  g_test_add_func("/model/unknown-block", test_unknown_block_is_preserved);
  g_test_add_func("/model/display-title", test_display_title_from_first_line);
  g_test_add_func("/model/recompose", test_recompose_orders_visually);
  g_test_add_func("/model/table", test_table_roundtrip);
  g_test_add_func("/model/word-count-assets", test_word_count_and_assets);
  g_test_add_func("/model/groups", test_groups_roundtrip_and_prune);
  g_test_add_func("/model/groups-hostile", test_groups_hostile_json);
  g_test_add_func("/model/regions-groups", test_regions_and_groups_survive);
  g_test_add_func("/model/region-prune",
                  test_region_pruning_removes_deleted_blocks);
  g_test_add_func("/model/composition-region-validation",
                  test_composition_contract_and_region_validation);
  g_test_add_func("/model/malformed-region",
                  test_malformed_region_is_preserved_and_rejected);
  g_test_add_func("/model/oversized-regions",
                  test_oversized_region_array_is_preserved_without_expansion);
  g_test_add_func("/model/composition-anchor-cycle",
                  test_composition_anchor_cycles_are_rejected);
  g_test_add_func("/model/composition-constraints",
                  test_invalid_composition_constraints_are_rejected);
  g_test_add_func("/model/unknown-composition",
                  test_unknown_composition_mode_is_preserved);
  g_test_add_func("/model/schema-overflow",
                  test_schema_overflow_is_rejected_before_narrowing);
  g_test_add_func("/model/oversized-blocks",
                  test_oversized_block_array_is_rejected_without_truncation);
  g_test_add_func("/model/table-dimension-overflow",
                  test_table_dimension_overflow_is_preserved_raw);
  g_test_add_func("/model/table-malformed-cell",
                  test_malformed_table_cell_is_preserved_raw);
  g_test_add_func("/model/plugin-schema-overflow",
                  test_plugin_schema_overflow_is_preserved_raw);
  g_test_add_func("/model/malformed-text-content",
                  test_malformed_text_content_is_preserved_raw);
  g_test_add_func("/model/plugin-integer-height",
                  test_plugin_integer_height_roundtrips);
  g_test_add_func("/model/note-byte-limit",
                  test_note_byte_limit_is_checked_before_json_parse);
  g_test_add_func("/model/image-without-caption",
                  test_image_without_caption_has_empty_safe_plain_text);
  g_test_add_func("/model/invalid-json", test_invalid_json_reports_error);
  return g_test_run();
}
