/* Misbehaving stand-in for folio-plugin-host used by the adversarial IPC
 * tests. It answers the load check and then misbehaves according to
 * FOLIO_FAKE_HOST_MODE: truncated frames, impossible lengths, invalid image
 * dimensions, disconnections in the middle of a response, silence... */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int read_full(int fd, void *buffer, size_t length) {
  unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t got = read(fd, bytes, length);
    if (got <= 0) {
      return 0;
    }
    bytes += got;
    length -= (size_t)got;
  }
  return 1;
}

static int write_full(int fd, const void *buffer, size_t length) {
  const unsigned char *bytes = buffer;
  while (length > 0) {
    ssize_t written = write(fd, bytes, length);
    if (written <= 0) {
      return 0;
    }
    bytes += written;
    length -= (size_t)written;
  }
  return 1;
}

static uint32_t read_u32(const unsigned char *bytes) {
  return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
         ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static void write_u32(unsigned char *bytes, uint32_t value) {
  bytes[0] = (unsigned char)(value >> 24);
  bytes[1] = (unsigned char)(value >> 16);
  bytes[2] = (unsigned char)(value >> 8);
  bytes[3] = (unsigned char)value;
}

static int read_frame(int fd, char **json_out) {
  unsigned char header[8];
  if (!read_full(fd, header, sizeof header)) {
    return 0;
  }
  uint32_t json_length = read_u32(header);
  uint32_t blob_length = read_u32(header + 4);
  if (json_length == 0 || json_length > (64u << 20) ||
      blob_length > (64u << 20)) {
    return 0;
  }
  char *json = malloc((size_t)json_length + 1);
  if (json == NULL || !read_full(fd, json, json_length)) {
    free(json);
    return 0;
  }
  json[json_length] = '\0';
  unsigned char scratch[4096];
  uint32_t left = blob_length;
  while (left > 0) {
    size_t chunk = left > sizeof scratch ? sizeof scratch : left;
    if (!read_full(fd, scratch, chunk)) {
      free(json);
      return 0;
    }
    left -= (uint32_t)chunk;
  }
  *json_out = json;
  return 1;
}

static void send_frame(int fd, const char *json, const void *blob,
                       uint32_t blob_length) {
  unsigned char header[8];
  uint32_t json_length = (uint32_t)strlen(json);
  write_u32(header, json_length);
  write_u32(header + 4, blob_length);
  write_full(fd, header, sizeof header);
  write_full(fd, json, json_length);
  if (blob_length > 0) {
    write_full(fd, blob, blob_length);
  }
}

static void send_header(int fd, uint32_t json_length, uint32_t blob_length) {
  unsigned char header[8];
  write_u32(header, json_length);
  write_u32(header + 4, blob_length);
  write_full(fd, header, sizeof header);
}

int main(void) {
  int fd = 3;
  const char *mode = getenv("FOLIO_FAKE_HOST_MODE");
  if (mode == NULL) {
    mode = "silent";
  }
  char *json = NULL;
  if (!read_frame(fd, &json)) {
    return 1;
  }
  int is_check = strstr(json, "\"check\"") != NULL;
  free(json);
  if (is_check) {
    send_frame(fd, "{\"ok\":true,\"sandbox\":\"falso\"}", NULL, 0);
    /* The parent shuts this worker down after the check; just wait. */
    pause();
    return 0;
  }

  if (strcmp(mode, "truncated-header") == 0) {
    write(fd, "\x00\x00", 2);
  } else if (strcmp(mode, "huge-json") == 0) {
    send_header(fd, 0xFFFFFFFFu, 0);
  } else if (strcmp(mode, "huge-blob") == 0) {
    send_header(fd, 4, 0xFFFFFFFFu);
  } else if (strcmp(mode, "zero-json") == 0) {
    send_header(fd, 0, 0);
  } else if (strcmp(mode, "short-json") == 0) {
    send_header(fd, 100, 0);
    write(fd, "abc", 3);
  } else if (strcmp(mode, "bad-json") == 0) {
    send_frame(fd, "esto no es json", NULL, 0);
  } else if (strcmp(mode, "invalid-dims") == 0) {
    static const unsigned char blob[40] = {0};
    send_frame(fd, "{\"ok\":true,\"width\":-5,\"height\":10}", blob,
               sizeof blob);
  } else if (strcmp(mode, "dims-overflow") == 0) {
    static const unsigned char blob[4] = {0};
    send_frame(fd,
               "{\"ok\":true,\"width\":2147483647,\"height\":2147483647}",
               blob, sizeof blob);
  } else if (strcmp(mode, "blob-mismatch") == 0) {
    static const unsigned char blob[10] = {0};
    send_frame(fd, "{\"ok\":true,\"width\":10,\"height\":10}", blob,
               sizeof blob);
  } else if (strcmp(mode, "close-mid") == 0) {
    send_header(fd, 50, 0);
    write(fd, "{\"ok\"", 5);
  } else if (strcmp(mode, "error-field") == 0) {
    send_frame(fd, "{\"ok\":false,\"error\":\"fallo simulado\"}", NULL, 0);
  } else {
    /* silent: keep the socket open without answering. */
    pause();
  }
  return 0;
}
