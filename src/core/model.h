#pragma once

#include <glib.h>
#include <json-c/json.h>
#include <stdbool.h>
#include <stdint.h>

#define F_SCHEMA_VERSION 1u
#define F_MAX_TITLE_CHARS 500u
#define F_MAX_BLOCKS 5000u
#define F_MAX_REGIONS 1024u
#define F_MAX_NOTE_BYTES (50u * 1024u * 1024u)
#define F_MAX_PLUGIN_STATE_BYTES (1024u * 1024u)
#define F_MAX_TABLE_ROWS 10000u
#define F_MAX_TABLE_COLUMNS 1024u
#define F_MAX_TABLE_CELLS 100000u
#define F_MAX_TABLE_CELL_PARAGRAPHS 4096u
#define F_MAX_CONTAINER_DEPTH 32u
#define F_MAX_CONTAINER_DIMENSION 1000000.0

extern const char *const F_PARAGRAPH_STYLES[];
extern const char *const F_TEXT_MARKS[];
extern const char *const F_KNOWN_BLOCK_KINDS[];

/* ---------------------------------------------------------------- spans */

typedef struct {
  char *text;
  GPtrArray *marks; /* char* */
  char *link;       /* nullable */
  char *color;      /* nullable */
  json_object *extra;
} FSpan;

FSpan *f_span_new(const char *text);
FSpan *f_span_marked(const char *text, const char *const *marks);
FSpan *f_span_copy(const FSpan *span);
void f_span_free(FSpan *span);

/* ----------------------------------------------------------- paragraphs */

typedef struct {
  char *style;
  char *align;
  guint8 indent;
  int checked; /* -1 = none */
  char *lang;  /* nullable */
  GPtrArray *spans;
  json_object *extra;
} FParagraph;

FParagraph *f_paragraph_body(const char *text);
FParagraph *f_paragraph_styled(const char *style, const char *text);
char *f_paragraph_plain_text(const FParagraph *paragraph);
void f_paragraph_free(FParagraph *paragraph);

/* --------------------------------------------------------- text blocks */

typedef struct {
  GPtrArray *paragraphs; /* FParagraph* */
  json_object *extra;
} FTextContent;

char *f_text_content_plain_text(const FTextContent *content);
void f_text_content_free(FTextContent *content);

/* -------------------------------------------------------------- tables */

typedef struct {
  guint32 row;
  guint32 col;
  GPtrArray *paragraphs;
  json_object *extra;
} FTableCell;

typedef struct {
  guint32 rows;
  guint32 cols;
  bool header;
  GArray *widths; /* double */
  GPtrArray *cells;
  json_object *extra;
} FTableContent;

FTableContent *f_table_new(guint32 rows, guint32 cols);
FTableCell *f_table_cell(const FTableContent *table, guint32 row, guint32 col);
void f_table_set_cell(FTableContent *table, guint32 row, guint32 col,
                      const char *text);
char *f_table_plain_text(const FTableContent *table);
void f_table_free(FTableContent *table);

/* --------------------------------------------------------------- media */

typedef struct {
  char *asset;
  char *caption;
  char *alt;
  double width;
  double height;
  bool has_width;
  bool has_height;
  char *external_path;
  json_object *extra;
} FImageContent;

typedef struct {
  char *asset;
  char *name;
  char *mime;
  guint64 size;
  json_object *extra;
} FFileContent;

typedef struct {
  char *asset;
  char *title;
  guint64 duration_ms;
  char *peaks;
  json_object *extra;
} FAudioContent;

typedef struct {
  char *asset;
  char *title;
  guint64 duration_ms;
  char *poster;
  json_object *extra;
} FVideoContent;

typedef struct {
  char *url;
  char *mode;
  char *title;
  char *description;
  char *favicon;
  char *image;
  char *fetched_at;
  json_object *extra;
} FWebContent;

/* ------------------------------------------------------------- drawing */

typedef struct {
  double x;
  double y;
  double pressure;
  double time_ms;
  guint8 fields; /* 2..4 */
} FStrokePoint;

typedef struct {
  char *tool;
  char *color;
  double width;
  GPtrArray *points; /* FStrokePoint* */
  json_object *extra;
} FStroke;

typedef struct {
  guint32 version;
  double width;
  double height;
  char *background;
  GPtrArray *strokes; /* FStroke* */
  json_object *extra;
} FDrawingContent;

FStroke *f_stroke_new(const char *tool, const char *color, double width);
void f_stroke_add_point(FStroke *stroke, double x, double y, double pressure,
                        double time_ms, guint8 fields);
void f_stroke_free(FStroke *stroke);
void f_drawing_free(FDrawingContent *drawing);

/* -------------------------------------------------------------- plugin */

typedef struct {
  char *plugin;
  char *block;
  guint32 schema;
  json_object *state;
  double height;
  bool has_height;
  json_object *extra;
} FPluginContent;

typedef enum {
  F_CONTAINER_VERTICAL = 0,
  F_CONTAINER_HORIZONTAL,
  F_CONTAINER_FREE,
  F_CONTAINER_SCROLL,
} FContainerFlow;

typedef enum {
  F_CONTAINER_ALIGN_START = 0,
  F_CONTAINER_ALIGN_CENTER,
  F_CONTAINER_ALIGN_END,
  F_CONTAINER_ALIGN_STRETCH,
} FContainerAlign;

typedef enum {
  F_CONTAINER_SCROLL_VERTICAL = 0,
  F_CONTAINER_SCROLL_HORIZONTAL,
  F_CONTAINER_SCROLL_BOTH,
} FContainerScrollAxis;

typedef struct {
  FContainerFlow flow;
  FContainerAlign align;
  FContainerScrollAxis scroll_axis;
  GPtrArray *child_ids; /* char*, ordered direct members */
  double gap;
  double padding_top;
  double padding_right;
  double padding_bottom;
  double padding_left;
  double scroll_x;
  double scroll_y;
  bool clip_children;
  json_object *extra;
} FContainerContent;

void f_container_content_clear(FContainerContent *container);

/* ------------------------------------------------------------ placement */

typedef enum { F_PLACEMENT_FLOW = 0, F_PLACEMENT_FREE = 1 } FPlacementKind;

typedef struct {
  FPlacementKind kind;
  double x;
  double y;
  double w;
  double h;
  int64_t z;
  json_object *extra;
} FPlacement;

FPlacement f_placement_flow(void);
FPlacement f_placement_free(double x, double y, double w, double h);
FPlacement f_placement_copy(const FPlacement *placement);
void f_placement_clear(FPlacement *placement);
bool f_placement_is_free(const FPlacement *placement);

typedef enum {
  F_COMPOSITION_FLOW = 0,
  F_COMPOSITION_INLINE,
  F_COMPOSITION_FULL_WIDTH,
  F_COMPOSITION_FLOAT_LEFT,
  F_COMPOSITION_FLOAT_RIGHT,
  F_COMPOSITION_FREE,
  F_COMPOSITION_OVERLAY,
} FCompositionMode;

typedef enum {
  F_COMPOSITION_RELATIVE = 0,
  F_COMPOSITION_ABSOLUTE,
} FCompositionPosition;

typedef enum {
  F_COMPOSITION_BELOW = -1,
  F_COMPOSITION_NORMAL = 0,
  F_COMPOSITION_ABOVE = 1,
} FCompositionLayer;

typedef struct {
  char *block_id;
  guint32 paragraph; /* zero-based paragraph index */
  guint64 byte_offset; /* UTF-8 byte boundary in the paragraph */
  bool after; /* anchor affinity at that boundary */
  json_object *extra;
} FTextAnchor;

/* Type-independent placement contract. Relative x/y are parent-region
 * coordinates; absolute x/y are canvas-world coordinates. A block may omit
 * this to retain legacy FLOW/FREE placement. Zero preferred/max dimensions
 * mean intrinsic/unbounded. */
typedef struct {
  FCompositionMode mode;
  FCompositionPosition position;
  FCompositionLayer layer;
  bool has_anchor;
  FTextAnchor anchor;
  double x;
  double y;
  double width;
  double height;
  double min_width;
  double min_height;
  double max_width;
  double max_height;
  double flex; /* relative growth weight on a container's main axis */
  double exclusion_margin;
  json_object *extra;
} FComposition;

bool f_composition_validate(const FComposition *composition, GError **error);
void f_composition_clear(FComposition *composition);

/* --------------------------------------------------------------- block */

typedef enum {
  F_BLOCK_TEXT = 0,
  F_BLOCK_TABLE,
  F_BLOCK_IMAGE,
  F_BLOCK_FILE,
  F_BLOCK_AUDIO,
  F_BLOCK_VIDEO,
  F_BLOCK_WEB,
  F_BLOCK_DRAWING,
  F_BLOCK_PLUGIN,
  F_BLOCK_CONTAINER,
  F_BLOCK_RAW,
} FBlockKind;

typedef struct {
  char *id;
  char *type;
  FPlacement placement;
  bool has_composition;
  FComposition composition;
  FBlockKind kind;
  union {
    FTextContent text;
    FTableContent table;
    FImageContent image;
    FFileContent file;
    FAudioContent audio;
    FVideoContent video;
    FWebContent web;
    FDrawingContent drawing;
    FPluginContent plugin;
    FContainerContent container;
    json_object *raw;
  } content;
  json_object *extra;
} FBlock;

FBlock *f_block_new(const char *type);
FBlock *f_block_text(const char *plain);
FBlock *f_block_copy(const FBlock *block);
char *f_block_plain_text(const FBlock *block);
const FTextContent *f_block_text_content(const FBlock *block);
bool f_block_is_preserved_unknown(const FBlock *block);
void f_block_free(FBlock *block);

/* ---------------------------------------------------------------- note */

typedef struct {
  char *mode;
  double flow_width;
  char *background;
  bool show_grid;
  json_object *extra;
} FNoteLayout;

typedef struct {
  GPtrArray *tags;      /* char* */
  guint64 word_count;
  json_object *properties;
  json_object *extra;
} FNoteMeta;

/* Persistent block group (RC1-final, D-003 superseded): stored as a
 * first-class top-level note field "groups":[{"id","block_ids"}]. The Rust
 * original has no groups; its Note.extra (serde flatten) preserves the field
 * verbatim on rewrite, so no information is lost in either direction. It must
 * NOT live inside placement: Rust Placement::Flow is a unit variant without
 * flatten (only Free{..} has it), so flow members could lose it silently. */
typedef struct {
  char *id;
  GPtrArray *block_ids; /* char* */
  json_object *extra;
} FGroup;

void f_group_free(FGroup *group);

/* Persisted document region. Region x/y are canvas-world coordinates. The
 * composition engine interprets member-local geometry relative to this origin;
 * membership itself is independent from legacy groups and vault notes. */
typedef struct {
  char *id;
  double x;
  double y;
  double width;
  double height;
  bool auto_height;
  double margin_top;
  double margin_right;
  double margin_bottom;
  double margin_left;
  double padding_top;
  double padding_right;
  double padding_bottom;
  double padding_left;
  GPtrArray *block_ids; /* char* */
  char *background;
  bool locked;
  int64_t order;
  json_object *extra;
  json_object *raw; /* malformed input retained verbatim; blocks normal saves */
  bool has_raw;
} FDocumentRegion;

FDocumentRegion *f_document_region_new(double x, double y, double width);
void f_document_region_free(FDocumentRegion *region);

typedef struct {
  guint32 schema;
  char *id;
  char *title;
  char *created_at;
  char *updated_at;
  FNoteLayout layout;
  GPtrArray *blocks; /* FBlock* */
  GPtrArray *groups; /* FGroup* (may be empty) */
  GPtrArray *regions; /* FDocumentRegion* (may be empty) */
  json_object *regions_raw; /* malformed/oversized array retained verbatim */
  bool has_regions_raw;
  FNoteMeta meta;
  json_object *extra;
} FNote;

FNote *f_note_new(const char *title);
FNote *f_note_parse(const char *bytes, gssize length, GError **error);
FNote *f_note_copy(const FNote *note);
/* Swaps the contents of two notes; used by the snapshot undo stack. */
void f_note_swap(FNote *a, FNote *b);
char *f_note_to_pretty_json(const FNote *note);
bool f_note_validate(const FNote *note, GError **error);
bool f_note_validate_containers(const FNote *note, GError **error);
void f_note_free(FNote *note);

char *f_note_display_title(const FNote *note);
char *f_note_plain_text(const FNote *note);
size_t f_note_word_count(const FNote *note);
bool f_note_has_media(const FNote *note);
FBlock *f_note_block_by_id(FNote *note, const char *id);
void f_note_recompose(FNote *note);
void f_note_touch(FNote *note);
GPtrArray *f_note_referenced_assets(const FNote *note); /* char* */

/* Groups (see FGroup in model.h). Membership is by block id, so recompose
 * (which reorders blocks) never breaks a group. Pruning drops ids whose
 * block is gone, duplicates, and groups shrunk below two members. */
FGroup *f_note_group_for_block(FNote *note, const char *block_id);
FDocumentRegion *f_note_region_for_block(FNote *note, const char *block_id);
void f_note_prune_regions(FNote *note);
char *f_note_create_group(FNote *note, GPtrArray *block_ids /* char* */);
bool f_note_remove_group(FNote *note, const char *group_id);
void f_note_prune_groups(FNote *note);

/* JSON helpers shared by store and plugins. */
json_object *f_json_parse(const char *bytes, gssize length, GError **error);
char *f_json_to_pretty(json_object *object);
const char *f_json_string(json_object *object, const char *key,
                          const char *fallback);
double f_json_double(json_object *object, const char *key, double fallback);
gint64 f_json_int64(json_object *object, const char *key, gint64 fallback);
guint64 f_json_uint64(json_object *object, const char *key, guint64 fallback);
bool f_json_bool(json_object *object, const char *key, bool fallback);
