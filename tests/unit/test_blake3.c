#include <glib.h>
#include <string.h>

#include "core/blake3.h"

typedef struct {
  const char *name;
  size_t length;
  const char *expected;
} Vector;

/* Generated with the independent b3sum tool (Rust blake3 crate) and embedded
 * here so the C implementation is checked without any Rust at build time. */
static const Vector VECTORS[] = {
    {"empty", 0, "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262"},
    {"abc", 3, "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85"},
    {"a1000", 1000, "9957a9014733dd6b6e2f6abcbe7b259a6da1aa0b0e184cd7bf1810e5c425f405"},
    {"a1024", 1024, "5a1c9e5d85d9898297037e8e24f69bb0e604a84c91c3b3ef4784a374812900d9"},
    {"a1025", 1025, "c59d2e12583df14d951e757a42f1734d355c8c5b1db6b6a33ab2bfabeed40c7d"},
    {"seq64k", 65536, "f16c9f867cc5384c7329aa4481eba6518c50ab21bf8a615e26bad55e57569b2c"},
    {"seq3", 3, "e1be4d7a8ab5560aa4199eea339849ba8e293d55ca0a81006726d184519e647f"},
};

static void fill(const char *name, uint8_t *buffer, size_t length) {
  if (strcmp(name, "abc") == 0) {
    memcpy(buffer, "abc", 3);
    return;
  }
  if (strcmp(name, "seq3") == 0) {
    buffer[0] = 0;
    buffer[1] = 1;
    buffer[2] = 2;
    return;
  }
  if (strcmp(name, "seq64k") == 0) {
    for (size_t i = 0; i < length; i++) {
      buffer[i] = (uint8_t)(i % 256);
    }
    return;
  }
  memset(buffer, 'a', length);
}

static void test_vectors(void) {
  for (size_t i = 0; i < G_N_ELEMENTS(VECTORS); i++) {
    const Vector *vector = &VECTORS[i];
    uint8_t *data = g_malloc0(MAX(vector->length, 1));
    fill(vector->name, data, vector->length);
    char *hex = f_blake3_hex(data, vector->length);
    g_assert_cmpstr(hex, ==, vector->expected);
    g_free(hex);
    g_free(data);
  }
}

static void test_streaming_matches_one_shot(void) {
  const size_t length = 70000;
  uint8_t *data = g_malloc(length);
  for (size_t i = 0; i < length; i++) {
    data[i] = (uint8_t)((i * 31u + 7u) % 251u);
  }
  char *one_shot = f_blake3_hex(data, length);
  const size_t chunks[] = {1, 7, 63, 64, 65, 1023, 1024, 1025, 4096};
  for (size_t c = 0; c < G_N_ELEMENTS(chunks); c++) {
    size_t chunk = chunks[c];
    FBlake3 *hasher = f_blake3_new();
    for (size_t offset = 0; offset < length; offset += chunk) {
      f_blake3_update(hasher, data + offset, MIN(chunk, length - offset));
    }
    uint8_t digest[32];
    f_blake3_final(hasher, digest);
    f_blake3_free(hasher);
    GString *hex = g_string_new(NULL);
    for (int i = 0; i < 32; i++) {
      g_string_append_printf(hex, "%02x", digest[i]);
    }
    g_assert_cmpstr(hex->str, ==, one_shot);
    g_string_free(hex, TRUE);
  }
  g_free(one_shot);
  g_free(data);
}

int main(int argc, char **argv) {
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/blake3/vectors", test_vectors);
  g_test_add_func("/blake3/streaming", test_streaming_matches_one_shot);
  return g_test_run();
}
