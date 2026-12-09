#include "ordering.h"

#include <string.h>

static const char ORDER_ALPHABET[] =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
#define ORDER_BASE ((f_u128)62)
#define ORDER_MAX_VALUE \
  (((f_u128)174 << 64) | (f_u128)16533293572437839871ULL) /* 62^12 - 1 */
#define ORDER_STEP ((f_u128)1000000)

static int digit_index(char c) {
  for (int i = 0; i < 62; i++) {
    if (ORDER_ALPHABET[i] == c) {
      return i;
    }
  }
  return -1;
}

bool f_order_decode(const char *key, f_u128 *out) {
  if (key == NULL || *key == '\0' || strlen(key) > F_ORDER_KEY_LEN) {
    return false;
  }
  f_u128 value = 0;
  for (const char *p = key; *p != '\0'; p++) {
    int digit = digit_index(*p);
    if (digit < 0) {
      return false;
    }
    value = value * ORDER_BASE + (f_u128)digit;
    if (value > ORDER_MAX_VALUE) {
      return false;
    }
  }
  if (out != NULL) {
    *out = value;
  }
  return true;
}

char *f_order_encode(f_u128 value) {
  if (value > ORDER_MAX_VALUE) {
    return NULL;
  }
  char bytes[F_ORDER_KEY_LEN + 1];
  bytes[F_ORDER_KEY_LEN] = '\0';
  for (int i = F_ORDER_KEY_LEN - 1; i >= 0; i--) {
    bytes[i] = ORDER_ALPHABET[(int)(value % ORDER_BASE)];
    value /= ORDER_BASE;
  }
  return g_strdup(bytes);
}

bool f_order_is_valid_key(const char *key) {
  return f_order_decode(key, NULL);
}

char *f_order_key_between(const char *prev, const char *next) {
  f_u128 low = 0;
  f_u128 high = ORDER_MAX_VALUE;
  if (prev != NULL && !f_order_decode(prev, &low)) {
    return NULL;
  }
  if (next != NULL && !f_order_decode(next, &high)) {
    return NULL;
  }
  if (high <= low) {
    return NULL;
  }
  if (prev == NULL && next == NULL) {
    return g_strdup(F_ORDER_FIRST_KEY);
  }
  f_u128 candidate;
  if (prev == NULL) {
    candidate = high / 2;
    if (candidate == 0) {
      candidate = 1;
    }
  } else {
    candidate = low + (high - low) / 2;
  }
  if (candidate <= low || candidate >= high) {
    return NULL;
  }
  return f_order_encode(candidate);
}

char *f_order_key_after(const char *prev) {
  f_u128 value;
  if (prev == NULL) {
    if (!f_order_decode(F_ORDER_FIRST_KEY, &value)) {
      return NULL;
    }
  } else if (!f_order_decode(prev, &value)) {
    return NULL;
  }
  value += ORDER_STEP;
  return f_order_encode(value);
}

char *f_order_key_before(const char *next) {
  f_u128 value;
  if (next == NULL) {
    if (!f_order_decode(F_ORDER_FIRST_KEY, &value)) {
      return NULL;
    }
  } else if (!f_order_decode(next, &value)) {
    return NULL;
  }
  if (value < ORDER_STEP) {
    return NULL;
  }
  value -= ORDER_STEP;
  return f_order_encode(value);
}

bool f_order_validate_sequence(const char *const *keys, GError **error) {
  if (keys == NULL) {
    return true;
  }
  for (size_t i = 1; keys[i] != NULL; i++) {
    if (g_strcmp0(keys[i - 1], keys[i]) >= 0) {
      g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                  "claves de orden desordenadas o duplicadas: %s >= %s",
                  keys[i - 1], keys[i]);
      return false;
    }
  }
  return true;
}
