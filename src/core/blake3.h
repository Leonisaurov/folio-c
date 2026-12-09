#pragma once

#include <stddef.h>
#include <stdint.h>

/* BLAKE3 (default 32-byte hash), compatible with the Rust blake3 crate used by
 * the original vault for content-addressed assets. */

typedef struct FBlake3 FBlake3;

FBlake3 *f_blake3_new(void);
void f_blake3_update(FBlake3 *hasher, const void *data, size_t length);
void f_blake3_final(FBlake3 *hasher, uint8_t out[32]);
void f_blake3_free(FBlake3 *hasher);

/* Convenience: lowercase hex digest of a buffer. */
char *f_blake3_hex(const void *data, size_t length);
