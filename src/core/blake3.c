#include "blake3.h"

#include <glib.h>
#include <string.h>

#define B3_BLOCK_LEN 64u
#define B3_CHUNK_LEN 1024u
#define B3_MAX_DEPTH 54u

enum {
  B3_CHUNK_START = 1u << 0,
  B3_CHUNK_END = 1u << 1,
  B3_PARENT = 1u << 2,
  B3_ROOT = 1u << 3,
};

static const uint32_t B3_IV[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
};

static const uint8_t B3_PERMUTATION[16] = {2, 6, 3, 10, 7, 0, 4, 13,
                                           1, 11, 12, 5, 9, 14, 15, 8};

typedef struct {
  uint32_t cv[8];
  uint32_t block[16];
  uint64_t counter;
  uint32_t block_len;
  uint32_t flags;
} B3Output;

typedef struct {
  uint32_t cv[8];
  uint64_t chunk_counter;
  uint8_t block[B3_BLOCK_LEN];
  uint8_t block_len;
  uint8_t blocks_compressed;
  uint32_t flags;
} B3ChunkState;

struct FBlake3 {
  B3ChunkState chunk;
  uint32_t key[8];
  uint32_t cv_stack[B3_MAX_DEPTH][8];
  uint8_t cv_stack_len;
};

static uint32_t rotr32(uint32_t value, int count) {
  return (value >> count) | (value << (32 - count));
}

static void g_mix(uint32_t *state, int a, int b, int c, int d, uint32_t mx,
                  uint32_t my) {
  state[a] = state[a] + state[b] + mx;
  state[d] = rotr32(state[d] ^ state[a], 16);
  state[c] = state[c] + state[d];
  state[b] = rotr32(state[b] ^ state[c], 12);
  state[a] = state[a] + state[b] + my;
  state[d] = rotr32(state[d] ^ state[a], 8);
  state[c] = state[c] + state[d];
  state[b] = rotr32(state[b] ^ state[c], 7);
}

static void round_fn(uint32_t state[16], const uint32_t message[16]) {
  g_mix(state, 0, 4, 8, 12, message[0], message[1]);
  g_mix(state, 1, 5, 9, 13, message[2], message[3]);
  g_mix(state, 2, 6, 10, 14, message[4], message[5]);
  g_mix(state, 3, 7, 11, 15, message[6], message[7]);
  g_mix(state, 0, 5, 10, 15, message[8], message[9]);
  g_mix(state, 1, 6, 11, 12, message[10], message[11]);
  g_mix(state, 2, 7, 8, 13, message[12], message[13]);
  g_mix(state, 3, 4, 9, 14, message[14], message[15]);
}

static void compress(const uint32_t cv[8], const uint32_t block[16],
                     uint64_t counter, uint32_t block_len, uint32_t flags,
                     uint32_t out[16]) {
  uint32_t state[16];
  memcpy(state, cv, sizeof(uint32_t) * 8);
  state[8] = B3_IV[0];
  state[9] = B3_IV[1];
  state[10] = B3_IV[2];
  state[11] = B3_IV[3];
  state[12] = (uint32_t)counter;
  state[13] = (uint32_t)(counter >> 32);
  state[14] = block_len;
  state[15] = flags;
  uint32_t message[16];
  memcpy(message, block, sizeof message);
  for (int r = 0; r < 7; r++) {
    round_fn(state, message);
    if (r < 6) {
      uint32_t permuted[16];
      for (int i = 0; i < 16; i++) {
        permuted[i] = message[B3_PERMUTATION[i]];
      }
      memcpy(message, permuted, sizeof message);
    }
  }
  for (int i = 0; i < 8; i++) {
    out[i] = state[i] ^ state[i + 8];
    out[i + 8] = state[i + 8] ^ cv[i];
  }
}

static void chunk_state_init(B3ChunkState *chunk, const uint32_t key[8],
                             uint64_t chunk_counter) {
  memcpy(chunk->cv, key, sizeof(uint32_t) * 8);
  chunk->chunk_counter = chunk_counter;
  chunk->block_len = 0;
  chunk->blocks_compressed = 0;
  chunk->flags = 0;
  memset(chunk->block, 0, sizeof chunk->block);
}

static size_t chunk_state_len(const B3ChunkState *chunk) {
  return (size_t)chunk->blocks_compressed * B3_BLOCK_LEN + chunk->block_len;
}

static uint32_t chunk_start_flag(const B3ChunkState *chunk) {
  return chunk->blocks_compressed == 0 ? B3_CHUNK_START : 0;
}

static void chunk_state_update(B3ChunkState *chunk, const uint8_t *input,
                               size_t length) {
  while (length > 0) {
    if (chunk->block_len == B3_BLOCK_LEN) {
      uint32_t block_words[16];
      for (int i = 0; i < 16; i++) {
        block_words[i] = (uint32_t)chunk->block[i * 4] |
                         ((uint32_t)chunk->block[i * 4 + 1] << 8) |
                         ((uint32_t)chunk->block[i * 4 + 2] << 16) |
                         ((uint32_t)chunk->block[i * 4 + 3] << 24);
      }
      uint32_t out[16];
      compress(chunk->cv, block_words, chunk->chunk_counter, B3_BLOCK_LEN,
               chunk->flags | chunk_start_flag(chunk), out);
      memcpy(chunk->cv, out, sizeof(uint32_t) * 8);
      chunk->blocks_compressed++;
      memset(chunk->block, 0, sizeof chunk->block);
      chunk->block_len = 0;
    }
    size_t want = B3_BLOCK_LEN - chunk->block_len;
    size_t take = MIN(want, length);
    memcpy(chunk->block + chunk->block_len, input, take);
    chunk->block_len += (uint8_t)take;
    input += take;
    length -= take;
  }
}

static B3Output chunk_state_output(const B3ChunkState *chunk) {
  B3Output output;
  memcpy(output.cv, chunk->cv, sizeof(uint32_t) * 8);
  for (int i = 0; i < 16; i++) {
    output.block[i] = (uint32_t)chunk->block[i * 4] |
                      ((uint32_t)chunk->block[i * 4 + 1] << 8) |
                      ((uint32_t)chunk->block[i * 4 + 2] << 16) |
                      ((uint32_t)chunk->block[i * 4 + 3] << 24);
  }
  output.counter = chunk->chunk_counter;
  output.block_len = chunk->block_len;
  output.flags = chunk->flags | chunk_start_flag(chunk) | B3_CHUNK_END;
  return output;
}

static void output_chaining_value(const B3Output *output, uint32_t cv[8]) {
  uint32_t out[16];
  compress(output->cv, output->block, output->counter, output->block_len,
           output->flags, out);
  memcpy(cv, out, sizeof(uint32_t) * 8);
}

static void output_root_bytes(const B3Output *output, uint8_t *out,
                              size_t length) {
  uint64_t counter = 0;
  while (length > 0) {
    uint32_t words[16];
    compress(output->cv, output->block, counter, output->block_len,
             output->flags | B3_ROOT, words);
    uint8_t block[64];
    for (int i = 0; i < 16; i++) {
      block[i * 4] = (uint8_t)(words[i] & 0xFF);
      block[i * 4 + 1] = (uint8_t)((words[i] >> 8) & 0xFF);
      block[i * 4 + 2] = (uint8_t)((words[i] >> 16) & 0xFF);
      block[i * 4 + 3] = (uint8_t)((words[i] >> 24) & 0xFF);
    }
    size_t take = MIN(length, (size_t)64);
    memcpy(out, block, take);
    out += take;
    length -= take;
    counter++;
  }
}

static B3Output parent_output(const uint32_t left[8], const uint32_t right[8],
                              const uint32_t key[8]) {
  B3Output output;
  memcpy(output.cv, key, sizeof(uint32_t) * 8);
  memcpy(output.block, left, sizeof(uint32_t) * 8);
  memcpy(output.block + 8, right, sizeof(uint32_t) * 8);
  output.counter = 0;
  output.block_len = B3_BLOCK_LEN;
  output.flags = B3_PARENT;
  return output;
}

static void add_chunk_chaining_value(FBlake3 *hasher, uint32_t new_cv[8],
                                    uint64_t total_chunks) {
  while ((total_chunks & 1) == 0) {
    hasher->cv_stack_len--;
    uint32_t merged[8];
    B3Output output =
        parent_output(hasher->cv_stack[hasher->cv_stack_len], new_cv,
                      hasher->key);
    output_chaining_value(&output, merged);
    memcpy(new_cv, merged, sizeof(uint32_t) * 8);
    total_chunks >>= 1;
  }
  memcpy(hasher->cv_stack[hasher->cv_stack_len], new_cv, sizeof(uint32_t) * 8);
  hasher->cv_stack_len++;
}

FBlake3 *f_blake3_new(void) {
  FBlake3 *hasher = g_new0(FBlake3, 1);
  memcpy(hasher->key, B3_IV, sizeof hasher->key);
  chunk_state_init(&hasher->chunk, hasher->key, 0);
  return hasher;
}

void f_blake3_update(FBlake3 *hasher, const void *data, size_t length) {
  const uint8_t *input = data;
  while (length > 0) {
    if (chunk_state_len(&hasher->chunk) == B3_CHUNK_LEN) {
      B3Output output = chunk_state_output(&hasher->chunk);
      uint32_t chunk_cv[8];
      output_chaining_value(&output, chunk_cv);
      uint64_t total_chunks = hasher->chunk.chunk_counter + 1;
      add_chunk_chaining_value(hasher, chunk_cv, total_chunks);
      chunk_state_init(&hasher->chunk, hasher->key, total_chunks);
    }
    size_t want = B3_CHUNK_LEN - chunk_state_len(&hasher->chunk);
    size_t take = MIN(want, length);
    chunk_state_update(&hasher->chunk, input, take);
    input += take;
    length -= take;
  }
}

void f_blake3_final(FBlake3 *hasher, uint8_t out[32]) {
  B3Output output = chunk_state_output(&hasher->chunk);
  for (int i = (int)hasher->cv_stack_len - 1; i >= 0; i--) {
    uint32_t right[8];
    output_chaining_value(&output, right);
    output = parent_output(hasher->cv_stack[i], right, hasher->key);
  }
  output_root_bytes(&output, out, 32);
}

void f_blake3_free(FBlake3 *hasher) {
  g_free(hasher);
}

char *f_blake3_hex(const void *data, size_t length) {
  FBlake3 *hasher = f_blake3_new();
  f_blake3_update(hasher, data, length);
  uint8_t digest[32];
  f_blake3_final(hasher, digest);
  f_blake3_free(hasher);
  GString *hex = g_string_sized_new(64);
  for (int i = 0; i < 32; i++) {
    g_string_append_printf(hex, "%02x", digest[i]);
  }
  return g_string_free(hex, FALSE);
}
