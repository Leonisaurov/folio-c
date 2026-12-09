#include "id.h"

#include <string.h>
#include <sys/random.h>

#include "time.h"

static bool fill_random(unsigned char *buffer, size_t size) {
  size_t done = 0;
  while (done < size) {
    ssize_t n = getrandom(buffer + done, size - done, 0);
    if (n <= 0) {
      /* Fallback for exotic environments: GLib's PRNG. */
      for (size_t i = done; i < size; i++) {
        buffer[i] = (unsigned char)(g_random_int() & 0xFF);
      }
      return true;
    }
    done += (size_t)n;
  }
  return true;
}

char *f_id_new(void) {
  unsigned char bytes[16];
  fill_random(bytes, sizeof bytes);
  int64_t ms = f_time_now_ms();
  bytes[0] = (unsigned char)((ms >> 40) & 0xFF);
  bytes[1] = (unsigned char)((ms >> 32) & 0xFF);
  bytes[2] = (unsigned char)((ms >> 24) & 0xFF);
  bytes[3] = (unsigned char)((ms >> 16) & 0xFF);
  bytes[4] = (unsigned char)((ms >> 8) & 0xFF);
  bytes[5] = (unsigned char)(ms & 0xFF);
  /* Version 7 */
  bytes[6] = (unsigned char)((bytes[6] & 0x0F) | 0x70);
  /* Variant RFC 4122 */
  bytes[8] = (unsigned char)((bytes[8] & 0x3F) | 0x80);

  return g_strdup_printf(
      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
      bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
      bytes[14], bytes[15]);
}

bool f_id_is_valid(const char *id) {
  if (id == NULL || strlen(id) != 36) {
    return false;
  }
  for (int i = 0; i < 36; i++) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (id[i] != '-') {
        return false;
      }
    } else if (!g_ascii_isxdigit(id[i])) {
      return false;
    }
  }
  return true;
}

char *f_id_short(const char *id) {
  if (id == NULL) {
    return g_strdup("000000");
  }
  GString *hex = g_string_new(NULL);
  for (const char *p = id; *p != '\0'; p++) {
    if (g_ascii_isxdigit(*p)) {
      g_string_append_c(hex, g_ascii_tolower(*p));
    }
  }
  guint length = hex->len;
  char *out = g_strdup(length > 6 ? hex->str + (length - 6) : hex->str);
  g_string_free(hex, TRUE);
  /* Left-pad short ids to six characters for stable folder names. */
  if (strlen(out) < 6) {
    GString *padded = g_string_new(NULL);
    for (guint i = (guint)strlen(out); i < 6; i++) {
      g_string_append_c(padded, '0');
    }
    g_string_append(padded, out);
    g_free(out);
    return g_string_free(padded, FALSE);
  }
  return out;
}
